import AppKit
import SwiftUI

/// Native headphone controls backed by the `sony-headphones --json` helper.
/// Nothing launches or writes until the user presses a button.
struct HeadphonesView: View {
    let headphones: HeadphonesModel

    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 16) {
                header
                switch headphones.phase {
                case .unavailable:
                    HeadphonesUnavailableCard(headphones: headphones)
                case .idle, .launching:
                    startCard
                case .choosing, .connecting:
                    DevicePickerCard(headphones: headphones)
                case .failed(let reason):
                    failedCard(reason)
                case .connected:
                    HeadphonesControls(headphones: headphones)
                }
                if let diagnostics = headphones.lastDiagnostics {
                    DiagnosticsReviewCard(text: diagnostics) { headphones.clearDiagnostics() }
                }
            }
            .padding(24)
            .frame(maxWidth: 760, alignment: .leading)
        }
    }

    private var header: some View {
        HStack(alignment: .firstTextBaseline) {
            VStack(alignment: .leading, spacing: 4) {
                Text("Headphones")
                    .font(.system(.largeTitle, weight: .semibold))
                    .foregroundStyle(Theme.textPrimary)
                Text(headphones.status?.summary ?? "Noise control, equalizer and connection settings")
                    .font(.callout)
                    .foregroundStyle(Theme.textSecondary)
            }
            Spacer()
            if headphones.isBusy {
                ProgressView().controlSize(.small)
            }
            if headphones.isConnected {
                StatusPill(text: "Connected", systemImage: "checkmark.circle.fill", tint: Theme.mint)
            }
        }
    }

    private var startCard: some View {
        VStack(alignment: .leading, spacing: 12) {
            SectionTitle(title: "Connect", systemImage: "headphones")
            Text("Lists paired Sony headphones using the local companion helper. "
                 + "Nothing connects or changes until you choose.")
                .font(.callout)
                .foregroundStyle(Theme.textSecondary)
            Button(headphones.phase == .launching ? "Starting…" : "Find Headphones",
                   systemImage: "magnifyingglass") {
                Task { await headphones.launch() }
            }
            .buttonStyle(.mint)
            .disabled(headphones.isBusy)
        }
        .card()
    }

    private func failedCard(_ reason: String) -> some View {
        VStack(alignment: .leading, spacing: 12) {
            SectionTitle(title: "Disconnected", systemImage: "exclamationmark.triangle")
            Text(reason)
                .font(.callout)
                .foregroundStyle(Theme.warning)
                .textSelection(.enabled)
            Button("Try Again", systemImage: "arrow.clockwise") {
                Task { await headphones.refreshDevices() }
            }
            .buttonStyle(.mint)
            .disabled(headphones.isBusy)
        }
        .card()
    }
}

// MARK: - Unavailable

private struct HeadphonesUnavailableCard: View {
    let headphones: HeadphonesModel

    var body: some View {
        VStack(alignment: .leading, spacing: 12) {
            SectionTitle(title: "Companion helper not installed", systemImage: "shippingbox")
            Text("Headphone controls need the signed `sony-headphones` helper. "
                 + "Release builds include it inside the app. For development, build it from the repository root:")
                .font(.callout)
                .foregroundStyle(Theme.textSecondary)
            Text("cmake -S . -B build/macos -DCMAKE_BUILD_TYPE=Release\ncmake --build build/macos --target sony-headphones")
                .font(.system(.callout, design: .monospaced))
                .foregroundStyle(Theme.textPrimary)
                .textSelection(.enabled)
                .padding(10)
                .frame(maxWidth: .infinity, alignment: .leading)
                .background(Theme.surfaceRaised, in: .rect(cornerRadius: 8))
            Text("Searched:")
                .font(.caption.weight(.semibold))
                .foregroundStyle(Theme.textSecondary)
            ForEach(headphones.searchLocations, id: \.self) { url in
                Text(url.path)
                    .font(.system(.caption, design: .monospaced))
                    .foregroundStyle(Theme.textSecondary)
                    .textSelection(.enabled)
                    .lineLimit(1)
                    .truncationMode(.middle)
            }
            HStack {
                Button("Check Again", systemImage: "arrow.clockwise") { headphones.rescanForHelper() }
                    .buttonStyle(.mintSecondary)
                if let message = headphones.message {
                    Text(message).font(.caption).foregroundStyle(Theme.textSecondary)
                }
            }
        }
        .card()
    }
}

