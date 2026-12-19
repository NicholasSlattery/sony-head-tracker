import Foundation

/// Which UDP outputs a profile sends. OpenTrack and JSON stay on by default so
/// an upgraded v2 setup behaves exactly as before.
struct OutputSettings: Codable, Equatable, Hashable, Sendable {
    var openTrack = true
    var json = true
    var oscEnabled = false
    var oscPort: UInt16 = 9000
    var gain: Double?
    var deadZone: Double?

    var effectiveOscPort: UInt16 { oscEnabled ? oscPort : 0 }
    var anyEnabled: Bool { openTrack || json || oscEnabled }
}

/// A named tuning for one kind of session. Axis mapping is deliberately not part
/// of a profile: it describes the headset, not the game, so switching profiles
/// can never break a verified calibration.
struct TrackingProfile: Codable, Equatable, Hashable, Identifiable, Sendable {
    var id: UUID
    var name: String
    var smoothing: Double
    var outputs: OutputSettings
    var builtIn: Bool

    static func defaults(importedSmoothing: Double) -> [TrackingProfile] {
        [
            TrackingProfile(id: UUID(), name: "Default", smoothing: importedSmoothing,
                            outputs: OutputSettings(), builtIn: true),
            TrackingProfile(id: UUID(), name: "Racing", smoothing: 0.35,
                            outputs: OutputSettings(), builtIn: true),
            TrackingProfile(id: UUID(), name: "Flight", smoothing: 0.12,
                            outputs: OutputSettings(), builtIn: true),
            TrackingProfile(id: UUID(), name: "Studio", smoothing: 0.5,
                            outputs: OutputSettings(openTrack: false, json: true,
                                                    oscEnabled: true, oscPort: 9000),
                            builtIn: true),
        ]
    }

    /// Human-readable list of what switching from `other` to this profile changes.
    func changes(from other: TrackingProfile) -> [String] {
        var result: [String] = []
        if abs(smoothing - other.smoothing) > 0.0005 {
            result.append("Smoothing \(other.smoothing.formatted(.number.precision(.fractionLength(2)))) → \(smoothing.formatted(.number.precision(.fractionLength(2))))")
        }
        if outputs.openTrack != other.outputs.openTrack {
            result.append("OpenTrack output \(outputs.openTrack ? "on" : "off")")
        }
        if outputs.json != other.outputs.json {
            result.append("JSON output \(outputs.json ? "on" : "off")")
        }
        if outputs.effectiveOscPort != other.outputs.effectiveOscPort {
            result.append(outputs.oscEnabled ? "OSC to port \(outputs.oscPort)" : "OSC off")
        }
        return result
    }
}

/// Persists profiles in UserDefaults. The shared v2 config file keeps owning
/// axes, smoothing and base port, so older builds can still read it.
enum ProfileStore {
    private static let profilesKey = "profiles.v1"
    private static let activeKey = "profiles.active.v1"

    static func load(importedSmoothing: Double) -> (profiles: [TrackingProfile], active: UUID) {
        let defaults = UserDefaults.standard
        if let data = defaults.data(forKey: profilesKey),
           let profiles = try? JSONDecoder().decode([TrackingProfile].self, from: data),
           !profiles.isEmpty {
            let stored = defaults.string(forKey: activeKey).flatMap(UUID.init(uuidString:))
            let active = profiles.first { $0.id == stored }?.id ?? profiles[0].id
            return (profiles, active)
        }
        let profiles = TrackingProfile.defaults(importedSmoothing: importedSmoothing)
        save(profiles, active: profiles[0].id)
        return (profiles, profiles[0].id)
    }

    static func save(_ profiles: [TrackingProfile], active: UUID) {
        let defaults = UserDefaults.standard
        if let data = try? JSONEncoder().encode(profiles) {
            defaults.set(data, forKey: profilesKey)
        }
        defaults.set(active.uuidString, forKey: activeKey)
    }
}
