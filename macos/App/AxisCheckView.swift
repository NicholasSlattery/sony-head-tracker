import SwiftUI

/// Guided axis check (Q03): turn, nod and tilt while the app records which
/// output axis moved. Mapping changes apply live as a preview and are saved
/// only when the user confirms.
struct AxisCheckView: View {
    @Bindable var tracker: TrackerModel
    @State private var results: [Move: MoveResult] = [:]
    @State private var activeMove: Move?
    @State private var progress = 0.0

    private var hasUnsavedPreview: Bool { tracker.hasUnsavedAxisChanges }

    enum Move: Int, CaseIterable, Identifiable {
        case turn, nod, tilt
        var id: Int { rawValue }
        var title: String {
            switch self {
            case .turn: "Turn"
            case .nod: "Nod"
            case .tilt: "Tilt"
            }
        }
        var instruction: String {
            switch self {
            case .turn: "Look left, then right, a few times."
            case .nod: "Look up, then down, a few times."
            case .tilt: "Tilt your ear toward each shoulder."
            }
        }
        var expectedAxis: Int { rawValue }   // 0 yaw, 1 pitch, 2 roll
    }

    struct MoveResult: Equatable {
        let ranges: [Double]   // yaw, pitch, roll peak-to-peak degrees

        var dominant: Int { ranges.indices.max { ranges[$0] < ranges[$1] } ?? 0 }
        var coupling: Double {
            let sorted = ranges.sorted(by: >)
            return sorted[0] > 0 ? sorted[1] / sorted[0] : 0
        }
        var tooSmall: Bool { (ranges.max() ?? 0) < 8 }
    }

    private static let axisNames = ["yaw", "pitch", "roll"]

    var body: some View {
        PageScaffold(title: "Axis Check",
                     subtitle: "Confirm each head movement drives exactly one axis. Takes under a minute.") {
            VStack(spacing: 10) {
                AngleBar(label: "Yaw", value: tracker.yaw, color: Theme.yaw, range: 90)
                AngleBar(label: "Pitch", value: tracker.pitch, color: Theme.pitch, range: 60)
                AngleBar(label: "Roll", value: tracker.roll, color: Theme.roll, range: 60)
            }
            .card(padding: 18)

            HStack(alignment: .top, spacing: 16) {
                ForEach(Move.allCases) { move in
                    moveCard(move)
                }
            }

            mappingCard
        }
        .onDisappear {
            if hasUnsavedPreview { tracker.revertAxisPreview() }
        }
    }

    private func moveCard(_ move: Move) -> some View {
        VStack(alignment: .leading, spacing: 10) {
            HStack {
                Text(move.title)
                    .font(.headline)
                    .foregroundStyle(Theme.textPrimary)
                Spacer()
                if let result = results[move] {
                    verdictPill(move, result)
                }
            }
            Text(move.instruction)
                .font(.callout)
                .foregroundStyle(Theme.textSecondary)
                .fixedSize(horizontal: false, vertical: true)
            if activeMove == move {
                ProgressView(value: progress)
                    .tint(Theme.mint)
            } else if let result = results[move] {
                Text(summary(move, result))
                    .font(.caption)
                    .foregroundStyle(Theme.textSecondary)
                    .fixedSize(horizontal: false, vertical: true)
            }
            Button(results[move] == nil ? "Start" : "Retry", systemImage: "record.circle") {
                Task { await record(move) }
            }
            .buttonStyle(.mintSecondary)
            .disabled(activeMove != nil || !tracker.hasReceivedSample)
        }
        .card()
        .frame(maxWidth: .infinity)
    }

    private func verdictPill(_ move: Move, _ result: MoveResult) -> some View {
        if result.tooSmall {
            return StatusPill(text: "Too small", systemImage: "questionmark", tint: Theme.warning)
        }
        if result.dominant != move.expectedAxis {
            return StatusPill(text: "Wrong axis", systemImage: "xmark", tint: Theme.danger)
        }
        if result.coupling > 0.4 {
            return StatusPill(text: "Coupled", systemImage: "exclamationmark.triangle", tint: Theme.warning)
        }
        return StatusPill(text: "Good", systemImage: "checkmark", tint: Theme.mint)
    }

    private func summary(_ move: Move, _ result: MoveResult) -> String {
        let parts = result.ranges.enumerated().map { index, range in
            "\(Self.axisNames[index]) \(range.formatted(.number.precision(.fractionLength(0))))°"
        }
        var text = parts.joined(separator: " · ")
        if result.tooSmall {
            text += ". Move further and retry."
        } else if result.dominant != move.expectedAxis {
            text += ". This move drove \(Self.axisNames[result.dominant]); try another axis order below."
        } else if result.coupling > 0.4 {
            text += ". Another axis moved \(Int(result.coupling * 100))% as much; check the axis order."
        }
        return text
    }

    private func record(_ move: Move) async {
        guard tracker.hasReceivedSample else { return }
        activeMove = move
        progress = 0
        var minimum = [Double](repeating: .infinity, count: 3)
        var maximum = [Double](repeating: -.infinity, count: 3)
        let steps = 80
        for step in 0..<steps {
            let pose = [tracker.yaw, tracker.pitch, tracker.roll]
            for index in 0..<3 {
                minimum[index] = min(minimum[index], pose[index])
                maximum[index] = max(maximum[index], pose[index])
            }
            progress = Double(step + 1) / Double(steps)
            try? await Task.sleep(for: .milliseconds(50))
        }
        results[move] = MoveResult(ranges: (0..<3).map { max(0, maximum[$0] - minimum[$0]) })
        activeMove = nil
    }

    private var mappingCard: some View {
        VStack(alignment: .leading, spacing: 12) {
            SectionTitle(title: "Axis mapping", systemImage: "arrow.triangle.swap")
            Text("Changes preview immediately. Save keeps them; Revert restores the saved mapping. "
                 + "If a direction is reversed, flip the matching invert switch and watch the bars above.")
                .font(.callout)
                .foregroundStyle(Theme.textSecondary)
                .fixedSize(horizontal: false, vertical: true)
            HStack(spacing: 16) {
                Picker("Axis order", selection: $tracker.axisOrder) {
                    ForEach(["XYZ", "XZY", "YXZ", "YZX", "ZXY", "ZYX"], id: \.self) { Text($0) }
                }
                .frame(width: 200)
                Toggle("Invert X", isOn: $tracker.invertX)
                Toggle("Invert Y", isOn: $tracker.invertY)
                Toggle("Invert Z", isOn: $tracker.invertZ)
            }
            .toggleStyle(.switch)
            .onChange(of: tracker.axisOrder) { preview() }
            .onChange(of: tracker.invertX) { preview() }
            .onChange(of: tracker.invertY) { preview() }
            .onChange(of: tracker.invertZ) { preview() }
            HStack {
                Button("Save Mapping", systemImage: "checkmark") {
                    tracker.applyFilterSettings(save: true)
                    results = [:]
                }
                .buttonStyle(.mint)
                .disabled(!hasUnsavedPreview)
                Button("Revert", systemImage: "arrow.uturn.backward") {
                    tracker.revertAxisPreview()
                }
                .buttonStyle(.mintSecondary)
                .disabled(!hasUnsavedPreview)
                if hasUnsavedPreview {
                    StatusPill(text: "Previewing unsaved mapping", systemImage: "eye", tint: Theme.warning)
                }
            }
        }
        .card()
    }

    private func preview() {
        tracker.applyFilterSettings(save: false)
        if hasUnsavedPreview { results = [:] }
    }
}