// MARK: - Device picker

private struct DevicePickerCard: View {
    let headphones: HeadphonesModel

    var body: some View {
        VStack(alignment: .leading, spacing: 12) {
            HStack {
                SectionTitle(title: "Paired headphones", systemImage: "list.bullet")
                Spacer()
                Button("Refresh List", systemImage: "arrow.clockwise") {
                    Task { await headphones.refreshDevices() }
                }
                .buttonStyle(.mintSecondary)
                .disabled(headphones.isBusy)
            }
            if let message = headphones.message {
                Text(message)
                    .font(.callout)
                    .foregroundStyle(headphones.devices.isEmpty ? Theme.textSecondary : Theme.warning)
            }
            ForEach(Array(headphones.devices.enumerated()), id: \.offset) { index, name in
                HStack {
                    Image(systemName: "headphones").foregroundStyle(Theme.mint)
                    Text(name).foregroundStyle(Theme.textPrimary)
                    Spacer()
                    Button(headphones.phase == .connecting ? "Connecting…" : "Connect") {
                        Task { await headphones.connect(deviceAt: index) }
                    }
                    .buttonStyle(.mint)
                    .disabled(headphones.isBusy || headphones.phase == .connecting)
                }
                .padding(10)
                .background(Theme.surfaceRaised, in: .rect(cornerRadius: 10))
            }
            Button("Stop Helper") { Task { await headphones.disconnect() } }
                .buttonStyle(.link)
                .foregroundStyle(Theme.textSecondary)
        }
        .card()
    }
}

// MARK: - Connected controls

private struct HeadphonesControls: View {
    let headphones: HeadphonesModel

    @State private var ambientLevel: Double = 1
    @State private var eqDraft: [Double] = []
    @State private var bassDraft: Double = 0
    @State private var confirmEQ = false
    @State private var pendingMultipoint: Bool?

    private var status: HeadphonesStatus { headphones.status ?? HeadphonesStatus() }
    private var disabled: Bool { !headphones.canEdit }

    var body: some View {
        VStack(alignment: .leading, spacing: 16) {
            overview
            if status.noise != nil { noiseCard }
            if status.presets != nil || status.bands != nil { equalizerCard }
            if hasSoundToggles { soundCard }
            if hasConnectionControls { connectionCard }
            if status.vptOptions != nil || status.positionOptions != nil { legacyCard }
        }
        .onAppear(perform: syncDrafts)
        .onChange(of: headphones.status) { _, _ in syncDrafts() }
        .confirmationDialog("Apply equalizer changes?", isPresented: $confirmEQ) {
            Button("Apply") {
                Task {
                    await headphones.applyEqualizer(
                        bass: status.bass != nil ? Int(bassDraft.rounded()) : nil,
                        bands: eqDraft.map { Int($0.rounded()) })
                }
            }
            Button("Cancel", role: .cancel) { syncDrafts() }
        } message: {
            Text("The full equalizer curve will be written to the headphones. You can use Undo afterwards.")
        }
        .confirmationDialog(
            pendingMultipoint == true ? "Turn on multipoint?" : "Turn off multipoint?",
            isPresented: Binding(get: { pendingMultipoint != nil },
                                 set: { if !$0 { pendingMultipoint = nil } })
        ) {
            Button(pendingMultipoint == true ? "Turn On" : "Turn Off") {
                if let value = pendingMultipoint {
                    Task { await headphones.setMultipointConfirmed(value) }
                }
                pendingMultipoint = nil
            }
            Button("Cancel", role: .cancel) { pendingMultipoint = nil }
        } message: {
            Text("Changing multipoint may interrupt audio and briefly reconnect the headphones.")
        }
    }

