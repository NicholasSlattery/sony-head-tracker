import AppKit
import Foundation
import Observation
import ServiceManagement

struct OrientationPoint: Identifiable, Equatable, Sendable {
    let id: UInt64
    let yaw: Double
    let pitch: Double
    let roll: Double
}

private struct SampleSnapshot: Sendable {
    let yaw: Double
    let pitch: Double
    let roll: Double
    let packetsPerSecond: Double
    let latencyMs: Double
    let resetCounter: UInt8
    let paused: Bool
    let gyroscope: SIMD3<Double>?
    let accelerometer: SIMD3<Double>?

    init(_ sample: SHTSample) {
        yaw = sample.ypr_degrees.0
        pitch = sample.ypr_degrees.1
        roll = sample.ypr_degrees.2
        packetsPerSecond = sample.packets_per_second
        latencyMs = sample.receive_latency_ms
        resetCounter = sample.reset_counter
        paused = sample.paused
        gyroscope = sample.has_gyroscope
            ? SIMD3(sample.gyroscope.0, sample.gyroscope.1, sample.gyroscope.2)
            : nil
        accelerometer = sample.has_accelerometer
            ? SIMD3(sample.accelerometer.0, sample.accelerometer.1, sample.accelerometer.2)
            : nil
    }
}

private struct StatusSnapshot: Sendable {
    let rawValue: UInt32
    let message: String
}

// The C callbacks receive this relay rather than an unretained TrackerModel
// pointer. Its model reference is read only on MainActor, and EngineHandle keeps
// the relay alive until sht_destroy has stopped and joined the native worker.
private final class CallbackRelay: @unchecked Sendable {
    weak var model: TrackerModel?
}

private final class EngineHandle: @unchecked Sendable {
    let raw: OpaquePointer?
    let relay = CallbackRelay()

    init() {
        raw = sht_create()
    }

    deinit {
        if let raw {
            sht_destroy(raw)
        }
    }
}

private func trackerSampleCallback(
    _ sample: UnsafePointer<SHTSample>?,
    _ context: UnsafeMutableRawPointer?
) {
    guard let sample, let context else { return }
    let snapshot = SampleSnapshot(sample.pointee)
    let relay = Unmanaged<CallbackRelay>.fromOpaque(context).takeUnretainedValue()
    Task { @MainActor [weak relay] in
        relay?.model?.accept(snapshot)
    }
}

private func trackerStatusCallback(
    _ status: SHTStatus,
    _ message: UnsafePointer<CChar>?,
    _ context: UnsafeMutableRawPointer?
) {
    guard let context else { return }
    let snapshot = StatusSnapshot(
        rawValue: status.rawValue,
        message: message.map(String.init(cString:)) ?? ""
    )
    let relay = Unmanaged<CallbackRelay>.fromOpaque(context).takeUnretainedValue()
    Task { @MainActor [weak relay] in
        relay?.model?.accept(snapshot)
    }
}

/// One step of the guided connection check (roadmap Q02). Each step is
/// observed independently so the first failure names where the signal stopped.
struct SetupStep: Identifiable, Equatable {
    enum State: Equatable { case done, active, failed, pending }

    let id: Int
    let title: String
    let detail: String
    let state: State
    var actionTitle: String?
}

struct AxisSnapshot: Equatable {
    var order: String
    var invertX: Bool
    var invertY: Bool
    var invertZ: Bool
}

struct SessionSummary: Equatable {
    var startedAt: Date?
    var recenterCount = 0
    var gapCount = 0
    var resetCount = 0
    var latencyReported = false
    var lastLatencyMs = -1.0
}

@MainActor
@Observable
final class TrackerModel {
    enum ConnectionState: Equatable {
        case stopped
        case scanning
        case connected(device: String)
        case reconnecting(message: String)
        case permissionDenied(message: String)
        case failed(message: String)
    }

    enum PauseMode: String, CaseIterable, Identifiable {
        case toggle, hold
        var id: String { rawValue }
        var title: String { self == .toggle ? "Press to toggle" : "Hold to pause" }
    }

    enum StatusKind { case live, paused, waiting, problem, stopped }

