import SwiftUI

/// Timed stillness test (Q09). Interrupted intervals are discarded and
/// inconclusive results explain why, so a jump is never reported as drift.
struct DriftView: View {
    let tracker: TrackerModel
    @State private var duration: TimeInterval = 60

    var body: some View {
        PageScaffold(title: "Drift",
                     subtitle: "Measure whether your center wanders while you hold still.") {
            VStack(alignment: .leading, spacing: 14) {
                SectionTitle(title: "Stillness test", systemImage: "scope")
                Text("Recenter, then rest your head against something steady and press Start. "
                     + "Packet gaps over a second, a headset reference reset, a recenter or a "
                     + "disconnect discard the interval. Smoothing stays on; this measures the "
                     + "output a game actually receives.")
                    .font(.callout)
                    .foregroundStyle(Theme.textSecondary)
                    .fixedSize(horizontal: false, vertical: true)
                Text("For a drift correction reading, lay the headset flat on a still surface, "
                     + "let it stream for at least \(Int(DriftAnalyzer.warmUpSeconds / 60)) minutes first, "
                     + "and prefer the 1 or 10 minute test. Early readings often include a one-off settling jump.")
                    .font(.callout)
                    .foregroundStyle(Theme.textSecondary)
                    .fixedSize(horizontal: false, vertical: true)
                if let started = tracker.streamStartedAt, tracker.isRunning, !tracker.driftRunning {
                    TimelineView(.periodic(from: .now, by: 1)) { context in
                        let elapsed = context.date.timeIntervalSince(started)
                        if elapsed < DriftAnalyzer.warmUpSeconds {
                            Label("Warming up: \(Int(DriftAnalyzer.warmUpSeconds - elapsed)) s until a reading can suggest a correction.",
                                  systemImage: "hourglass")
                                .font(.callout)
                                .foregroundStyle(Theme.warning)
                        }
                    }
                }
                HStack(spacing: 12) {
                    Picker("Duration", selection: $duration) {
                        Text("10 seconds (quick check)").tag(10.0)
                        Text("30 seconds").tag(30.0)
                        Text("1 minute").tag(60.0)
                        Text("2 minutes").tag(120.0)
                        Text("5 minutes").tag(300.0)
                        Text("10 minutes").tag(600.0)
                    }
                    .frame(width: 220)
                    .disabled(tracker.driftRunning)
                    if tracker.driftRunning {
                        Button("Cancel", systemImage: "xmark") { tracker.cancelDriftTest() }
                            .buttonStyle(.mintSecondary)
                    } else {
                        Button("Recenter", systemImage: "scope") { tracker.recenter() }
                            .buttonStyle(.mintSecondary)
                            .disabled(!tracker.isRunning)
                        Button("Start", systemImage: "play.fill") { tracker.startDriftTest(duration: duration) }
                            .buttonStyle(.mint)
                            .disabled(!tracker.hasReceivedSample || !tracker.isRunning)
                    }
                }
                if tracker.driftRunning {
                    VStack(alignment: .leading, spacing: 6) {
                        ProgressView(value: tracker.driftProgress)
                            .tint(Theme.mint)
                        Text("Hold still… \(Int((1 - tracker.driftProgress) * tracker.driftDuration)) s remaining")
                            .font(.caption.monospacedDigit())
                            .foregroundStyle(Theme.textSecondary)
                    }
                    .accessibilityElement(children: .combine)
                } else if !tracker.hasReceivedSample {
                    Label("Start tracking and wait for the first sample.", systemImage: "info.circle")
                        .font(.callout)
                        .foregroundStyle(Theme.textSecondary)
                }
            }
            .card(padding: 18)

            if tracker.driftResults.isEmpty {
                Text("No results yet this session.")
                    .foregroundStyle(Theme.textSecondary)
            } else {
                ForEach(tracker.driftResults) { result in
                    DriftResultCard(result: result, tracker: tracker)
                }
            }

            YawDriftCorrectionCard(tracker: tracker)
        }
    }
}