    // Overview

    private var overview: some View {
        HStack(spacing: 16) {
            if let battery = status.batteryPercent {
                BatteryGauge(percent: battery)
            }
            VStack(alignment: .leading, spacing: 4) {
                Text(status.deviceName ?? "Headphones")
                    .font(.title3.weight(.semibold))
                    .foregroundStyle(Theme.textPrimary)
                if let firmware = status.firmware {
                    Text("Firmware \(firmware)").font(.caption).foregroundStyle(Theme.textSecondary)
                }
                if let message = headphones.message {
                    Text(message).font(.caption).foregroundStyle(Theme.textSecondary).lineLimit(2)
                }
            }
            Spacer()
            Menu {
                Button("Refresh Status") { Task { await headphones.refreshStatus() } }
                Button("Re-read Settings") { Task { await headphones.reReadSettings() } }
                Button("Re-read Sources") { Task { await headphones.reReadSources() } }
                Divider()
                Button("Diagnostics…") { Task { await headphones.fetchDiagnostics() } }
                Divider()
                Button("Disconnect") { Task { await headphones.disconnect() } }
            } label: {
                Label("Actions", systemImage: "ellipsis.circle")
            }
            .menuStyle(.button)
            .buttonStyle(.borderless)
            .fixedSize()
            .disabled(headphones.isBusy)
        }
        .card()
    }

    // Noise control

    private var noiseCard: some View {
        VStack(alignment: .leading, spacing: 12) {
            SectionTitle(title: "Noise control", systemImage: "waveform")
            HStack(spacing: 8) {
                noiseButton("Noise Cancelling", "nc", "ear.and.waveform") { await headphones.setNoiseCancelling() }
                noiseButton("Ambient", "ambient", "ear") {
                    await headphones.setAmbient(level: Int(ambientLevel), voice: status.voice ?? false)
                }
                noiseButton("Off", "off", "speaker.slash") { await headphones.setNoiseOff() }
            }
            if status.noise == "ambient", let maxLevel = status.ambientMax, maxLevel > 1 {
                HStack {
                    Text("Level").foregroundStyle(Theme.textSecondary)
                    Slider(value: $ambientLevel, in: 1...Double(maxLevel), step: 1) { editing in
                        if !editing {
                            Task {
                                await headphones.setAmbient(level: Int(ambientLevel), voice: status.voice ?? false)
                            }
                        }
                    }
                    Text("\(Int(ambientLevel))")
                        .monospacedDigit()
                        .foregroundStyle(Theme.textPrimary)
                        .frame(width: 28, alignment: .trailing)
                }
                .disabled(disabled)
                if let voice = status.voice {
                    Toggle("Focus on voice", isOn: Binding(
                        get: { voice },
                        set: { newValue in
                            Task { await headphones.setAmbient(level: Int(ambientLevel), voice: newValue) }
                        }))
                    .disabled(disabled)
                }
            }
        }
        .card()
    }

    private func noiseButton(_ title: String, _ value: String, _ symbol: String,
                             action: @escaping @MainActor () async -> Void) -> some View {
        let selected = status.noise == value
        return Button {
            guard !selected || value == "ambient" else { return }
            Task { await action() }
        } label: {
            Label(title, systemImage: symbol).frame(maxWidth: .infinity)
        }
        .buttonStyle(MintButtonStyle(prominent: selected))
        .disabled(disabled)
        .accessibilityAddTraits(selected ? .isSelected : [])
    }

    // Equalizer

    private var eqIsDirty: Bool {
        let current = (status.bands ?? []).map(Double.init)
        let bassChanged = status.bass.map { Double($0) != bassDraft } ?? false
        return current != eqDraft || bassChanged
    }