    // MARK: Live state
    private(set) var connectionState: ConnectionState = .stopped
    private(set) var lastStatusRaw: UInt32 = UInt32(SHT_STATUS_STOPPED.rawValue)
    private(set) var yaw = 0.0
    private(set) var pitch = 0.0
    private(set) var roll = 0.0
    private(set) var packetsPerSecond = 0.0
    private(set) var gyroscope: SIMD3<Double>?
    private(set) var accelerometer: SIMD3<Double>?
    private(set) var history: [OrientationPoint] = []
    private(set) var isRunning = false
    private(set) var isPaused = false
    private(set) var diagnosticsText = "Diagnostics are not available yet."
    private(set) var packetsSent: UInt64 = 0
    private(set) var lastSampleAt: Date?
    private(set) var hasReceivedSample = false
    private(set) var motionVerified = false
    private(set) var session = SessionSummary()

    // MARK: Recenter feedback (Q04)
    private(set) var recenterCountdown: Int?
    private(set) var recenterConfirmedAt: Date?
    @ObservationIgnored private var countdownTask: Task<Void, Never>?
    @ObservationIgnored private var awaitingRecenterSample = false

    // MARK: Drift test (Q09)
    private(set) var driftRunning = false
    private(set) var driftProgress = 0.0
    private(set) var driftDuration: TimeInterval = 60
    private(set) var driftResults: [DriftAnalyzer.Result] = []
    @ObservationIgnored private var driftAnalyzer = DriftAnalyzer()
    @ObservationIgnored private var driftStartedAt: Date?
    @ObservationIgnored private var driftAppliedCorrection = 0.0
    @ObservationIgnored private var driftWarmUp: TimeInterval = .infinity
    /// First sample of the current connection; drift readings before warm-up are refused.
    private(set) var streamStartedAt: Date?

    // MARK: Manual yaw-drift correction
    // Stored globally rather than per profile: drift belongs to the headset, not
    // the game, and leaving profiles untouched keeps them decodable by older builds.
    /// Signed observed yaw drift the user entered or loaded, °/min (−5…5).
    private(set) var yawDriftObserved: Double = 0
    /// Fraction of the observed rate to subtract, 0…1.
    private(set) var yawDriftStrength: Double = 1
    /// Effective rate the engine is subtracting now (observed × strength).
    private(set) var yawDriftApplied: Double = 0

    // MARK: Settings
    var smoothing = 0.18
    var udpPort: UInt16 = 4242
    var axisOrder = "YXZ"
    var invertX = true
    var invertY = false
    var invertZ = true
    private(set) var savedAxis = AxisSnapshot(order: "YXZ", invertX: true, invertY: false, invertZ: true)
    private(set) var profiles: [TrackingProfile] = []
    private(set) var activeProfileID = UUID()
    private(set) var outputs = OutputSettings()
    private(set) var outputError: String?
    private(set) var shortcutFailures: [HotKeyAction: String] = [:]

    var pauseMode: PauseMode {
        didSet { UserDefaults.standard.set(pauseMode.rawValue, forKey: "pause.mode") }
    }
    var recenterCountdownEnabled: Bool {
        didSet { UserDefaults.standard.set(recenterCountdownEnabled, forKey: "recenter.countdown") }
    }
    var soundCues: Bool {
        didSet { UserDefaults.standard.set(soundCues, forKey: "sound.cues") }
    }
    var startTrackingOnLaunch: Bool {
        didSet { UserDefaults.standard.set(startTrackingOnLaunch, forKey: "launch.startTracking") }
    }
    var startMinimized: Bool {
        didSet { UserDefaults.standard.set(startMinimized, forKey: "launch.minimized") }
    }
    private(set) var launchAtLogin = SMAppService.mainApp.status == .enabled
    private(set) var launchAtLoginError: String?

    @ObservationIgnored private let engine = EngineHandle()
    @ObservationIgnored private var nextPointID: UInt64 = 0
    @ObservationIgnored private var nextDiagnosticsRefresh = Date.distantPast
    @ObservationIgnored private var motionRange: (min: SIMD3<Double>, max: SIMD3<Double>)?
    @ObservationIgnored private var lastResetCounter: UInt8?
    @ObservationIgnored private var packetTimer: Timer?

