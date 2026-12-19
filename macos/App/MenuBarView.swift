import AppKit
import SwiftUI

/// Menu bar panel (Q07): live, paused or disconnected status, recenter, pause,
/// profile, open and quit. Quit stops tracking and releases the headset.
struct MenuBarView: View {
    let tracker: TrackerModel
    let headphones: HeadphonesModel
    @Environment(\.openWindow) private var openWindow

    var body: some View {
        VStack(alignment: .leading, spacing: 12) {
            HStack(spacing: 10) {
                Image(systemName: tracker.statusSymbol)
                    .font(.system(size: 18, weight: .semibold))
                    .foregroundStyle(tint)
                    .frame(width: 26)
                    .accessibilityHidden(true)
                VStack(alignment: .leading, spacing: 1) {
                    Text(tracker.statusTitle)
                        .font(.headline)
                        .foregroundStyle(Theme.textPrimary)
                    Text(tracker.statusDetail)
                        .font(.caption)
                        .foregroundStyle(Theme.textSecondary)
                        .lineLimit(2)
                }
                Spacer()
            }

            if tracker.isRunning && tracker.hasReceivedSample {
                HStack(spacing: 8) {
                    mini("Yaw", tracker.yaw, Theme.yaw)
                    mini("Pitch", tracker.pitch, Theme.pitch)
                    mini("Roll", tracker.roll, Theme.roll)
                }
            }

            HStack(spacing: 8) {
                if tracker.isRunning {
                    Button(tracker.recenterCountdown.map { "Cancel \($0)" } ?? "Recenter",
                           systemImage: "scope") {
                        tracker.requestRecenter()
                    }
                    .buttonStyle(.mint)
                    Button(tracker.isPaused ? "Resume" : "Pause",
                           systemImage: tracker.isPaused ? "play.fill" : "pause.fill") {
                        tracker.togglePause()
                    }
                    .buttonStyle(.mintSecondary)
                } else {
                    Button("Start Tracking", systemImage: "play.fill") { tracker.start() }
                        .buttonStyle(.mint)
                }
            }
            if tracker.isPaused {
                Button("Recenter and Resume") { tracker.recenterAndResume() }
                    .buttonStyle(.link)
                    .foregroundStyle(Theme.mint)
            }

            Divider().overlay(Theme.stroke)

            Picker("Profile", selection: Binding(
                get: { tracker.activeProfileID },
                set: { tracker.activateProfile($0) }
            )) {
                ForEach(tracker.profiles) { profile in
                    Text(profile.name).tag(profile.id)
                }
            }
            .help(profileHelp)

            if headphones.phase != .unavailable {
                Divider().overlay(Theme.stroke)
                HeadphonesMenuSection(headphones: headphones) {
                    headphones.pendingReveal = true
                    openWindow(id: "main")
                    NSApp.activate(ignoringOtherApps: true)
                }
            }

            Divider().overlay(Theme.stroke)

            VStack(alignment: .leading, spacing: 2) {
                menuRow("Open Sony Head Tracker", symbol: "macwindow") {
                    openWindow(id: "main")
                    NSApp.activate(ignoringOtherApps: true)
                }
                if tracker.isRunning {
                    menuRow("Stop Tracking", symbol: "stop.fill") { tracker.stop() }
                }
                menuRow("Quit", symbol: "power") { NSApp.terminate(nil) }
            }
            Text("Tracking continues while the window is closed.")
                .font(.caption2)
                .foregroundStyle(Theme.textSecondary)
        }
        .padding(14)
        .frame(width: 300)
        .background(Theme.background)
        .tint(Theme.mint)
    }

    private var profileHelp: String {
        guard let current = tracker.activeProfile else { return "" }
        return tracker.profiles
            .filter { $0.id != current.id }
            .map { profile in
                let changes = profile.changes(from: current)
                return "\(profile.name): " + (changes.isEmpty ? "no changes" : changes.joined(separator: ", "))
            }
            .joined(separator: "\n")
    }

    private var tint: Color {
        switch tracker.statusKind {
        case .live: Theme.mint
        case .paused, .waiting: Theme.warning
        case .problem: Theme.danger
        case .stopped: Theme.textSecondary
        }
    }

    private func mini(_ label: String, _ value: Double, _ color: Color) -> some View {
        VStack(spacing: 2) {
            Text(label).font(.caption2).foregroundStyle(Theme.textSecondary)
            Text("\(value, format: .number.precision(.fractionLength(0)))°")
                .font(.system(.callout, design: .rounded, weight: .semibold).monospacedDigit())
                .foregroundStyle(color)
        }
        .frame(maxWidth: .infinity)
        .padding(.vertical, 6)
        .background(Theme.surface, in: .rect(cornerRadius: 8))
        .accessibilityElement(children: .combine)
    }

    private func menuRow(_ title: String, symbol: String, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            Label(title, systemImage: symbol)
                .frame(maxWidth: .infinity, alignment: .leading)
                .contentShape(.rect)
        }
        .buttonStyle(.plain)
        .foregroundStyle(Theme.textPrimary)
        .padding(.vertical, 4)
    }
}
