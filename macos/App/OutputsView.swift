import SwiftUI

/// Output configuration (Q08, Q26, Q27 and OSC). Every change is validated for
/// port collisions before it reaches the engine.
struct OutputsView: View {
    let tracker: TrackerModel
    @State private var basePortText = ""
    @State private var oscPortText = ""

    var body: some View {
        PageScaffold(title: "Outputs",
                     subtitle: "Choose where poses go. Every output stays on this Mac (127.0.0.1).") {
            if let error = tracker.outputError {
                Label(error, systemImage: "exclamationmark.triangle.fill")
                    .foregroundStyle(Theme.danger)
                    .card()
            }

            VStack(alignment: .leading, spacing: 14) {
                SectionTitle(title: "Ports", systemImage: "number")
                HStack(spacing: 12) {
                    Text("Base UDP port").foregroundStyle(Theme.textPrimary)
                    TextField("4242", text: $basePortText)
                        .textFieldStyle(.roundedBorder)
                        .frame(width: 90)
                        .onSubmit(applyBasePort)
                    Button("Apply", action: applyBasePort)
                        .buttonStyle(.mintSecondary)
                    Spacer()
                }
                Text("OpenTrack uses the base port and JSON uses base + 1 "
                     + "(\(tracker.udpPort) and \(Int(tracker.udpPort) + 1) now). "
                     + "Port changes apply the next time tracking starts.")
                    .font(.caption)
                    .foregroundStyle(Theme.textSecondary)
            }
            .card()

            VStack(alignment: .leading, spacing: 4) {
                SectionTitle(title: "Destinations", systemImage: "arrow.up.forward.app")
                    .padding(.bottom, 8)
                OutputToggleRow(
                    title: "OpenTrack",
                    detail: "Six doubles on 127.0.0.1:\(tracker.udpPort). Use OpenTrack's “UDP over network” input.",
                    isOn: tracker.outputs.openTrack
                ) { value in tracker.updateOutputs { $0.openTrack = value } }
                Divider().overlay(Theme.stroke)
                OutputToggleRow(
                    title: "JSON telemetry",
                    detail: "Schema v2 datagrams on 127.0.0.1:\(Int(tracker.udpPort) + 1) for your own tools.",
                    isOn: tracker.outputs.json
                ) { value in tracker.updateOutputs { $0.json = value } }
                Divider().overlay(Theme.stroke)
                OutputToggleRow(
                    title: "OSC /ypr",
                    detail: "Three float32 degrees (yaw, pitch, roll) for spatial-audio receivers. Verify the address and port in your receiver.",
                    isOn: tracker.outputs.oscEnabled
                ) { value in tracker.updateOutputs { $0.oscEnabled = value } }
                if tracker.outputs.oscEnabled {
                    HStack(spacing: 12) {
                        Text("OSC port").foregroundStyle(Theme.textPrimary)
                        TextField("9000", text: $oscPortText)
                            .textFieldStyle(.roundedBorder)
                            .frame(width: 90)
                            .onSubmit(applyOscPort)
                        Button("Apply", action: applyOscPort)
                            .buttonStyle(.mintSecondary)
                    }
                    .padding(.leading, 4)
                    .padding(.top, 6)
                }
                if !tracker.outputs.anyEnabled {
                    Label("All outputs are off. The sensor still runs but nothing is sent.",
                          systemImage: "info.circle")
                        .font(.callout)
                        .foregroundStyle(Theme.warning)
                        .padding(.top, 8)
                }
            }
            .card()

            VStack(alignment: .leading, spacing: 10) {
                SectionTitle(title: "OpenTrack response", systemImage: "slider.horizontal.3")
                Text("Gain · \(tracker.outputs.gain ?? 1, specifier: "%.1f")×")
                Slider(value: Binding(get: { tracker.outputs.gain ?? 1 },
                    set: { v in tracker.updateOutputs { $0.gain = v } }), in: 0.1...5, step: 0.1)
                Text("Dead zone · \(tracker.outputs.deadZone ?? 0, specifier: "%.1f")°")
                Slider(value: Binding(get: { tracker.outputs.deadZone ?? 0 },
                    set: { v in tracker.updateOutputs { $0.deadZone = v } }), in: 0...20, step: 0.5)
                Button("Restore one-to-one") { tracker.updateOutputs { $0.gain = 1; $0.deadZone = 0 } }
            }.card()

            OpenTrackGuide(tracker: tracker)

            Text("Output settings belong to the active profile (\(tracker.activeProfile?.name ?? "Default")).")
                .font(.caption)
                .foregroundStyle(Theme.textSecondary)
        }
        .onAppear(perform: syncFields)
        .onChange(of: tracker.udpPort) { syncFields() }
        .onChange(of: tracker.outputs) { syncFields() }
    }