    init() {
        let defaults = UserDefaults.standard
        pauseMode = PauseMode(rawValue: defaults.string(forKey: "pause.mode") ?? "") ?? .toggle
        recenterCountdownEnabled = defaults.bool(forKey: "recenter.countdown")
        soundCues = defaults.bool(forKey: "sound.cues")
        startTrackingOnLaunch = defaults.bool(forKey: "launch.startTracking")
        startMinimized = defaults.bool(forKey: "launch.minimized")
        let observed = defaults.double(forKey: "drift.yaw.observed")
        let strength = defaults.object(forKey: "drift.yaw.strength") as? Double ?? 1
        yawDriftObserved = observed.isFinite ? min(5, max(-5, observed)) : 0
        yawDriftStrength = strength.isFinite ? min(1, max(0, strength)) : 1
        let applied = defaults.double(forKey: "drift.yaw.applied")
        yawDriftApplied = applied.isFinite ? min(5, max(-5, applied)) : 0
        engine.relay.model = self
        loadSettings()
        let stored = ProfileStore.load(importedSmoothing: smoothing)
        profiles = stored.profiles
        activeProfileID = stored.active
        if let profile = activeProfile {
            smoothing = profile.smoothing
            outputs = profile.outputs
        }
        pushOutputs()
        if let handle = engine.raw, !sht_set_yaw_drift(handle, yawDriftApplied) {
            yawDriftApplied = 0
        }
        if engine.raw == nil {
            connectionState = .failed(message: "Could not create the tracking engine.")
        }
        refreshDiagnostics(force: true)
        HotKeyManager.shared.onEvent = { [weak self] action, pressed in
            self?.handleHotKey(action, pressed: pressed)
        }
        HotKeyManager.shared.registerAll()
        shortcutFailures = HotKeyManager.shared.failures
        packetTimer = Timer.scheduledTimer(withTimeInterval: 1, repeats: true) { [weak self] _ in
            MainActor.assumeIsolated { self?.tick() }
        }
    }

    // MARK: Status helpers

    var activeProfile: TrackingProfile? { profiles.first { $0.id == activeProfileID } }

    var statusKind: StatusKind {
        switch connectionState {
        case .connected: isPaused ? .paused : .live
        case .scanning, .reconnecting: .waiting
        case .permissionDenied, .failed: .problem
        case .stopped: .stopped
        }
    }

    var statusTitle: String {
        switch connectionState {
        case .stopped: "Stopped"
        case .scanning: "Looking for headset"
        case .connected: isPaused ? "Paused" : "Live"
        case .reconnecting: "Reconnecting"
        case .permissionDenied: "Permission required"
        case .failed: "Needs attention"
        }
    }

    var statusDetail: String {
        switch connectionState {
        case .stopped: "Start tracking when a compatible headset is connected."
        case .scanning: "Looking for a verified Android Head Tracker."
        case let .connected(device):
            isPaused ? "\(device) · output paused, sensor still running" : device
        case let .reconnecting(message), let .permissionDenied(message), let .failed(message):
            message
        }
    }

    var statusSymbol: String {
        switch statusKind {
        case .live: "dot.radiowaves.left.and.right"
        case .paused: "pause.circle.fill"
        case .waiting: "arrow.triangle.2.circlepath"
        case .problem: "exclamationmark.triangle.fill"
        case .stopped: "stop.circle"
        }
    }

    var menuBarSymbol: String {
        switch statusKind {
        case .live: "headphones"
        case .paused: "pause.circle"
        case .waiting: "arrow.triangle.2.circlepath"
        case .problem: "exclamationmark.triangle"
        case .stopped: "headphones"
        }
    }

    var packetAge: TimeInterval? { lastSampleAt.map { Date().timeIntervalSince($0) } }