    private var equalizerCard: some View {
        VStack(alignment: .leading, spacing: 12) {
            HStack {
                SectionTitle(title: "Equalizer", systemImage: "slider.vertical.3")
                Spacer()
                if let presets = status.presets, !presets.isEmpty {
                    Picker("Preset", selection: Binding(
                        get: { status.preset ?? presets[0].id },
                        set: { id in Task { await headphones.selectPreset(id) } }
                    )) {
                        ForEach(presets) { Text($0.name).tag($0.id) }
                    }
                    .labelsHidden()
                    .fixedSize()
                    .disabled(disabled || eqIsDirty)
                }
            }
            if let bands = status.bands, !bands.isEmpty, eqDraft.count == bands.count {
                let lo = Double(status.min ?? -10)
                let hi = Double(status.max ?? 10)
                HStack(alignment: .bottom, spacing: 12) {
                    if status.bass != nil {
                        eqSlider(label: "Bass", value: $bassDraft, range: -10...10)
                        Divider().frame(height: 140).overlay(Theme.stroke)
                    }
                    ForEach(eqDraft.indices, id: \.self) { i in
                        eqSlider(label: frequencyLabel(i), value: $eqDraft[i], range: lo...hi)
                    }
                }
                .frame(maxWidth: .infinity)
                .disabled(disabled)
                HStack {
                    Button("Undo Last Change", systemImage: "arrow.uturn.backward") {
                        Task { await headphones.undo() }
                    }
                    .buttonStyle(.mintSecondary)
                    .disabled(disabled)
                    Spacer()
                    if eqIsDirty {
                        Button("Revert") { syncDrafts() }
                            .buttonStyle(.mintSecondary)
                    }
                    Button("Apply…") { confirmEQ = true }
                        .buttonStyle(.mint)
                        .disabled(disabled || !eqIsDirty)
                }
            }
        }
        .card()
    }

    private func eqSlider(label: String, value: Binding<Double>, range: ClosedRange<Double>) -> some View {
        VStack(spacing: 6) {
            Text("\(Int(value.wrappedValue.rounded()), format: .number.sign(strategy: .always(includingZero: false)))")
                .font(.caption.monospacedDigit())
                .foregroundStyle(Theme.textPrimary)
            Slider(value: value, in: range, step: 1)
                .rotationEffect(.degrees(-90))
                .frame(width: 120)
                .frame(width: 28, height: 120)
                .accessibilityLabel(label)
            Text(label)
                .font(.caption2)
                .foregroundStyle(Theme.textSecondary)
                .lineLimit(1)
        }
        .frame(minWidth: 36)
    }

    private func frequencyLabel(_ index: Int) -> String {
        guard let freqs = status.frequencies, freqs.indices.contains(index) else { return "\(index + 1)" }
        let hz = freqs[index]
        return hz >= 1000 ? "\(hz / 1000)\(hz % 1000 >= 100 ? ".\(hz % 1000 / 100)" : "")k" : "\(hz)"
    }

    // Sound and behaviour toggles

    private var hasSoundToggles: Bool {
        status.dsee != nil || status.speak != nil || status.adaptive != nil || status.powerOptions != nil
    }

    private var soundCard: some View {
        VStack(alignment: .leading, spacing: 10) {
            SectionTitle(title: "Sound and behaviour", systemImage: "music.note")
            if let dsee = status.dsee {
                toggle("DSEE upscaling", dsee) { await headphones.setDSEE($0) }
            }
            if let speak = status.speak {
                toggle("Speak-to-Chat", speak) { await headphones.setSpeakToChat($0) }
            }
            if let adaptive = status.adaptive {
                toggle("Adaptive sound control", adaptive) { await headphones.setAdaptive($0) }
            }
            if let options = status.powerOptions, !options.isEmpty {
                optionPicker("Auto power off", options, status.power ?? 0) { await headphones.setPower($0) }
            }
        }
        .card()
    }

