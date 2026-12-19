import AppKit
import SwiftUI

/// Owns the tracker so it outlives the window: closing the window keeps the
/// session running in the menu bar, and Quit always releases the headset.
@MainActor
final class AppDelegate: NSObject, NSApplicationDelegate {
    static private(set) var terminating = false
    let tracker = TrackerModel()
    let headphones = HeadphonesModel()

    func applicationShouldTerminate(_ sender: NSApplication) -> NSApplication.TerminateReply {
        AppDelegate.terminating = true
        return .terminateNow
    }

    func applicationDidFinishLaunching(_ notification: Notification) {
        if tracker.startTrackingOnLaunch {
            tracker.start()
        }
        if tracker.startMinimized {
            Task { @MainActor in
                for window in NSApp.windows where window.identifier?.rawValue.hasPrefix("main") == true {
                    window.close()
                }
            }
        }
    }

    func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool {
        false
    }

    func applicationWillTerminate(_ notification: Notification) {
        tracker.shutdown()
        headphones.shutdown()
    }
}

@main
struct SonyHeadTrackerApp: App {
    @NSApplicationDelegateAdaptor(AppDelegate.self) private var appDelegate

    var body: some Scene {
        Window("Sony Head Tracker", id: "main") {
            ContentView(tracker: appDelegate.tracker, headphones: appDelegate.headphones)
                .frame(minWidth: 900, minHeight: 620)
                .preferredColorScheme(.dark)
        }
        .windowStyle(.hiddenTitleBar)
        .commands {
            CommandGroup(replacing: .newItem) {}
            CommandMenu("Tracking") {
                TrackingCommands(tracker: appDelegate.tracker)
            }
        }

        MenuBarExtra {
            MenuBarView(tracker: appDelegate.tracker, headphones: appDelegate.headphones)
                .preferredColorScheme(.dark)
        } label: {
            Image(systemName: appDelegate.tracker.menuBarSymbol)
                .accessibilityLabel("Sony Head Tracker: \(appDelegate.tracker.statusTitle)")
        }
        .menuBarExtraStyle(.window)

        Settings {
            SettingsView(tracker: appDelegate.tracker)
                .frame(width: 480, height: 460)
                .preferredColorScheme(.dark)
        }
    }
}

/// Menu commands double as the fallback when a global shortcut cannot register.
private struct TrackingCommands: View {
    let tracker: TrackerModel

    var body: some View {
        Button(tracker.isRunning ? "Stop Tracking" : "Start Tracking") {
            tracker.toggleRunning()
        }
        .keyboardShortcut("t", modifiers: .command)

        Button("Recenter") {
            tracker.requestRecenter()
        }
        .keyboardShortcut("r", modifiers: .command)
        .disabled(!tracker.isRunning)

        Button(tracker.isPaused ? "Resume Output" : "Pause Output") {
            tracker.togglePause()
        }
        .keyboardShortcut("p", modifiers: [.command, .shift])
        .disabled(!tracker.isRunning)

        Button("Recenter and Resume") {
            tracker.recenterAndResume()
        }
        .disabled(!tracker.isRunning || !tracker.isPaused)

        Divider()

        Menu("Profile") {
            ForEach(tracker.profiles) { profile in
                Button {
                    tracker.activateProfile(profile.id)
                } label: {
                    if profile.id == tracker.activeProfileID {
                        Label(profile.name, systemImage: "checkmark")
                    } else {
                        Text(profile.name)
                    }
                }
            }
        }
    }
}