    var setupSteps: [SetupStep] {
        let raw = lastStatusRaw
        let permissionFailed = raw == UInt32(SHT_STATUS_PERMISSION_DENIED.rawValue)
        let notVisible = raw == UInt32(SHT_STATUS_NOT_VISIBLE.rawValue)
        let notVerified = raw == UInt32(SHT_STATUS_NOT_VERIFIED.rawValue)
            || raw == UInt32(SHT_STATUS_FEATURE_WRITE_FAILED.rawValue)
        let udpFailed = raw == UInt32(SHT_STATUS_UDP_ERROR.rawValue)
        let started = isRunning || hasReceivedSample || permissionFailed || udpFailed

        func state(done: Bool, failed: Bool, reached: Bool) -> SetupStep.State {
            if done { return .done }
            if failed { return .failed }
            return reached ? .active : .pending
        }

        let permissionDone = started && !permissionFailed
        let headsetDone = hasReceivedSample || notVerified
        let verifiedDone = hasReceivedSample
        var steps: [SetupStep] = []
        steps.append(SetupStep(
            id: 0, title: "Input Monitoring",
            detail: permissionFailed ? "macOS has not granted access to the headset sensor."
                : "Lets the app read the head-tracking sensor.",
            state: state(done: permissionDone, failed: permissionFailed, reached: started),
            actionTitle: permissionFailed ? "Open Settings" : nil))
        steps.append(SetupStep(
            id: 1, title: "Headset visible",
            detail: notVisible ? "Connect the headset to this Mac in Bluetooth settings."
                : "A paired headset advertises its sensor.",
            state: state(done: headsetDone, failed: notVisible, reached: permissionDone),
            actionTitle: notVisible ? "Bluetooth Settings" : nil))
        steps.append(SetupStep(
            id: 2, title: "Sensor verified",
            detail: notVerified ? "The device did not identify as an Android Head Tracker."
                : "The HID collection carries the head-tracker marker.",
            state: state(done: verifiedDone, failed: notVerified, reached: headsetDone),
            actionTitle: nil))
        steps.append(SetupStep(
            id: 3, title: "First sample",
            detail: "Motion reports arrive from the headset.",
            state: state(done: hasReceivedSample, failed: false, reached: verifiedDone || isRunning && permissionDone),
            actionTitle: nil))
        steps.append(SetupStep(
            id: 4, title: "Pose is changing",
            detail: motionVerified ? "Movement detected."
                : "Nod or turn your head. A still head can send identical samples.",
            state: state(done: motionVerified, failed: false, reached: hasReceivedSample),
            actionTitle: nil))
        let sending = packetsSent > 0 && outputs.anyEnabled && !isPaused
        steps.append(SetupStep(
            id: 5, title: "Output sending",
            detail: udpFailed ? "The loopback UDP socket could not open. Choose another base port."
                : !outputs.anyEnabled ? "Every output is switched off."
                : isPaused ? "Output is paused."
                : "Datagrams leave this Mac. A successful send does not prove a game received them.",
            state: state(done: sending, failed: udpFailed || (hasReceivedSample && !outputs.anyEnabled),
                         reached: hasReceivedSample),
            actionTitle: nil))
        return steps
    }

    // MARK: Lifecycle

    func start() {
        guard !isRunning, let handle = engine.raw else { return }
        applyFilterSettings(save: false)
        guard pushOutputs() else {
            connectionState = .failed(message: outputError ?? "Output settings are invalid.")
            return
        }
        let context = Unmanaged.passUnretained(engine.relay).toOpaque()
        if sht_start(
            handle,
            udpPort,
            trackerSampleCallback,
            trackerStatusCallback,
            context
        ) {
            isRunning = true
            connectionState = .scanning
            lastStatusRaw = UInt32(SHT_STATUS_SCANNING.rawValue)
            hasReceivedSample = false
            motionVerified = false
            motionRange = nil
            lastResetCounter = nil
            session = SessionSummary(startedAt: Date())
            streamStartedAt = nil
        } else {
            connectionState = .failed(
                message: "Could not start tracking. Check the UDP and OSC ports and try again."
            )
        }
    }

    func stop() {
        guard let handle = engine.raw else { return }
        cancelRecenterCountdown()
        if driftRunning { cancelDriftTest(reason: "Tracking stopped.") }
        sht_stop(handle)
        isRunning = false
        connectionState = .stopped
        lastStatusRaw = UInt32(SHT_STATUS_STOPPED.rawValue)
        packetsPerSecond = 0
    }

    func toggleRunning() {
        if isRunning { stop() } else { start() }
    }

    // MARK: Recenter (Q04, Q05)

    func requestRecenter() {
        if recenterCountdown != nil {
            cancelRecenterCountdown()
            return
        }
        if recenterCountdownEnabled { startRecenterCountdown() } else { recenter() }
    }

    func recenter() {
        guard isRunning, let handle = engine.raw else { return }
        cancelRecenterCountdown()
        sht_recenter(handle)
        awaitingRecenterSample = true
        session.recenterCount += 1
        if driftRunning { driftAnalyzer.interrupt("Recentered during the test.") }
        playCue("Tink")
    }

    func startRecenterCountdown() {
        guard isRunning else { return }
        cancelRecenterCountdown()
        recenterCountdown = 3
        countdownTask = Task { @MainActor [weak self] in
            for remaining in stride(from: 2, through: 0, by: -1) {
                try? await Task.sleep(for: .seconds(1))
                guard let self, !Task.isCancelled else { return }
                if remaining == 0 {
                    self.recenterCountdown = nil
                    self.recenter()
                } else {
                    self.recenterCountdown = remaining
                }
            }
        }
    }

