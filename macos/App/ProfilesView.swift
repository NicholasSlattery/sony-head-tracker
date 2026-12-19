import SwiftUI

/// Named Racing, Flight and Studio profiles (Q19, Q20). Switching shows what
/// will change before it happens; axes stay with the headset.
struct ProfilesView: View {
    @Bindable var tracker: TrackerModel
    @State private var pendingSwitch: TrackingProfile?
    @State private var renaming: TrackingProfile?
    @State private var newName = ""

    var body: some View {
        PageScaffold(title: "Profiles",
                     subtitle: "Tune smoothing and outputs per activity. Axis mapping is shared by every profile.") {
            LazyVGrid(columns: [GridItem(.adaptive(minimum: 260), spacing: 16)], spacing: 16) {
                ForEach(tracker.profiles) { profile in
                    profileCard(profile)
                }
            }

            smoothingCard
        }
        .confirmationDialog(
            "Switch to \(pendingSwitch?.name ?? "")?",
            isPresented: Binding(get: { pendingSwitch != nil }, set: { if !$0 { pendingSwitch = nil } }),
            presenting: pendingSwitch
        ) { profile in
            Button("Switch") { tracker.activateProfile(profile.id) }
            Button("Cancel", role: .cancel) {}
        } message: { profile in
            let changes = tracker.activeProfile.map { profile.changes(from: $0) } ?? []
            Text(changes.isEmpty ? "No settings change." : changes.joined(separator: "\n"))
        }
        .alert("Rename profile", isPresented: Binding(get: { renaming != nil }, set: { if !$0 { renaming = nil } })) {
            TextField("Name", text: $newName)
            Button("Rename") {
                if let renaming { tracker.renameProfile(renaming.id, to: newName) }
            }
            Button("Cancel", role: .cancel) {}
        }
    }

    private func profileCard(_ profile: TrackingProfile) -> some View {
        let active = profile.id == tracker.activeProfileID
        return VStack(alignment: .leading, spacing: 10) {
            HStack {
                Image(systemName: icon(for: profile.name))
                    .foregroundStyle(Theme.mint)
                    .accessibilityHidden(true)
                Text(profile.name)
                    .font(.headline)
                    .foregroundStyle(Theme.textPrimary)
                Spacer()
                if active {
                    StatusPill(text: "Active", systemImage: "checkmark", tint: Theme.mint)
                }
            }
            VStack(alignment: .leading, spacing: 3) {
                Text("Smoothing \(profile.smoothing.formatted(.number.precision(.fractionLength(2))))")
                Text(outputsSummary(profile.outputs))
            }
            .font(.callout)
            .foregroundStyle(Theme.textSecondary)
            HStack {
                Button(active ? "Active" : "Use") { pendingSwitch = profile }
                    .buttonStyle(.mint)
                    .disabled(active)
                Menu {
                    Button("Duplicate") { tracker.duplicateProfile(profile.id) }
                    Button("Rename…") {
                        newName = profile.name
                        renaming = profile
                    }
                    Divider()
                    Button("Delete", role: .destructive) { tracker.deleteProfile(profile.id) }
                        .disabled(tracker.profiles.count <= 1)
                } label: {
                    Image(systemName: "ellipsis.circle")
                }
                .menuStyle(.button)
                .buttonStyle(.borderless)
                .menuIndicator(.hidden)
                .frame(width: 32)
                .accessibilityLabel("More actions for \(profile.name)")
            }
        }
        .card()
        .overlay(
            RoundedRectangle(cornerRadius: Theme.cornerRadius)
                .strokeBorder(active ? Theme.mint.opacity(0.6) : .clear, lineWidth: 1.5)
        )
    }

    private var smoothingCard: some View {
        VStack(alignment: .leading, spacing: 10) {
            SectionTitle(title: "Smoothing for \(tracker.activeProfile?.name ?? "this profile")",
                         systemImage: "dial.medium")
            Slider(value: $tracker.smoothing, in: 0.01...1.0) {
                Text("Smoothing")
            } minimumValueLabel: {
                Text("Smooth").font(.caption)
            } maximumValueLabel: {
                Text("Responsive").font(.caption)
            }
            .onChange(of: tracker.smoothing) { tracker.applyFilterSettings(save: true) }
            Text("\(tracker.smoothing.formatted(.number.precision(.fractionLength(2)))): lower values "
                 + "filter more and add lag; higher values follow your head more directly. "
                 + "If OpenTrack also filters, keep one of them light to avoid double smoothing.")
                .font(.caption)
                .foregroundStyle(Theme.textSecondary)
                .fixedSize(horizontal: false, vertical: true)
        }
        .card()
    }

    private func outputsSummary(_ outputs: OutputSettings) -> String {
        var parts: [String] = []
        if outputs.openTrack { parts.append("OpenTrack") }
        if outputs.json { parts.append("JSON") }
        if outputs.oscEnabled { parts.append("OSC :\(outputs.oscPort)") }
        return parts.isEmpty ? "No outputs" : parts.joined(separator: " · ")
    }

    private func icon(for name: String) -> String {
        switch name.lowercased() {
        case let value where value.contains("racing"): "car.fill"
        case let value where value.contains("flight"): "airplane"
        case let value where value.contains("studio"): "waveform"
        default: "person.crop.circle"
        }
    }
}