    // Connection

    private var hasConnectionControls: Bool {
        status.multipoint != nil || status.pin != nil || !(status.sources ?? []).isEmpty
    }

    private var connectionCard: some View {
        VStack(alignment: .leading, spacing: 10) {
            SectionTitle(title: "Connection", systemImage: "antenna.radiowaves.left.and.right")
            if let multipoint = status.multipoint {
                Toggle("Multipoint", isOn: Binding(get: { multipoint },
                                                   set: { pendingMultipoint = $0 }))
                    .disabled(disabled)
            }
            if let pin = status.pin {
                toggle("Pin playback source", pin) { await headphones.setPin($0) }
            }
            if let sources = status.sources, !sources.isEmpty {
                ForEach(Array(sources.enumerated()), id: \.offset) { index, source in
                    HStack(spacing: 10) {
                        Image(systemName: source.playing == true ? "play.circle.fill" : "iphone")
                            .foregroundStyle(source.playing == true ? Theme.mint : Theme.textSecondary)
                        VStack(alignment: .leading, spacing: 1) {
                            Text(source.name).foregroundStyle(Theme.textPrimary)
                            Text(sourceDetail(source)).font(.caption).foregroundStyle(Theme.textSecondary)
                        }
                        Spacer()
                        if status.canSwitch == true {
                            Button("Switch") { Task { await headphones.switchSource(index) } }
                                .buttonStyle(.mintSecondary)
                                .disabled(disabled || source.playing == true)
                            if status.pin != nil {
                                Button("Switch and Pin") { Task { await headphones.fixSource(index) } }
                                    .buttonStyle(.mintSecondary)
                                    .disabled(disabled)
                            }
                        }
                    }
                    .padding(8)
                    .background(Theme.surfaceRaised, in: .rect(cornerRadius: 8))
                }
            }
        }
        .card()
    }

    private func sourceDetail(_ source: HeadphonesStatus.Source) -> String {
        if source.playing == true { return "Playing" }
        if source.connected == false { return "Not connected" }
        return "Connected"
    }

    // Legacy effects

    private var legacyCard: some View {
        VStack(alignment: .leading, spacing: 10) {
            SectionTitle(title: "Legacy effects", systemImage: "dot.radiowaves.left.and.right")
            if let options = status.vptOptions, !options.isEmpty {
                optionPicker("Surround (VPT)", options, status.vpt ?? 0) { await headphones.setVPT($0) }
            }
            if let options = status.positionOptions, !options.isEmpty {
                optionPicker("Sound position", options, status.position ?? 0) { await headphones.setPosition($0) }
            }
        }
        .card()
    }

    // Shared builders

    private func toggle(_ title: String, _ value: Bool,
                        action: @escaping @MainActor (Bool) async -> Void) -> some View {
        Toggle(title, isOn: Binding(get: { value }, set: { newValue in Task { await action(newValue) } }))
            .disabled(disabled)
    }

    private func optionPicker(_ title: String, _ options: [String], _ selected: Int,
                              action: @escaping @MainActor (Int) async -> Void) -> some View {
        Picker(title, selection: Binding(get: { selected },
                                         set: { index in Task { await action(index) } })) {
            ForEach(options.indices, id: \.self) { Text(options[$0]).tag($0) }
        }
        .disabled(disabled)
    }

    private func syncDrafts() {
        eqDraft = (status.bands ?? []).map(Double.init)
        bassDraft = Double(status.bass ?? 0)
        if let ambient = status.ambient { ambientLevel = Double(Swift.max(1, ambient)) }
    }
}

// MARK: - Battery and diagnostics

struct BatteryGauge: View {
    let percent: Int