    func cancelRecenterCountdown() {
        countdownTask?.cancel()
        countdownTask = nil
        recenterCountdown = nil
    }

    // MARK: Pause (Q06)

    func setPaused(_ paused: Bool) {
        guard let handle = engine.raw, paused != isPaused else { return }
        sht_set_paused(handle, paused)
        isPaused = paused
        playCue(paused ? "Pop" : "Purr")
        refreshDiagnostics(force: true)
    }

    func togglePause() { setPaused(!isPaused) }

    func recenterAndResume() {
        recenter()
        setPaused(false)
    }

    private func handleHotKey(_ action: HotKeyAction, pressed: Bool) {
        switch action {
        case .recenter:
            if pressed { requestRecenter() }
        case .pause:
            switch pauseMode {
            case .toggle: if pressed { togglePause() }
            case .hold: setPaused(pressed)
            }
        }
    }

    func setShortcut(_ combo: KeyCombo?, for action: HotKeyAction) {
        HotKeyManager.shared.setCombo(combo, for: action)
        shortcutFailures = HotKeyManager.shared.failures
    }

    func shortcut(for action: HotKeyAction) -> KeyCombo? {
        HotKeyManager.shared.combo(for: action)
    }

    func suspendShortcuts() { HotKeyManager.shared.unregisterAll() }

    func resumeShortcuts() {
        HotKeyManager.shared.registerAll()
        shortcutFailures = HotKeyManager.shared.failures
    }

    // MARK: Profiles and outputs (Q19, Q20, Q26)

    func activateProfile(_ id: UUID) {
        guard let profile = profiles.first(where: { $0.id == id }) else { return }
        activeProfileID = id
        smoothing = profile.smoothing
        outputs = profile.outputs
        applyFilterSettings(save: true)
        pushOutputs()
        ProfileStore.save(profiles, active: activeProfileID)
    }

    func duplicateProfile(_ id: UUID) {
        guard let source = profiles.first(where: { $0.id == id }) else { return }
        var copy = source
        copy.id = UUID()
        copy.name = uniqueName("\(source.name) copy")
        copy.builtIn = false
        profiles.append(copy)
        ProfileStore.save(profiles, active: activeProfileID)
    }

    func renameProfile(_ id: UUID, to name: String) {
        let trimmed = name.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !trimmed.isEmpty, let index = profiles.firstIndex(where: { $0.id == id }) else { return }
        profiles[index].name = trimmed
        ProfileStore.save(profiles, active: activeProfileID)
    }

    func deleteProfile(_ id: UUID) {
        guard profiles.count > 1, let index = profiles.firstIndex(where: { $0.id == id }) else { return }
        profiles.remove(at: index)
        if activeProfileID == id { activateProfile(profiles[0].id) }
        ProfileStore.save(profiles, active: activeProfileID)
    }

    /// Writes the live smoothing and outputs into the active profile.
    private func storeIntoActiveProfile() {
        guard let index = profiles.firstIndex(where: { $0.id == activeProfileID }) else { return }
        profiles[index].smoothing = smoothing
        profiles[index].outputs = outputs
        ProfileStore.save(profiles, active: activeProfileID)
    }

    func updateOutputs(_ change: (inout OutputSettings) -> Void) {
        var candidate = outputs
        change(&candidate)
        if let problem = validate(candidate, basePort: udpPort) {
            outputError = problem
            return
        }
        outputs = candidate
        pushOutputs()
        storeIntoActiveProfile()
    }

    func updateBasePort(_ port: UInt16) {
        if let problem = validate(outputs, basePort: port) {
            outputError = problem
            return
        }
        udpPort = port
        outputError = nil
        saveSettings()
    }

    func validate(_ settings: OutputSettings, basePort: UInt16) -> String? {
        if basePort < 1 || basePort > 65534 { return "The base port must be between 1 and 65534." }
        if settings.oscEnabled {
            if settings.oscPort < 1 || settings.oscPort > 65534 {
                return "The OSC port must be between 1 and 65534."
            }
            if settings.oscPort == basePort || settings.oscPort == basePort &+ 1 {
                return "OSC port \(settings.oscPort) collides with OpenTrack \(basePort) / JSON \(basePort &+ 1)."
            }
        }
        return nil
    }

