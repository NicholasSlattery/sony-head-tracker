import AppKit
import SwiftUI

enum SystemLinks {
    static let inputMonitoring = URL(string: "x-apple.systempreferences:com.apple.preference.security?Privacy_ListenEvent")
    static let bluetooth = URL(string: "x-apple.systempreferences:com.apple.BluetoothSettings")
    static let releases = URL(string: "https://github.com/NicholasSlattery/sony-head-tracker/releases")
    static let compatibilityReport = URL(string: "https://github.com/NicholasSlattery/sony-head-tracker/issues/new?template=compatibility_report.yml")
    static let openTrackProfile = URL(string: "https://github.com/NicholasSlattery/sony-head-tracker/blob/main/extras/opentrack-sony-head-tracker.ini")
    static let macGuide = URL(string: "https://github.com/NicholasSlattery/sony-head-tracker/blob/main/docs/MACOS.md")

    @MainActor
    static func open(_ url: URL?) {
        if let url { NSWorkspace.shared.open(url) }
    }

    /// Relaunch so a newly granted Input Monitoring permission takes effect (Q18).
    @MainActor
    static func relaunch() {
        let configuration = NSWorkspace.OpenConfiguration()
        configuration.createsNewApplicationInstance = true
        NSWorkspace.shared.openApplication(at: Bundle.main.bundleURL, configuration: configuration) { _, _ in
            Task { @MainActor in NSApp.terminate(nil) }
        }
    }
}

struct DashboardView: View {
    let tracker: TrackerModel
    @Binding var selection: AppSection?

    var body: some View {
        PageScaffold(title: "Dashboard", subtitle: "Live head tracking at a glance.") {
            ConnectionHeaderView(tracker: tracker)

            if case .permissionDenied = tracker.connectionState {
                PermissionRecoveryCard(tracker: tracker)
            }

            HStack(alignment: .top, spacing: 16) {
                VStack(spacing: 16) {
                    OrientationReadoutView(tracker: tracker)
                    TelemetryGraphView(history: tracker.history)
                }
                .frame(maxWidth: .infinity)
                VStack(spacing: 16) {
                    SetupChecklistView(tracker: tracker)
                    OutputStatusView(tracker: tracker)
                    SessionSummaryView(tracker: tracker, selection: $selection)
                }
                .frame(width: 300)
            }
        }
    }
}

/// Guided connection check (Q02): every step with the first failure highlighted.
struct SetupChecklistView: View {
    let tracker: TrackerModel

    var body: some View {
        VStack(alignment: .leading, spacing: 10) {
            SectionTitle(title: "Connection check", systemImage: "checklist")
            ForEach(tracker.setupSteps) { step in
                HStack(alignment: .top, spacing: 10) {
                    Image(systemName: symbol(step.state))
                        .foregroundStyle(color(step.state))
                        .frame(width: 18)
                        .accessibilityHidden(true)
                    VStack(alignment: .leading, spacing: 2) {
                        Text(step.title)
                            .font(.callout.weight(.medium))
                            .foregroundStyle(step.state == .pending ? Theme.textSecondary : Theme.textPrimary)
                        if step.state == .active || step.state == .failed {
                            Text(step.detail)
                                .font(.caption)
                                .foregroundStyle(Theme.textSecondary)
                                .fixedSize(horizontal: false, vertical: true)
                        }
                        if let action = step.actionTitle {
                            Button(action) {
                                SystemLinks.open(step.id == 0 ? SystemLinks.inputMonitoring : SystemLinks.bluetooth)
                            }
                            .buttonStyle(.link)
                            .font(.caption)
                        }
                    }
                }
                .accessibilityElement(children: .combine)
                .accessibilityValue(stateName(step.state))
            }
        }
        .card()
    }

    private func symbol(_ state: SetupStep.State) -> String {
        switch state {
        case .done: "checkmark.circle.fill"
        case .active: "circle.dotted"
        case .failed: "xmark.octagon.fill"
        case .pending: "circle"
        }
    }

    private func color(_ state: SetupStep.State) -> Color {
        switch state {
        case .done: Theme.mint
        case .active: Theme.warning
        case .failed: Theme.danger
        case .pending: Theme.textSecondary.opacity(0.6)
        }
    }

    private func stateName(_ state: SetupStep.State) -> String {
        switch state {
        case .done: "done"
        case .active: "in progress"
        case .failed: "failed"
        case .pending: "not reached"
        }
    }
}

private struct PermissionRecoveryCard: View {
    let tracker: TrackerModel

    var body: some View {
        VStack(alignment: .leading, spacing: 10) {
            SectionTitle(title: "Input Monitoring is off", systemImage: "lock.shield")
            Text("macOS treats the head-tracking sensor as an input device. Enable Sony Head Tracker in "
                 + "System Settings → Privacy & Security → Input Monitoring, then check again. "
                 + "If macOS asks, relaunch the app so the change takes effect.")
                .font(.callout)
                .foregroundStyle(Theme.textSecondary)
                .fixedSize(horizontal: false, vertical: true)
            HStack {
                Button("Open Settings", systemImage: "gearshape") { SystemLinks.open(SystemLinks.inputMonitoring) }
                    .buttonStyle(.mint)
                Button("Check Again", systemImage: "arrow.clockwise") { tracker.start() }
                    .buttonStyle(.mintSecondary)
                Button("Relaunch", systemImage: "power") { SystemLinks.relaunch() }
                    .buttonStyle(.mintSecondary)
            }
        }
        .card()
        .overlay(RoundedRectangle(cornerRadius: Theme.cornerRadius).strokeBorder(Theme.danger.opacity(0.5)))
    }
}

/// Local session summary (Q34). Missing latency is labeled, never shown as zero.
private struct SessionSummaryView: View {
    let tracker: TrackerModel
    @Binding var selection: AppSection?

    var body: some View {
        VStack(alignment: .leading, spacing: 10) {
            SectionTitle(title: "This session", systemImage: "clock")
            TimelineView(.periodic(from: .now, by: 1)) { context in
                VStack(spacing: 6) {
                    row("Duration", duration(at: context.date))
                    row("Packet age", packetAge(at: context.date))
                    row("Recenters", "\(tracker.session.recenterCount)")
                    row("Packet gaps", "\(tracker.session.gapCount)")
                    row("Reference resets", "\(tracker.session.resetCount)")
                    row("Latency", tracker.session.latencyReported
                        ? "\(tracker.session.lastLatencyMs.formatted(.number.precision(.fractionLength(1)))) ms"
                        : "Not reported")
                }
            }
            Button("Measure drift…", systemImage: "scope") { selection = .drift }
                .buttonStyle(.mintSecondary)
                .disabled(!tracker.hasReceivedSample)
        }
        .card()
    }

    private func row(_ label: String, _ value: String) -> some View {
        HStack {
            Text(label).foregroundStyle(Theme.textSecondary)
            Spacer()
            Text(value).monospacedDigit().foregroundStyle(Theme.textPrimary)
        }
        .font(.callout)
        .accessibilityElement(children: .combine)
    }

    private func duration(at date: Date) -> String {
        guard let start = tracker.session.startedAt, tracker.isRunning else { return "—" }
        let seconds = Int(date.timeIntervalSince(start))
        return String(format: "%d:%02d:%02d", seconds / 3600, (seconds / 60) % 60, seconds % 60)
    }

    private func packetAge(at date: Date) -> String {
        guard tracker.isRunning, let last = tracker.lastSampleAt else { return "—" }
        let age = date.timeIntervalSince(last)
        return age < 1 ? "< 1 s" : "\(Int(age)) s"
    }
}
