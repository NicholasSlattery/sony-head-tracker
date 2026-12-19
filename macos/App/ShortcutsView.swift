import AppKit
import SwiftUI

/// Editable global shortcuts (Q05) with pause mode (Q06) and recenter
/// countdown (Q04). Registration failures are shown next to the shortcut.
struct ShortcutsView: View {
    @Bindable var tracker: TrackerModel

    var body: some View {
        PageScaffold(title: "Shortcuts",
                     subtitle: "Recenter and pause from inside a game, without switching apps.") {
            VStack(alignment: .leading, spacing: 4) {
                SectionTitle(title: "Global shortcuts", systemImage: "command")
                    .padding(.bottom, 8)
                ForEach(HotKeyAction.allCases, id: \.rawValue) { action in
                    ShortcutRow(tracker: tracker, action: action)
                    if action != HotKeyAction.allCases.last {
                        Divider().overlay(Theme.stroke)
                    }
                }
                Text("Shortcuts work while other apps are frontmost. If one cannot register, use the "
                     + "Tracking menu (⌘R recenter, ⇧⌘P pause) or the menu bar icon instead.")
                    .font(.caption)
                    .foregroundStyle(Theme.textSecondary)
                    .padding(.top, 8)
            }
            .card()

            VStack(alignment: .leading, spacing: 12) {
                SectionTitle(title: "Behavior", systemImage: "hand.tap")
                Picker("Pause shortcut", selection: $tracker.pauseMode) {
                    ForEach(TrackerModel.PauseMode.allCases) { mode in
                        Text(mode.title).tag(mode)
                    }
                }
                .pickerStyle(.segmented)
                .frame(maxWidth: 360)
                Text("Hold to pause freezes the view only while the keys are down. Pausing keeps "
                     + "reading the sensor, so resuming is instant. Check how your receiver behaves "
                     + "when packets stop; some recenter after a timeout.")
                    .font(.caption)
                    .foregroundStyle(Theme.textSecondary)
                    .fixedSize(horizontal: false, vertical: true)
                Toggle("Three-second countdown before recentering", isOn: $tracker.recenterCountdownEnabled)
                    .toggleStyle(.switch)
                Text("Gives you time to move your hand back from the keyboard and face forward. "
                     + "Press the recenter shortcut again or Cancel to stop it.")
                    .font(.caption)
                    .foregroundStyle(Theme.textSecondary)
                Toggle("Sound cues for recenter, pause and disconnect", isOn: $tracker.soundCues)
                    .toggleStyle(.switch)
            }
            .card()
        }
    }
}

private struct ShortcutRow: View {
    let tracker: TrackerModel
    let action: HotKeyAction
    @State private var recording = false
    @State private var monitor: Any?

    var body: some View {
        HStack(spacing: 12) {
            VStack(alignment: .leading, spacing: 2) {
                Text(action.title).foregroundStyle(Theme.textPrimary)
                if let failure = tracker.shortcutFailures[action] {
                    Label(failure, systemImage: "exclamationmark.triangle.fill")
                        .font(.caption)
                        .foregroundStyle(Theme.danger)
                }
            }
            Spacer()
            Button {
                recording ? stopRecording() : startRecording()
            } label: {
                Text(recording ? "Press keys…" : (tracker.shortcut(for: action)?.display ?? "None"))
                    .font(.system(.body, design: .rounded, weight: .semibold))
                    .frame(minWidth: 110)
            }
            .buttonStyle(MintButtonStyle(prominent: recording))
            .accessibilityLabel("\(action.title) shortcut")
            .accessibilityValue(tracker.shortcut(for: action)?.display ?? "none")
            .accessibilityHint("Activate, then press the new key combination. Escape cancels, Delete clears.")
            Button("Clear") { tracker.setShortcut(nil, for: action) }
                .buttonStyle(.mintSecondary)
                .disabled(tracker.shortcut(for: action) == nil)
            Button("Default") { tracker.setShortcut(action.defaultCombo, for: action) }
                .buttonStyle(.mintSecondary)
        }
        .padding(.vertical, 6)
        .onDisappear(perform: stopRecording)
    }

    private func startRecording() {
        recording = true
        tracker.suspendShortcuts()
        monitor = NSEvent.addLocalMonitorForEvents(matching: .keyDown) { event in
            handle(event)
            return nil
        }
    }

    private func handle(_ event: NSEvent) {
        switch Int(event.keyCode) {
        case 53: // Escape
            stopRecording()
        case 51, 117: // Delete, Forward Delete
            stopRecording()
            tracker.setShortcut(nil, for: action)
        default:
            guard let combo = KeyCombo(event: event) else {
                NSSound.beep()
                return
            }
            stopRecording()
            tracker.setShortcut(combo, for: action)
        }
    }

    private func stopRecording() {
        if let monitor { NSEvent.removeMonitor(monitor) }
        monitor = nil
        if recording {
            recording = false
            tracker.resumeShortcuts()
        }
    }
}