    @discardableResult
    private func pushOutputs() -> Bool {
        guard let handle = engine.raw else { return false }
        if let problem = validate(outputs, basePort: udpPort) {
            outputError = problem
            return false
        }
        if sht_set_outputs(handle, outputs.openTrack, outputs.json, outputs.effectiveOscPort),
           sht_set_response(handle, outputs.gain ?? 1, outputs.deadZone ?? 0) {
            outputError = nil
            return true
        }
        outputError = "The tracker rejected these outputs; the OSC port collides with the running base port."
        return false
    }

    private func uniqueName(_ base: String) -> String {
        var name = base
        var counter = 2
        while profiles.contains(where: { $0.name == name }) {
            name = "\(base) \(counter)"
            counter += 1
        }
        return name
    }

    // MARK: Filter settings

    /// Applies axes and smoothing live. `save` persists them; the axis check
    /// previews without saving until the user confirms (Q03).
    func applyFilterSettings(save: Bool = true) {
        guard let handle = engine.raw else { return }
        let source = axisSource
        guard source.count == 3 else { return }
        let signs = [invertX ? -1.0 : 1.0,
                     invertY ? -1.0 : 1.0,
                     invertZ ? -1.0 : 1.0]
        source.withUnsafeBufferPointer { sourceBuffer in
            signs.withUnsafeBufferPointer { signBuffer in
                sht_set_filter(handle, smoothing, sourceBuffer.baseAddress, signBuffer.baseAddress)
            }
        }
        if save {
            saveSettings()
            storeIntoActiveProfile()
        }
    }

    var currentAxis: AxisSnapshot {
        AxisSnapshot(order: axisOrder, invertX: invertX, invertY: invertY, invertZ: invertZ)
    }

    var hasUnsavedAxisChanges: Bool { currentAxis != savedAxis }

    private var axisSource: [UInt32] {
        axisOrder.map { axis in
            switch axis {
            case "X": 0 as UInt32
            case "Y": 1 as UInt32
            default: 2 as UInt32
            }
        }
    }

    func saveSettings() {
        let source = axisSource
        guard source.count == 3 else { return }
        var config = SHTConfig()
        config.smoothing = smoothing
        config.udp_port = udpPort
        config.axis_source.0 = source[0]
        config.axis_source.1 = source[1]
        config.axis_source.2 = source[2]
        config.axis_sign.0 = invertX ? -1 : 1
        config.axis_sign.1 = invertY ? -1 : 1
        config.axis_sign.2 = invertZ ? -1 : 1
        if sht_save_config(&config) { savedAxis = currentAxis }
    }

    /// Restores the persisted axis mapping, discarding an unsaved preview.
    func revertAxisPreview() {
        axisOrder = savedAxis.order
        invertX = savedAxis.invertX
        invertY = savedAxis.invertY
        invertZ = savedAxis.invertZ
        applyFilterSettings(save: false)
    }

    // MARK: Launch preferences (Q16)

    func setLaunchAtLogin(_ enabled: Bool) {
        do {
            if enabled { try SMAppService.mainApp.register() } else { try SMAppService.mainApp.unregister() }
            launchAtLoginError = nil
        } catch {
            launchAtLoginError = error.localizedDescription
        }
        launchAtLogin = SMAppService.mainApp.status == .enabled
    }

    // MARK: Drift test (Q09)

    func startDriftTest(duration: TimeInterval) {
        guard isRunning, hasReceivedSample else { return }
        driftAnalyzer = DriftAnalyzer()
        driftDuration = duration
        let now = Date()
        driftStartedAt = now
        driftAppliedCorrection = yawDriftApplied
        driftWarmUp = streamStartedAt.map { now.timeIntervalSince($0) } ?? 0
        driftProgress = 0
        driftRunning = true
    }

    /// Stages an observed rate and strength without applying them.
    func stageYawDrift(observed: Double? = nil, strength: Double? = nil) {
        if let observed, observed.isFinite { yawDriftObserved = min(5, max(-5, observed)) }
        if let strength, strength.isFinite { yawDriftStrength = min(1, max(0, strength)) }
        let defaults = UserDefaults.standard
        defaults.set(yawDriftObserved, forKey: "drift.yaw.observed")
        defaults.set(yawDriftStrength, forKey: "drift.yaw.strength")
    }