    private func syncFields() {
        basePortText = String(tracker.udpPort)
        oscPortText = String(tracker.outputs.oscPort)
    }

    private func applyBasePort() {
        guard let port = UInt16(basePortText.trimmingCharacters(in: .whitespaces)) else {
            basePortText = String(tracker.udpPort)
            return
        }
        tracker.updateBasePort(port)
        syncFields()
    }

    private func applyOscPort() {
        guard let port = UInt16(oscPortText.trimmingCharacters(in: .whitespaces)) else {
            oscPortText = String(tracker.outputs.oscPort)
            return
        }
        tracker.updateOutputs { $0.oscPort = port }
        syncFields()
    }
}

private struct OutputToggleRow: View {
    let title: String
    let detail: String
    let isOn: Bool
    let set: (Bool) -> Void

    var body: some View {
        Toggle(isOn: Binding(get: { isOn }, set: set)) {
            VStack(alignment: .leading, spacing: 2) {
                Text(title).foregroundStyle(Theme.textPrimary)
                Text(detail)
                    .font(.caption)
                    .foregroundStyle(Theme.textSecondary)
                    .fixedSize(horizontal: false, vertical: true)
            }
        }
        .toggleStyle(.switch)
        .padding(.vertical, 6)
    }
}

/// Checks OpenTrack's input before a game is involved (Q08).
private struct OpenTrackGuide: View {
    let tracker: TrackerModel

    var body: some View {
        VStack(alignment: .leading, spacing: 10) {
            SectionTitle(title: "Check OpenTrack without a game", systemImage: "checkmark.seal")
            step(1, "In OpenTrack, set Input to “UDP over network” and its port to \(tracker.udpPort).")
            step(2, "Leave Output on anything for now and press Start in OpenTrack.")
            step(3, "Turn your head. OpenTrack's preview should follow. Only then choose a game output.")
            step(4, "Disable recentering or filtering in one of the two apps so they don't fight.")
            HStack {
                Button("Bundled OpenTrack profile", systemImage: "doc") {
                    SystemLinks.open(SystemLinks.openTrackProfile)
                }
                .buttonStyle(.mintSecondary)
                Spacer()
                Text("\(tracker.packetsSent) samples sent")
                    .font(.caption.monospacedDigit())
                    .foregroundStyle(Theme.textSecondary)
            }
            Text("A rising count means datagrams left this Mac. It cannot prove that a receiver got them.")
                .font(.caption)
                .foregroundStyle(Theme.textSecondary)
        }
        .card()
    }

    private func step(_ number: Int, _ text: String) -> some View {
        HStack(alignment: .top, spacing: 10) {
            Text("\(number)")
                .font(.caption.weight(.bold))
                .frame(width: 20, height: 20)
                .background(Theme.mintDim, in: .circle)
                .foregroundStyle(Theme.mint)
            Text(text)
                .font(.callout)
                .foregroundStyle(Theme.textPrimary)
                .fixedSize(horizontal: false, vertical: true)
        }
    }
}
