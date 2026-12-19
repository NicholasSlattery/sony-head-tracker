import SwiftUI

/// Compact summary of where poses are going, shown on the dashboard.
struct OutputStatusView: View {
    let tracker: TrackerModel

    var body: some View {
        VStack(alignment: .leading, spacing: 10) {
            SectionTitle(title: "Outputs", systemImage: "point.3.connected.trianglepath.dotted")
            OutputRow(name: "OpenTrack", detail: "127.0.0.1:\(tracker.udpPort)",
                      enabled: tracker.outputs.openTrack, paused: tracker.isPaused)
            OutputRow(name: "JSON", detail: "127.0.0.1:\(Int(tracker.udpPort) + 1)",
                      enabled: tracker.outputs.json, paused: tracker.isPaused)
            OutputRow(name: "OSC /ypr", detail: "127.0.0.1:\(tracker.outputs.oscPort)",
                      enabled: tracker.outputs.oscEnabled, paused: tracker.isPaused)
            Divider().overlay(Theme.stroke)
            LabeledContent("Samples sent") {
                Text(tracker.packetsSent, format: .number)
                    .monospacedDigit()
            }
            .foregroundStyle(Theme.textSecondary)
        }
        .card()
    }
}

private struct OutputRow: View {
    let name: String
    let detail: String
    let enabled: Bool
    let paused: Bool

    var body: some View {
        HStack {
            Image(systemName: enabled ? (paused ? "pause.circle.fill" : "checkmark.circle.fill") : "circle.slash")
                .foregroundStyle(enabled ? (paused ? Theme.warning : Theme.mint) : Theme.textSecondary)
                .accessibilityHidden(true)
            Text(name)
                .foregroundStyle(Theme.textPrimary)
            Spacer()
            Text(enabled ? detail : "Off")
                .font(.callout.monospacedDigit())
                .foregroundStyle(Theme.textSecondary)
        }
        .accessibilityElement(children: .combine)
        .accessibilityValue(enabled ? (paused ? "paused" : "on") : "off")
    }
}
