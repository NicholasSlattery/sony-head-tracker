import Foundation
import Observation

/// One response object from `sony-headphones --json` (docs/COMPANION.md).
/// Only `connected`, `summary` and `message` are guaranteed; every other field
/// is optional and its control stays hidden when the helper omits it.
struct HeadphonesStatus: Decodable, Sendable, Equatable {
    struct Preset: Decodable, Sendable, Equatable, Identifiable, Hashable {
        let id: Int
        let name: String
    }

    struct Source: Decodable, Sendable, Equatable {
        let name: String
        let playing: Bool?
        let connected: Bool?
    }

    var connected: Bool?
    var summary: String?
    var message: String?
    var firmware: String?
    var noise: String?
    var ambient: Int?
    var ambientMax: Int?
    var voice: Bool?
    var preset: Int?
    var presets: [Preset]?
    var bands: [Int]?
    var frequencies: [Int]?
    var min: Int?
    var max: Int?
    var bass: Int?
    var dsee: Bool?
    var speak: Bool?
    var adaptive: Bool?
    var power: Int?
    var powerOptions: [String]?
    var multipoint: Bool?
    var pin: Bool?
    var sources: [Source]?
    var canSwitch: Bool?
    var vpt: Int?
    var vptOptions: [String]?
    var position: Int?
    var positionOptions: [String]?
    var diagnostics: String?

    var isConnected: Bool { connected ?? false }

    /// Battery percentage parsed from the summary ("WH-1000XM5 | 47% | AAC").
    var batteryPercent: Int? {
        guard let summary else { return nil }
        for part in summary.split(separator: "|") {
            let trimmed = part.trimmingCharacters(in: .whitespaces)
            if trimmed.hasSuffix("%"), let value = Int(trimmed.dropLast()) {
                return value
            }
        }
        return nil
    }

    var deviceName: String? {
        summary?.split(separator: "|").first.map { $0.trimmingCharacters(in: .whitespaces) }
    }
}

private struct HeadphonesDeviceList: Decodable {
    let devices: [String]
}

enum HeadphonesPhase: Equatable {
    /// No helper executable was found in any search location.
    case unavailable
    /// Helper found but not running. Nothing touches Bluetooth in this state.
    case idle
    case launching
    /// Helper running and listing devices; waiting for the user to pick one.
    case choosing
    case connecting
    case connected
    case failed(String)
}

/// Drives the local `sony-headphones --json` helper over stdin/stdout pipes.
///
/// Every action is user-initiated: the helper is only launched, connected or
/// sent a write command from an explicit button press. One command is in
/// flight at a time and edits stay disabled until the read-back arrives.
@MainActor
@Observable
final class HeadphonesModel {
    private(set) var phase: HeadphonesPhase = .idle
    private(set) var devices: [String] = []
    private(set) var status: HeadphonesStatus?
    private(set) var message: String?
    private(set) var isBusy = false
    private(set) var helperURL: URL?
    private(set) var lastDiagnostics: String?
    /// Set by the menu bar to ask the main window to show the Headphones tab.
    var pendingReveal = false

    @ObservationIgnored private var process: Process?
    @ObservationIgnored private var stdinHandle: FileHandle?
    @ObservationIgnored private var readerTask: Task<Void, Never>?
    @ObservationIgnored private var lineQueue: [String] = []
    @ObservationIgnored private var waiter: CheckedContinuation<String?, Never>?
    @ObservationIgnored private var reachedEOF = false

    static let responseTimeout: Duration = .seconds(30)

    init() {
        helperURL = Self.locateHelper()
        if helperURL == nil { phase = .unavailable }
    }

    // MARK: - Derived state

    var isConnected: Bool { phase == .connected && (status?.isConnected ?? false) }
    var canEdit: Bool { isConnected && !isBusy }
    var isRunning: Bool { process?.isRunning ?? false }

    var searchLocations: [URL] { Self.candidateURLs() }

    // MARK: - Helper discovery