    /// Explicit apply: the engine subtracts observed × strength from here on.
    @discardableResult
    func applyYawDrift() -> Bool {
        let effective = min(5, max(-5, yawDriftObserved * yawDriftStrength))
        guard let handle = engine.raw, sht_set_yaw_drift(handle, effective) else { return false }
        yawDriftApplied = effective
        UserDefaults.standard.set(effective, forKey: "drift.yaw.applied")
        if driftRunning { driftAnalyzer.interrupt("The drift correction changed during the test.") }
        return true
    }

    /// Turns the correction off and clears the staged rate.
    func resetYawDrift() {
        stageYawDrift(observed: 0, strength: 1)
        if let handle = engine.raw { _ = sht_set_yaw_drift(handle, 0) }
        yawDriftApplied = 0
        UserDefaults.standard.set(0.0, forKey: "drift.yaw.applied")
        if driftRunning { driftAnalyzer.interrupt("The drift correction changed during the test.") }
    }

    func cancelDriftTest(reason: String = "Cancelled.") {
        guard driftRunning else { return }
        driftAnalyzer.interrupt(reason)
        finishDriftTest()
    }

    private func finishDriftTest() {
        driftRunning = false
        driftProgress = 1
        var result = driftAnalyzer.finish(at: Date())
        result.appliedYawCorrection = driftAppliedCorrection
        result.warmUpSeconds = driftWarmUp
        driftResults.insert(result, at: 0)
        if driftResults.count > 6 { driftResults.removeLast(driftResults.count - 6) }
    }

    // MARK: Sample and status intake

    fileprivate func accept(_ sample: SampleSnapshot) {
        guard isRunning else { return }
        let now = Date()
        if let last = lastSampleAt, now.timeIntervalSince(last) > DriftAnalyzer.gapThreshold, hasReceivedSample {
            session.gapCount += 1
        }
        if let lastResetCounter, lastResetCounter != sample.resetCounter {
            session.resetCount += 1
        }
        lastResetCounter = sample.resetCounter
        if sample.latencyMs >= 0 {
            session.latencyReported = true
            session.lastLatencyMs = sample.latencyMs
        }
        lastSampleAt = now
        if !hasReceivedSample || streamStartedAt == nil { streamStartedAt = now }
        hasReceivedSample = true
        yaw = sample.yaw
        pitch = sample.pitch
        roll = sample.roll
        packetsPerSecond = sample.packetsPerSecond
        gyroscope = sample.gyroscope
        accelerometer = sample.accelerometer
        if isPaused != sample.paused { isPaused = sample.paused }
        trackMotion(SIMD3(sample.yaw, sample.pitch, sample.roll))
        if awaitingRecenterSample {
            awaitingRecenterSample = false
            recenterConfirmedAt = now
        }
        history.append(OrientationPoint(
            id: nextPointID,
            yaw: sample.yaw,
            pitch: sample.pitch,
            roll: sample.roll
        ))
        nextPointID &+= 1
        if history.count > 300 {
            history.removeFirst(history.count - 300)
        }
        if driftRunning, let started = driftStartedAt {
            let elapsed = now.timeIntervalSince(started)
            driftAnalyzer.add(time: elapsed, yaw: sample.yaw, pitch: sample.pitch,
                              roll: sample.roll, resetCounter: sample.resetCounter)
            driftProgress = min(1, elapsed / driftDuration)
            if elapsed >= driftDuration || driftAnalyzer.interruption != nil { finishDriftTest() }
        }
        refreshDiagnostics()
    }

    private func trackMotion(_ pose: SIMD3<Double>) {
        guard !motionVerified else { return }
        if var range = motionRange {
            range.min = pointwiseMin(range.min, pose)
            range.max = pointwiseMax(range.max, pose)
            motionRange = range
            let spread = range.max - range.min
            if max(spread.x, spread.y, spread.z) > 4 { motionVerified = true }
        } else {
            motionRange = (pose, pose)
        }
    }

