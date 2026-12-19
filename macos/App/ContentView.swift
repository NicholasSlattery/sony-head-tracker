import AppKit
import SwiftUI

enum AppSection: String, CaseIterable, Identifiable, Hashable {
    case dashboard, headphones, axes, drift, outputs, profiles, shortcuts, diagnostics, about

    var id: String { rawValue }

    var title: String {
        switch self {
        case .dashboard: "Dashboard"
        case .headphones: "Headphones"
        case .axes: "Axis Check"
        case .drift: "Drift"
        case .outputs: "Outputs"
        case .profiles: "Profiles"
        case .shortcuts: "Shortcuts"
        case .diagnostics: "Diagnostics"
        case .about: "About"
        }
    }

    var symbol: String {
        switch self {
        case .dashboard: "gauge.with.dots.needle.67percent"
        case .headphones: "headphones"
        case .axes: "move.3d"
        case .drift: "scope"
        case .outputs: "point.3.connected.trianglepath.dotted"
        case .profiles: "slider.horizontal.3"
        case .shortcuts: "command"
        case .diagnostics: "stethoscope"
        case .about: "info.circle"
        }
    }
}

struct ContentView: View {
    let tracker: TrackerModel
    let headphones: HeadphonesModel
    @State private var selection: AppSection? = .dashboard
    @AppStorage("onboarding.v3.complete") private var onboardingComplete = false
    @AppStorage("close.explained.v3") private var closeExplained = false
    @State private var showOnboarding = false

    var body: some View {
        NavigationSplitView {
            Sidebar(tracker: tracker, selection: $selection)
                .navigationSplitViewColumnWidth(min: 200, ideal: 220, max: 260)
        } detail: {
            ZStack {
                Theme.background.ignoresSafeArea()
                detail(for: selection ?? .dashboard)
            }
        }
        .tint(Theme.mint)
        .background(Theme.background)
        .sheet(isPresented: $showOnboarding) {
            OnboardingView(tracker: tracker) {
                onboardingComplete = true
                showOnboarding = false
            }
        }
        .onAppear {
            if !onboardingComplete { showOnboarding = true }
        }
        .onDisappear(perform: explainCloseToMenuBar)
        .onAppear(perform: consumeHeadphonesReveal)
        .onChange(of: headphones.pendingReveal) { _, _ in consumeHeadphonesReveal() }
    }

    private func consumeHeadphonesReveal() {
        guard headphones.pendingReveal else { return }
        headphones.pendingReveal = false
        selection = .headphones
    }

    @ViewBuilder
    private func detail(for section: AppSection) -> some View {
        switch section {
        case .dashboard: DashboardView(tracker: tracker, selection: $selection)
        case .headphones: HeadphonesView(headphones: headphones)
        case .axes: AxisCheckView(tracker: tracker)
        case .drift: DriftView(tracker: tracker)
        case .outputs: OutputsView(tracker: tracker)
        case .profiles: ProfilesView(tracker: tracker)
        case .shortcuts: ShortcutsView(tracker: tracker)
        case .diagnostics: DeviceInspectorView(tracker: tracker)
        case .about: AboutView()
        }
    }

    /// Explains close-to-menu-bar the first time the window closes while a
    /// session is live, with an immediate way to quit instead (Q07).
    private func explainCloseToMenuBar() {
        guard !AppDelegate.terminating, !closeExplained, tracker.isRunning else { return }
        closeExplained = true
        let alert = NSAlert()
        alert.messageText = "Tracking continues in the menu bar"
        alert.informativeText = "Sony Head Tracker keeps streaming while its window is closed. "
            + "Use the headphones icon in the menu bar to recenter, pause, reopen the window or quit. "
            + "Quitting releases the headset."
        alert.addButton(withTitle: "Keep Running")
        alert.addButton(withTitle: "Quit")
        if alert.runModal() == .alertSecondButtonReturn {
            NSApp.terminate(nil)
        }
    }
}

private struct Sidebar: View {
    let tracker: TrackerModel
    @Binding var selection: AppSection?

    var body: some View {
        VStack(alignment: .leading, spacing: 0) {
            HStack(spacing: 10) {
                ZStack {
                    RoundedRectangle(cornerRadius: 9)
                        .fill(Theme.mintDim)
                        .frame(width: 34, height: 34)
                    Image(systemName: "headphones")
                        .foregroundStyle(Theme.mint)
                        .font(.system(size: 16, weight: .semibold))
                }
                .accessibilityHidden(true)
                VStack(alignment: .leading, spacing: 1) {
                    Text("Head Tracker")
                        .font(.system(.headline, weight: .semibold))
                        .foregroundStyle(Theme.textPrimary)
                    Text(tracker.activeProfile?.name ?? "Default")
                        .font(.caption)
                        .foregroundStyle(Theme.textSecondary)
                }
            }
            .padding(.horizontal, 16)
            .padding(.top, 28)
            .padding(.bottom, 14)

            List(AppSection.allCases, selection: $selection) { section in
                Label(section.title, systemImage: section.symbol)
                    .tag(section)
            }
            .scrollContentBackground(.hidden)
            .listStyle(.sidebar)

            SidebarStatus(tracker: tracker)
                .padding(12)
        }
        .background(Theme.sidebar)
    }
}

private struct SidebarStatus: View {
    let tracker: TrackerModel

    var body: some View {
        VStack(alignment: .leading, spacing: 8) {
            HStack(spacing: 8) {
                Image(systemName: tracker.statusSymbol)
                    .foregroundStyle(tint)
                    .accessibilityHidden(true)
                Text(tracker.statusTitle)
                    .font(.callout.weight(.semibold))
                    .foregroundStyle(Theme.textPrimary)
                Spacer()
            }
            if tracker.isRunning {
                Text("\(tracker.packetsPerSecond.formatted(.number.precision(.fractionLength(0)))) pps")
                    .font(.caption.monospacedDigit())
                    .foregroundStyle(Theme.textSecondary)
            }
            Button(tracker.isRunning ? "Stop" : "Start Tracking") {
                tracker.toggleRunning()
            }
            .buttonStyle(MintButtonStyle(prominent: !tracker.isRunning))
            .frame(maxWidth: .infinity)
        }
        .padding(12)
        .background(Theme.surface, in: .rect(cornerRadius: 12))
        .overlay(RoundedRectangle(cornerRadius: 12).strokeBorder(Theme.stroke))
        .accessibilityElement(children: .contain)
        .accessibilityLabel("Tracking status")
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

/// Shared page scaffold: title, subtitle and scrollable content.
struct PageScaffold<Content: View>: View {
    let title: String
    let subtitle: String
    @ViewBuilder let content: Content

    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 18) {
                VStack(alignment: .leading, spacing: 4) {
                    Text(title)
                        .font(.system(size: 26, weight: .bold))
                        .foregroundStyle(Theme.textPrimary)
                    Text(subtitle)
                        .font(.callout)
                        .foregroundStyle(Theme.textSecondary)
                }
                .padding(.top, 8)
                content
            }
            .padding(24)
            .frame(maxWidth: 980, alignment: .leading)
        }
        .scrollContentBackground(.hidden)
        .background(Theme.background)
    }
}