    var body: some View {
        Gauge(value: Double(percent), in: 0...100) {
            Image(systemName: "battery.100")
        } currentValueLabel: {
            Text("\(percent)%").font(.caption.monospacedDigit())
        }
        .gaugeStyle(.accessoryCircularCapacity)
        .tint(percent <= 20 ? Theme.danger : Theme.mint)
        .accessibilityLabel("Battery \(percent) percent")
    }
}

private struct DiagnosticsReviewCard: View {
    let text: String
    let dismiss: () -> Void

    var body: some View {
        VStack(alignment: .leading, spacing: 10) {
            SectionTitle(title: "Diagnostics (redacted)", systemImage: "stethoscope")
            Text("Review before sharing. Nothing is uploaded automatically.")
                .font(.caption)
                .foregroundStyle(Theme.textSecondary)
            ScrollView {
                Text(text)
                    .font(.system(.caption, design: .monospaced))
                    .foregroundStyle(Theme.textPrimary)
                    .textSelection(.enabled)
                    .frame(maxWidth: .infinity, alignment: .leading)
            }
            .frame(maxHeight: 200)
            .padding(8)
            .background(Theme.surfaceRaised, in: .rect(cornerRadius: 8))
            HStack {
                Button("Copy", systemImage: "doc.on.doc") {
                    NSPasteboard.general.clearContents()
                    NSPasteboard.general.setString(text, forType: .string)
                }
                .buttonStyle(.mint)
                Button("Close", action: dismiss).buttonStyle(.mintSecondary)
            }
        }
        .card()
    }
}

// MARK: - Menu bar summary

/// Compact battery summary and quick actions for the menu bar panel.
struct HeadphonesMenuSection: View {
    let headphones: HeadphonesModel
    let openControls: () -> Void

    var body: some View {
        if headphones.phase != .unavailable {
            VStack(alignment: .leading, spacing: 8) {
                HStack(spacing: 8) {
                    Image(systemName: "headphones")
                        .foregroundStyle(headphones.isConnected ? Theme.mint : Theme.textSecondary)
                        .accessibilityHidden(true)
                    Text(headphones.isConnected ? (headphones.status?.deviceName ?? "Headphones") : "Headphones")
                        .font(.subheadline.weight(.semibold))
                        .foregroundStyle(Theme.textPrimary)
                    Spacer()
                    if let battery = headphones.status?.batteryPercent, headphones.isConnected {
                        Label("\(battery)%", systemImage: batterySymbol(battery))
                            .font(.caption.monospacedDigit())
                            .foregroundStyle(battery <= 20 ? Theme.danger : Theme.textSecondary)
                            .accessibilityLabel("Battery \(battery) percent")
                    }
                }
                if headphones.isConnected, let noise = headphones.status?.noise {
                    Picker("Noise", selection: Binding(
                        get: { noise },
                        set: { value in
                            Task {
                                switch value {
                                case "nc": await headphones.setNoiseCancelling()
                                case "off": await headphones.setNoiseOff()
                                default:
                                    await headphones.setAmbient(
                                        level: headphones.status?.ambient ?? 1,
                                        voice: headphones.status?.voice ?? false)
                                }
                            }
                        })) {
                        Text("NC").tag("nc")
                        Text("Ambient").tag("ambient")
                        Text("Off").tag("off")
                    }
                    .pickerStyle(.segmented)
                    .labelsHidden()
                    .disabled(!headphones.canEdit)
                } else if !headphones.isConnected {
                    Text("Not connected").font(.caption).foregroundStyle(Theme.textSecondary)
                }
                Button(headphones.isConnected ? "Headphone Controls…" : "Connect Headphones…",
                       action: openControls)
                    .buttonStyle(.link)
                    .foregroundStyle(Theme.mint)
            }
        }
    }

    private func batterySymbol(_ percent: Int) -> String {
        switch percent {
        case ..<13: "battery.0"
        case ..<38: "battery.25"
        case ..<63: "battery.50"
        case ..<88: "battery.75"
        default: "battery.100"
        }
    }
}
