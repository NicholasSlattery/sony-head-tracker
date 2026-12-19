import SwiftUI

/// Hero card: live status, the one next action, and the controls a player
/// reaches for mid-session (start, recenter, pause).
struct ConnectionHeaderView: View {
    let tracker: TrackerModel

    var body: some View {
        HStack(alignment: .center, spacing: 16) {
            ZStack {
                Circle()
                    .fill(tint.opacity(0.15))
                    .frame(width: 52, height: 52)
                Image(systemName: tracker.statusSymbol)
                    .font(.system(size: 22, weight: .semibold))
                    .foregroundStyle(tint)
                    .symbolEffect(.pulse, isActive: tracker.statusKind == .waiting)
            }
            .accessibilityHidden(true)

            VStack(alignment: .leading, spacing: 4) {
                HStack(spacing: 8) {
                    Text(tracker.statusTitle)
                        .font(.system(size: 20, weight: .semibold))
                        .foregroundStyle(Theme.textPrimary)
                    if tracker.isPaused {
                        StatusPill(text: "Output paused", systemImage: "pause.fill", tint: Theme.warning)
                    }
                    if let countdown = tracker.recenterCountdown {
                        StatusPill(text: "Centering in \(countdown)", systemImage: "timer", tint: Theme.mint)
                    } else if tracker.recenterConfirmedAt != nil {
                        StatusPill(text: "Centered", systemImage: "checkmark", tint: Theme.mint)
                            .transition(.opacity)
                    }
                }
                Text(tracker.statusDetail)
                    .font(.callout)
                    .foregroundStyle(Theme.textSecondary)
                    .lineLimit(3)
            }

            Spacer(minLength: 12)

            HStack(spacing: 8) {
                if tracker.isRunning {
                    if tracker.recenterCountdown != nil {
                        Button("Cancel", systemImage: "xmark") { tracker.cancelRecenterCountdown() }
                            .buttonStyle(.mintSecondary)
                    } else {
                        Button("Recenter", systemImage: "scope") { tracker.requestRecenter() }
                            .buttonStyle(.mintSecondary)
                            .help("Make the current head position forward")
                    }
                    Button(tracker.isPaused ? "Resume" : "Pause",
                           systemImage: tracker.isPaused ? "play.fill" : "pause.fill") {
                        tracker.togglePause()
                    }
                    .buttonStyle(.mintSecondary)
                    .help("Hold the receiver's last pose while you look away")
                }
                Button(tracker.isRunning ? "Stop" : "Start Tracking",
                       systemImage: tracker.isRunning ? "stop.fill" : "play.fill") {
                    tracker.toggleRunning()
                }
                .buttonStyle(MintButtonStyle(prominent: !tracker.isRunning))
            }
        }
        .card(padding: 18)
        .animation(.easeOut(duration: 0.2), value: tracker.recenterConfirmedAt)
        .accessibilityElement(children: .contain)
        .accessibilityLabel("Connection: \(tracker.statusTitle). \(tracker.statusDetail)")
    }

    private var tint: Color {
        switch tracker.statusKind {
        case .live: Theme.mint
        case .paused, .waiting: Theme.warning
        case .problem: Theme.danger
        case .stopped: Theme.textSecondary
        }
    }
}