private struct DriftResultCard: View {
    let result: DriftAnalyzer.Result
    let tracker: TrackerModel

    var body: some View {
        VStack(alignment: .leading, spacing: 12) {
            HStack {
                Text(result.finishedAt, format: .dateTime.hour().minute().second())
                    .font(.headline)
                    .foregroundStyle(Theme.textPrimary)
                Text("· \(Int(result.duration)) s · \(result.sampleCount) samples · \(result.gapCount) gaps")
                    .font(.callout)
                    .foregroundStyle(Theme.textSecondary)
                Spacer()
                outcomePill
            }
            if case let .inconclusive(reason) = result.outcome {
                Text(reason).font(.callout).foregroundStyle(Theme.warning)
            } else if case let .interrupted(reason) = result.outcome {
                Text("Discarded: \(reason)").font(.callout).foregroundStyle(Theme.danger)
            }
            if !isInterrupted {
                HStack(spacing: 12) {
                    axis("Yaw", result.yaw, Theme.yaw)
                    axis("Pitch", result.pitch, Theme.pitch)
                    axis("Roll", result.roll, Theme.roll)
                }
                suggestionView
            }
        }
        .card()
    }

    @ViewBuilder private var suggestionView: some View {
        let suggestion = DriftAnalyzer.yawSuggestion(for: result)
        VStack(alignment: .leading, spacing: 6) {
            Text(suggestion.summary)
                .font(.callout)
                .foregroundStyle(suggestion.observed == nil ? Theme.textSecondary : Theme.textPrimary)
                .fixedSize(horizontal: false, vertical: true)
            ForEach(suggestion.caveats, id: \.self) { caveat in
                Label(caveat, systemImage: "exclamationmark.triangle")
                    .font(.caption)
                    .foregroundStyle(Theme.warning)
            }
            if let observed = suggestion.observed {
                Button("Load into correction", systemImage: "arrow.down.to.line") {
                    tracker.stageYawDrift(observed: observed)
                }
                .buttonStyle(.mintSecondary)
                .help("Copies the reading below. Nothing changes until you press Apply.")
            }
        }
    }

    private var isInterrupted: Bool {
        if case .interrupted = result.outcome { return true }
        return false
    }

    private var outcomePill: some View {
        switch result.outcome {
        case .measured:
            let worst = max(abs(result.yaw.degreesPerMinute), abs(result.pitch.degreesPerMinute),
                            abs(result.roll.degreesPerMinute))
            return worst < 0.5
                ? StatusPill(text: "Stable", systemImage: "checkmark", tint: Theme.mint)
                : StatusPill(text: "Drifting", systemImage: "arrow.up.right", tint: Theme.warning)
        case .inconclusive:
            return StatusPill(text: "Inconclusive", systemImage: "questionmark", tint: Theme.warning)
        case .interrupted:
            return StatusPill(text: "Interrupted", systemImage: "xmark", tint: Theme.danger)
        }
    }

    private func axis(_ name: String, _ value: DriftAnalyzer.AxisResult, _ color: Color) -> some View {
        VStack(alignment: .leading, spacing: 4) {
            Text(name).font(.caption).foregroundStyle(Theme.textSecondary)
            Text("\(value.degreesPerMinute >= 0 ? "+" : "−")\(abs(value.degreesPerMinute).formatted(.number.precision(.fractionLength(2))))°/min")
                .font(.system(.title3, design: .rounded, weight: .semibold).monospacedDigit())
                .foregroundStyle(color)
            Text("max \(value.maxExcursion.formatted(.number.precision(.fractionLength(1))))° from start")
                .font(.caption)
                .foregroundStyle(Theme.textSecondary)
        }
        .frame(maxWidth: .infinity, alignment: .leading)
        .padding(12)
        .background(Theme.surfaceRaised, in: .rect(cornerRadius: 10))
        .accessibilityElement(children: .combine)
    }
}