    /// Signed helper inside the bundle first, beside the .app second, then the
    /// repository build output for development builds.
    static func candidateURLs() -> [URL] {
        let bundle = Bundle.main.bundleURL
        var urls = [
            bundle.appendingPathComponent("Contents/Helpers/sony-headphones"),
            bundle.deletingLastPathComponent().appendingPathComponent("sony-headphones"),
        ]
        #if DEBUG
        // macos/App/HeadphonesModel.swift -> repository root.
        let repo = URL(fileURLWithPath: #filePath)
            .deletingLastPathComponent()
            .deletingLastPathComponent()
            .deletingLastPathComponent()
        urls.append(repo.appendingPathComponent("build/macos/sony-headphones"))
        #endif
        return urls
    }

    static func locateHelper() -> URL? {
        let fm = FileManager.default
        return candidateURLs().first { fm.isExecutableFile(atPath: $0.path) }
    }

    func rescanForHelper() {
        guard !isRunning else { return }
        helperURL = Self.locateHelper()
        phase = helperURL == nil ? .unavailable : .idle
        message = helperURL == nil ? "Helper still not found." : nil
    }

    // MARK: - Lifecycle

    /// Launches the helper and reads the device list. Does not connect.
    func launch() async {
        guard !isBusy, !isRunning else { return }
        guard let url = helperURL ?? Self.locateHelper() else {
            phase = .unavailable
            return
        }
        helperURL = url
        isBusy = true
        defer { isBusy = false }
        phase = .launching
        message = nil
        status = nil
        devices = []
        lineQueue = []
        reachedEOF = false

        let proc = Process()
        proc.executableURL = url
        proc.arguments = ["--json"]
        let input = Pipe()
        let output = Pipe()
        proc.standardInput = input
        proc.standardOutput = output
        proc.standardError = FileHandle.nullDevice

        do {
            try proc.run()
        } catch {
            phase = .failed("Could not start helper: \(error.localizedDescription)")
            return
        }
        process = proc
        stdinHandle = input.fileHandleForWriting
        startReader(output.fileHandleForReading)

        guard let line = await nextLine() else {
            discardSession(reason: "Helper exited before listing devices.")
            return
        }
        guard let list = try? JSONDecoder().decode(HeadphonesDeviceList.self, from: Data(line.utf8)) else {
            discardSession(reason: "Unexpected helper output.")
            return
        }
        devices = list.devices
        phase = .choosing
        message = devices.isEmpty ? "No paired Sony headphones found." : nil
    }

    /// Connects to a device by zero-based list position (sent one-based).
    func connect(deviceAt index: Int) async {
        guard phase == .choosing || isFailedWithSession, devices.indices.contains(index) else { return }
        phase = .connecting
        if let response = await request("connect \(index + 1)") {
            phase = response.isConnected ? .connected : .choosing
            if !response.isConnected {
                message = response.message ?? "Connection failed. You can retry."
            }
        }
    }

    /// Ends the helper with `quit` and discards the session.
    func disconnect() async {
        guard isRunning else {
            resetToIdle()
            return
        }
        if let handle = stdinHandle {
            try? handle.write(contentsOf: Data("quit\n".utf8))
        }
        terminateProcess()
        resetToIdle()
    }

    /// Restart to refresh the device list, per the companion contract.
    func refreshDevices() async {
        await disconnect()
        await launch()
    }

    /// Synchronous teardown for app termination.
    func shutdown() {
        if let handle = stdinHandle {
            try? handle.write(contentsOf: Data("quit\n".utf8))
        }
        terminateProcess()
    }

    // MARK: - Commands

    func refreshStatus() async { await request("status") }
    func reReadSettings() async { await request("refresh") }
    func reReadSources() async { await request("sources") }

    func setNoiseCancelling() async { await write("nc") }
    func setNoiseOff() async { await write("off") }

    func setAmbient(level: Int, voice: Bool) async {
        let maxLevel = status?.ambientMax ?? 20
        let clamped = Swift.max(1, Swift.min(level, maxLevel))
        let voiceArg = (status?.voice != nil && voice) ? 1 : 0
        await write("ambient \(clamped) \(voiceArg)")
    }

    func selectPreset(_ id: Int) async { await write("preset \(id)") }

    /// Sends a complete EQ edit. The caller must have obtained confirmation.
    func applyEqualizer(bass: Int?, bands: [Int]) async {
        let lo = status?.min ?? -10
        let hi = status?.max ?? 10
        var parts = ["eq"]
        if status?.bass != nil, let bass {
            parts.append(String(Swift.max(-10, Swift.min(bass, 10))))
        }
        parts += bands.map { String(Swift.max(lo, Swift.min($0, hi))) }
        await write(parts.joined(separator: " "))
    }

    func undo() async { await write("undo") }
    func setDSEE(_ on: Bool) async { await write("dsee \(on ? 1 : 0)") }
    func setSpeakToChat(_ on: Bool) async { await write("speak \(on ? 1 : 0)") }
    func setAdaptive(_ on: Bool) async { await write("adaptive \(on ? 1 : 0)") }
    func setPower(_ index: Int) async { await write("power \(index)") }
    func setPin(_ on: Bool) async { await write("pin \(on ? 1 : 0)") }

    /// `sourceIndex` is zero-based; the helper takes one-based numbers.
    func switchSource(_ sourceIndex: Int) async {
        guard status?.canSwitch == true else { return }
        await write("switch \(sourceIndex + 1)")
    }

    func fixSource(_ sourceIndex: Int) async {
        guard status?.canSwitch == true, status?.pin != nil else { return }
        await write("fix \(sourceIndex + 1)")
    }

    /// Caller must have confirmed that audio may be interrupted.
    func setMultipointConfirmed(_ on: Bool) async {
        await write("multipoint \(on ? 1 : 0) confirm")
    }

    func setVPT(_ index: Int) async { await write("vpt \(index)") }
    func setPosition(_ index: Int) async { await write("position \(index)") }

    /// Requests a redacted diagnostics string. Shown for review; never uploaded.
    func fetchDiagnostics() async {
        if let response = await request("diagnostics") {
            lastDiagnostics = response.diagnostics ?? "The helper returned no diagnostics."
        }
    }

    func clearDiagnostics() { lastDiagnostics = nil }

    // MARK: - Pipe plumbing

    private var isFailedWithSession: Bool {
        if case .failed = phase { return isRunning && !devices.isEmpty }
        return false
    }

    private func write(_ command: String) async {
        guard canEdit else { return }
        await request(command)
    }

    @discardableResult
    private func request(_ command: String) async -> HeadphonesStatus? {
        guard isRunning, let handle = stdinHandle else {
            discardSession(reason: "Helper is not running.")
            return nil
        }
        guard !isBusy else { return nil }
        isBusy = true
        defer { isBusy = false }

        do {
            try handle.write(contentsOf: Data((command + "\n").utf8))
        } catch {
            discardSession(reason: "Lost connection to helper.")
            return nil
        }
        guard let line = await nextLine() else {
            if isRunning || !reachedEOF {
                discardSession(reason: "Helper did not respond in time.")
            } else {
                discardSession(reason: "Helper exited.")
            }
            return nil
        }
        guard let response = try? JSONDecoder().decode(HeadphonesStatus.self, from: Data(line.utf8)) else {
            message = "Unexpected helper response."
            return nil
        }
        apply(response)
        return response
    }

    private func apply(_ response: HeadphonesStatus) {
        var merged = response
        // Diagnostics is per-request; keep it out of the cached snapshot.
        merged.diagnostics = nil
        status = merged
        message = response.message
        if phase == .connected && !response.isConnected {
            phase = .choosing
        }
    }

    private func startReader(_ handle: FileHandle) {
        readerTask?.cancel()
        readerTask = Task { [weak self] in
            do {
                for try await line in handle.bytes.lines {
                    self?.receive(line)
                }
            } catch {}
            self?.receiveEOF()
        }
    }

    private func receive(_ line: String) {
        let trimmed = line.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !trimmed.isEmpty else { return }
        if let waiter {
            self.waiter = nil
            waiter.resume(returning: trimmed)
        } else {
            lineQueue.append(trimmed)
        }
    }

    private func receiveEOF() {
        reachedEOF = true
        if let waiter {
            self.waiter = nil
            waiter.resume(returning: nil)
        }
        if process != nil && !isBusy {
            discardSession(reason: "Helper exited.")
        }
    }

    private func nextLine() async -> String? {
        if !lineQueue.isEmpty { return lineQueue.removeFirst() }
        if reachedEOF { return nil }
        let timeout = Task { [weak self] in
            try? await Task.sleep(for: Self.responseTimeout)
            guard !Task.isCancelled else { return }
            self?.timeoutWaiter()
        }
        defer { timeout.cancel() }
        return await withCheckedContinuation { continuation in
            waiter = continuation
        }
    }

    private func timeoutWaiter() {
        if let waiter {
            self.waiter = nil
            waiter.resume(returning: nil)
        }
    }

    private func discardSession(reason: String) {
        terminateProcess()
        status = nil
        devices = []
        phase = .failed(reason)
        message = reason
    }

    private func resetToIdle() {
        status = nil
        devices = []
        message = nil
        phase = helperURL == nil ? .unavailable : .idle
    }

    private func terminateProcess() {
        readerTask?.cancel()
        readerTask = nil
        if let process, process.isRunning {
            process.terminate()
        }
        try? stdinHandle?.close()
        stdinHandle = nil
        process = nil
        lineQueue = []
        if let waiter {
            self.waiter = nil
            waiter.resume(returning: nil)
        }
    }
}
