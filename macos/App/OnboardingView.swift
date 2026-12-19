import SwiftUI

/// First-run guide: headset, permission, outputs, then everyday controls.
/// Every step can be skipped and the guide reopened from Settings.
struct OnboardingView: View {
    let tracker: TrackerModel
    let finish: () -> Void
    @State private var page = 0

    private let pageCount = 5

    var body: some View {
        VStack(spacing: 0) {
            HStack(spacing: 6) {
                ForEach(0..<pageCount, id: \.self) { index in
                    Capsule()
                        .fill(index <= page ? Theme.mint : Theme.stroke)
                        .frame(height: 4)
                }
            }
            .padding(.horizontal, 28)
            .padding(.top, 24)
            .accessibilityElement(children: .ignore)
            .accessibilityLabel("Step \(page + 1) of \(pageCount)")

            Group {
                switch page {
                case 0: welcome
                case 1: headset
                case 2: permission
                case 3: outputs
                default: controls
                }
            }
            .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .topLeading)
            .padding(28)
            .transition(.opacity)

            HStack {
                Button("Skip Guide", action: finish)
                    .buttonStyle(.link)
                    .foregroundStyle(Theme.textSecondary)
                Spacer()
                if page > 0 {
                    Button("Back") { withAnimation { page -= 1 } }
                        .buttonStyle(.mintSecondary)
                }
                Button(page == pageCount - 1 ? "Done" : "Continue") {
                    if page == pageCount - 1 { finish() } else { withAnimation { page += 1 } }
                }
                .buttonStyle(.mint)
                .keyboardShortcut(.defaultAction)
            }
            .padding(20)
            .background(Theme.surface)
        }
        .frame(width: 620, height: 500)
        .background(Theme.background)
        .preferredColorScheme(.dark)
    }

    private var welcome: some View {
        OnboardingPage(symbol: "headphones", title: "Head tracking from your headphones",
                       text: "Sony Head Tracker reads the motion sensor in compatible Sony headphones "
                       + "and sends your head pose to OpenTrack, your own tools, or spatial-audio apps. "
                       + "No camera or extra hardware.") {
            bullet("dot.radiowaves.left.and.right", "Runs locally. Poses are sent only to 127.0.0.1.")
            bullet("menubar.rectangle", "Lives in the menu bar so you can keep playing.")
            bullet("lock.shield", "Unofficial; not affiliated with or endorsed by Sony.")
        }
    }

    private var headset: some View {
        OnboardingPage(symbol: "wave.3.right", title: "Connect your headset",
                       text: "Pair the headset with this Mac in Bluetooth settings and make sure it is "
                       + "connected here, not only to your phone. Some models expose the sensor only "
                       + "after audio has played once; the app handles that automatically.") {
            Button("Open Bluetooth Settings", systemImage: "gearshape") {
                SystemLinks.open(SystemLinks.bluetooth)
            }
            .buttonStyle(.mintSecondary)
        }
    }

    private var permission: some View {
        OnboardingPage(symbol: "lock.open", title: "Allow Input Monitoring",
                       text: "macOS treats the head-tracking sensor as an input device. When you first "
                       + "start tracking, macOS asks for Input Monitoring. If you miss the prompt, enable "
                       + "Sony Head Tracker in Privacy & Security, then relaunch.") {
            HStack {
                Button("Open Privacy Settings", systemImage: "gearshape") {
                    SystemLinks.open(SystemLinks.inputMonitoring)
                }
                .buttonStyle(.mintSecondary)
                Button(tracker.isRunning ? "Tracking Started" : "Start Tracking Now", systemImage: "play.fill") {
                    tracker.start()
                }
                .buttonStyle(.mint)
                .disabled(tracker.isRunning)
            }
            Label(tracker.statusTitle, systemImage: tracker.statusSymbol)
                .foregroundStyle(Theme.textSecondary)
        }
    }

    private var outputs: some View {
        OnboardingPage(symbol: "point.3.connected.trianglepath.dotted", title: "Pick your outputs",
                       text: "OpenTrack and JSON are on by default on ports \(tracker.udpPort) and "
                       + "\(Int(tracker.udpPort) + 1). Profiles switch smoothing and outputs together.") {
            Picker("Starting profile", selection: Binding(
                get: { tracker.activeProfileID },
                set: { tracker.activateProfile($0) }
            )) {
                ForEach(tracker.profiles) { profile in
                    Text(profile.name).tag(profile.id)
                }
            }
            .frame(maxWidth: 320)
            Text("Studio sends OSC /ypr for spatial-audio receivers and turns OpenTrack off. "
                 + "Fine-tune ports in Outputs at any time.")
                .font(.caption)
                .foregroundStyle(Theme.textSecondary)
        }
    }

    private var controls: some View {
        OnboardingPage(symbol: "command", title: "Stay in the game",
                       text: "These work while a game is frontmost. Change them in Shortcuts.") {
            bullet("scope", "Recenter: \(tracker.shortcut(for: .recenter)?.display ?? "not set")")
            bullet("pause.fill", "Pause output: \(tracker.shortcut(for: .pause)?.display ?? "not set")")
            bullet("menubar.arrow.up.rectangle",
                   "Closing the window keeps tracking in the menu bar. Quit from there to release the headset.")
            bullet("scope", "Use Axis Check and Drift in the sidebar to verify your setup.")
        }
    }

    private func bullet(_ symbol: String, _ text: String) -> some View {
        Label {
            Text(text).foregroundStyle(Theme.textPrimary)
        } icon: {
            Image(systemName: symbol).foregroundStyle(Theme.mint)
        }
    }
}

private struct OnboardingPage<Extra: View>: View {
    let symbol: String
    let title: String
    let text: String
    @ViewBuilder let extra: Extra

    var body: some View {
        VStack(alignment: .leading, spacing: 16) {
            ZStack {
                RoundedRectangle(cornerRadius: 16)
                    .fill(Theme.mintDim)
                    .frame(width: 60, height: 60)
                Image(systemName: symbol)
                    .font(.system(size: 26, weight: .semibold))
                    .foregroundStyle(Theme.mint)
            }
            .accessibilityHidden(true)
            Text(title)
                .font(.system(size: 24, weight: .bold))
                .foregroundStyle(Theme.textPrimary)
            Text(text)
                .font(.body)
                .foregroundStyle(Theme.textSecondary)
                .fixedSize(horizontal: false, vertical: true)
            VStack(alignment: .leading, spacing: 10) { extra }
        }
    }
}