/// Optional manual yaw-drift correction. Never applied automatically: a reading
/// is only staged, and the user picks a strength and presses Apply.
private struct YawDriftCorrectionCard: View {
    let tracker: TrackerModel
    @State private var applyFailed = false

    var body: some View {
        VStack(alignment: .leading, spacing: 12) {
            SectionTitle(title: "Yaw drift correction (optional)", systemImage: "arrow.triangle.2.circlepath")
            Text("Subtracts a steady yaw creep at a fixed rate. It cannot fix a one-off jump, drift that "
                 + "changes with temperature or wear, or pitch and roll. Over-correcting adds drift in the "
                 + "other direction, so start below 100% and re-test. Recenter after applying.")
                .font(.callout)
                .foregroundStyle(Theme.textSecondary)
                .fixedSize(horizontal: false, vertical: true)

            HStack {
                Text("Active now:").foregroundStyle(Theme.textSecondary)
                Text(tracker.yawDriftApplied == 0 ? "Off" : "subtracting \(DriftAnalyzer.signed(tracker.yawDriftApplied)) °/min")
                    .font(.body.monospacedDigit().weight(.semibold))
                    .foregroundStyle(tracker.yawDriftApplied == 0 ? Theme.textSecondary : Theme.mint)
            }

            VStack(alignment: .leading, spacing: 4) {
                Text("Observed drift: \(describe(tracker.yawDriftObserved))")
                    .font(.callout.monospacedDigit())
                Slider(value: Binding(get: { tracker.yawDriftObserved },
                                      set: { tracker.stageYawDrift(observed: ($0 * 100).rounded() / 100) }),
                       in: -DriftAnalyzer.maxCorrection...DriftAnalyzer.maxCorrection) {
                    Text("Observed drift")
                } minimumValueLabel: { Text("−5") } maximumValueLabel: { Text("+5") }
                    .frame(maxWidth: 420)
            }
            VStack(alignment: .leading, spacing: 4) {
                Text("Strength: \(Int((tracker.yawDriftStrength * 100).rounded()))%")
                    .font(.callout.monospacedDigit())
                Slider(value: Binding(get: { tracker.yawDriftStrength },
                                      set: { tracker.stageYawDrift(strength: ($0 * 20).rounded() / 20) }),
                       in: 0...1) {
                    Text("Strength")
                } minimumValueLabel: { Text("0%") } maximumValueLabel: { Text("100%") }
                    .frame(maxWidth: 420)
            }
            let pending = tracker.yawDriftObserved * tracker.yawDriftStrength
            Text("Apply would subtract \(DriftAnalyzer.signed(pending)) °/min of yaw.")
                .font(.caption.monospacedDigit())
                .foregroundStyle(Theme.textSecondary)
            HStack(spacing: 12) {
                Button("Apply", systemImage: "checkmark") {
                    applyFailed = !tracker.applyYawDrift()
                }
                .buttonStyle(.mint)
                .disabled(abs(pending - tracker.yawDriftApplied) < 0.005)
                Button("Reset to zero", systemImage: "arrow.uturn.backward") {
                    tracker.resetYawDrift()
                    applyFailed = false
                }
                .buttonStyle(.mintSecondary)
                .disabled(tracker.yawDriftApplied == 0 && tracker.yawDriftObserved == 0)
            }
            if applyFailed {
                Text("The engine refused the value; nothing changed.")
                    .font(.callout)
                    .foregroundStyle(Theme.danger)
            }
            Text("Saved on this Mac for every profile. The command line takes the same figure with "
                 + "--yaw-drift (−5 to 5 °/min).")
                .font(.caption)
                .foregroundStyle(Theme.textSecondary)
        }
        .card(padding: 18)
    }

    private func describe(_ rate: Double) -> String {
        if abs(rate) < 0.005 { return "0.00 °/min (none)" }
        let direction = rate > 0 ? "creeps toward +yaw" : "creeps toward −yaw"
        return "\(DriftAnalyzer.signed(rate)) °/min · yaw \(direction)"
    }
}