    fileprivate func accept(_ status: StatusSnapshot) {
        lastStatusRaw = status.rawValue
        switch status.rawValue {
        case UInt32(SHT_STATUS_STOPPED.rawValue):
            isRunning = false
            connectionState = .stopped
        case UInt32(SHT_STATUS_SCANNING.rawValue):
            connectionState = .scanning
        case UInt32(SHT_STATUS_CONNECTED.rawValue):
            let prefix = "Connected: "
            let device = status.message.hasPrefix(prefix)
                ? String(status.message.dropFirst(prefix.count))
                : status.message
            connectionState = .connected(device: device)
            playCue("Glass")
        case UInt32(SHT_STATUS_RECONNECTING.rawValue):
            connectionState = .reconnecting(message: status.message)
            disconnected()
        case UInt32(SHT_STATUS_PERMISSION_DENIED.rawValue):
            isRunning = false
            connectionState = .permissionDenied(message: status.message)
        case UInt32(SHT_STATUS_NOT_VISIBLE.rawValue):
            connectionState = .reconnecting(message: "Not visible: \(status.message)")
            disconnected()
        case UInt32(SHT_STATUS_NOT_VERIFIED.rawValue):
            connectionState = .failed(message: "Not verified: \(status.message)")
        case UInt32(SHT_STATUS_FEATURE_WRITE_FAILED.rawValue):
            connectionState = .failed(message: "Feature configuration: \(status.message)")
        case UInt32(SHT_STATUS_STREAM_TIMEOUT.rawValue):
            connectionState = .reconnecting(message: "Stream timeout: \(status.message)")
            disconnected()
        case UInt32(SHT_STATUS_UDP_ERROR.rawValue):
            isRunning = false
            connectionState = .failed(message: "UDP: \(status.message)")
        default:
            isRunning = false
            connectionState = .failed(message: status.message)
        }
        refreshDiagnostics(force: true)
    }

    private func disconnected() {
        if driftRunning { driftAnalyzer.interrupt("The headset disconnected.") ; finishDriftTest() }
        streamStartedAt = nil
        playCue("Basso")
    }

    private func tick() {
        guard let handle = engine.raw else { return }
        let sent = sht_packets_sent(handle)
        if sent != packetsSent { packetsSent = sent }
        if driftRunning, let started = driftStartedAt {
            let elapsed = Date().timeIntervalSince(started)
            driftProgress = min(1, elapsed / driftDuration)
            if elapsed > driftDuration + DriftAnalyzer.interruptionThreshold {
                driftAnalyzer.interrupt("No samples arrived near the end of the test.")
                finishDriftTest()
            }
        }
        if let confirmed = recenterConfirmedAt, Date().timeIntervalSince(confirmed) > 2.5 {
            recenterConfirmedAt = nil
        }
    }

    private func playCue(_ name: String) {
        guard soundCues else { return }
        NSSound(named: NSSound.Name(name))?.play()
    }

    func copyDiagnostics() {
        refreshDiagnostics(force: true)
        NSPasteboard.general.clearContents()
        NSPasteboard.general.setString(diagnosticsText, forType: .string)
    }

    func refreshDiagnostics(force: Bool = false) {
        guard let handle = engine.raw else { return }
        let now = Date()
        guard force || now >= nextDiagnosticsRefresh else { return }
        nextDiagnosticsRefresh = now.addingTimeInterval(1)
        let required = sht_get_diagnostics(handle, nil, 0)
        guard required > 1 else { return }
        var buffer = [CChar](repeating: 0, count: max(required + 2048, 8192))
        let written = buffer.withUnsafeMutableBufferPointer { pointer in
            sht_get_diagnostics(handle, pointer.baseAddress, pointer.count)
        }
        guard written > 1, written <= buffer.count else { return }
        diagnosticsText = String(
            decoding: buffer.prefix { $0 != 0 }.map { UInt8(bitPattern: $0) },
            as: UTF8.self
        )
    }

    private func loadSettings() {
        var config = SHTConfig()
        guard sht_load_config(&config) else { return }
        let source = [config.axis_source.0, config.axis_source.1, config.axis_source.2]
        guard Set(source).count == 3, source.allSatisfy({ $0 < 3 }) else { return }
        axisOrder = String(source.map {
            $0 == 0 ? Character("X") : $0 == 1 ? Character("Y") : Character("Z")
        })
        smoothing = config.smoothing
        udpPort = config.udp_port
        invertX = config.axis_sign.0 < 0
        invertY = config.axis_sign.1 < 0
        invertZ = config.axis_sign.2 < 0
        savedAxis = currentAxis
    }

    /// Releases the headset before the process exits (Q07).
    func shutdown() {
        packetTimer?.invalidate()
        HotKeyManager.shared.unregisterAll()
        stop()
    }
}
