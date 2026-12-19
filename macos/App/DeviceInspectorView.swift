import AppKit
import SwiftUI

/// Sensor details and the redacted diagnostics report (Q10). Nothing is ever
/// posted automatically; the user previews, copies and files it themselves.
struct DeviceInspectorView: View {
    let tracker: TrackerModel
    @State private var copied = false

    var body: some View {
        PageScaffold(title: "Diagnostics",
                     subtitle: "Everything needed for a useful report, with personal identifiers removed.") {
            HStack(alignment: .top, spacing: 16) {
                VStack(alignment: .leading, spacing: 10) {
                    SectionTitle(title: "Sensor", systemImage: "sensor")
                    detail("HID usage", "0x0020:0x00E1")
                    detail("Descriptor marker", "#AndroidHeadTracker#")
                    detail("Gyroscope", tracker.gyroscope == nil ? "Not reported" : "Reported")
                    detail("Accelerometer", tracker.accelerometer == nil ? "Not reported" : "Reported")
                    detail("Packet rate", "\(tracker.packetsPerSecond.formatted(.number.precision(.fractionLength(1)))) pps")
                }
                .card()
                VStack(alignment: .leading, spacing: 10) {
                    SectionTitle(title: "Report a result", systemImage: "square.and.pencil")
                    Text("Copy the diagnostics below, then open the compatibility form and add your "
                         + "headset model, firmware, audio state and the steps you tried.")
                        .font(.callout)
                        .foregroundStyle(Theme.textSecondary)
                        .fixedSize(horizontal: false, vertical: true)
                    HStack {
                        Button(copied ? "Copied" : "Copy Diagnostics",
                               systemImage: copied ? "checkmark" : "doc.on.doc") {
                            tracker.copyDiagnostics()
                            copied = true
                            Task {
                                try? await Task.sleep(for: .seconds(2))
                                copied = false
                            }
                        }
                        .buttonStyle(.mint)
                        Button("Open Form", systemImage: "arrow.up.right.square") {
                            SystemLinks.open(SystemLinks.compatibilityReport)
                        }
                        .buttonStyle(.mintSecondary)
                    }
                }
                .card()
            }

            VStack(alignment: .leading, spacing: 8) {
                HStack {
                    SectionTitle(title: "Shareable diagnostics", systemImage: "doc.text.magnifyingglass")
                    Spacer()
                    Button("Refresh", systemImage: "arrow.clockwise") { tracker.refreshDiagnostics(force: true) }
                        .buttonStyle(.mintSecondary)
                }
                ScrollView {
                    Text(tracker.diagnosticsText)
                        .font(.caption.monospaced())
                        .foregroundStyle(Theme.textPrimary)
                        .textSelection(.enabled)
                        .frame(maxWidth: .infinity, alignment: .leading)
                        .padding(12)
                }
                .frame(minHeight: 220, maxHeight: 360)
                .background(Theme.background.opacity(0.7), in: .rect(cornerRadius: 10))
            }
            .card()
        }
    }

    private func detail(_ label: String, _ value: String) -> some View {
        HStack {
            Text(label).foregroundStyle(Theme.textSecondary)
            Spacer()
            Text(value).foregroundStyle(Theme.textPrimary).monospacedDigit()
        }
        .font(.callout)
        .accessibilityElement(children: .combine)
    }
}
