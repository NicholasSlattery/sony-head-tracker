import SwiftUI

/// The standard Settings window: headset axes plus app-wide preferences.
/// Profile-specific smoothing and outputs live in the main window.
struct SettingsView: View {
    @Bindable var tracker: TrackerModel
    @AppStorage("onboarding.v3.complete") private var onboardingComplete = true

    var body: some View {
        Form {
            Section("Headset axes") {
                Picker("Axis order", selection: $tracker.axisOrder) {
                    ForEach(["XYZ", "XZY", "YXZ", "YZX", "ZXY", "ZYX"], id: \.self) {
                        Text($0)
                    }
                }
                HStack {
                    Toggle("Invert X", isOn: $tracker.invertX)
                    Toggle("Invert Y", isOn: $tracker.invertY)
                    Toggle("Invert Z", isOn: $tracker.invertZ)
                }
                Text("Use Axis Check in the main window to verify changes with a live preview.")
                    .font(.caption)
                    .foregroundStyle(.secondary)
            }
            .onChange(of: tracker.axisOrder) { tracker.applyFilterSettings() }
            .onChange(of: tracker.invertX) { tracker.applyFilterSettings() }
            .onChange(of: tracker.invertY) { tracker.applyFilterSettings() }
            .onChange(of: tracker.invertZ) { tracker.applyFilterSettings() }

            Section("Launch") {
                Toggle("Open at login", isOn: Binding(
                    get: { tracker.launchAtLogin },
                    set: { tracker.setLaunchAtLogin($0) }
                ))
                if let error = tracker.launchAtLoginError {
                    Text(error).font(.caption).foregroundStyle(.red)
                }
                Toggle("Start with the window closed (menu bar only)", isOn: $tracker.startMinimized)
                Toggle("Start tracking on launch", isOn: $tracker.startTrackingOnLaunch)
                Text("Each setting is independent and can be turned off here at any time.")
                    .font(.caption)
                    .foregroundStyle(.secondary)
            }

            Section("Help") {
                Button("Show Welcome Guide Again") { onboardingComplete = false }
                Text("The guide appears the next time the main window opens.")
                    .font(.caption)
                    .foregroundStyle(.secondary)
            }
        }
        .formStyle(.grouped)
        .scrollContentBackground(.hidden)
        .background(Theme.background)
        .tint(Theme.mint)
    }
}
