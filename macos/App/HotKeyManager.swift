import AppKit
import Carbon.HIToolbox

/// A keyboard shortcut stored with Carbon key code and modifier flags so it can
/// be registered as a system-wide hot key without Accessibility permission.
struct KeyCombo: Codable, Equatable, Hashable, Sendable {
    var keyCode: UInt32
    var carbonModifiers: UInt32
    var display: String

    static let defaultRecenter = KeyCombo(
        keyCode: UInt32(kVK_ANSI_C),
        carbonModifiers: UInt32(controlKey | optionKey),
        display: "⌃⌥C"
    )
    static let defaultPause = KeyCombo(
        keyCode: UInt32(kVK_ANSI_P),
        carbonModifiers: UInt32(controlKey | optionKey),
        display: "⌃⌥P"
    )

    /// Builds a combo from a key-down event, or nil when it is not a usable
    /// global shortcut (a plain letter without modifiers would hijack typing).
    init?(event: NSEvent) {
        let flags = event.modifierFlags.intersection(.deviceIndependentFlagsMask)
        var carbon: UInt32 = 0
        var symbols = ""
        if flags.contains(.control) { carbon |= UInt32(controlKey); symbols += "⌃" }
        if flags.contains(.option) { carbon |= UInt32(optionKey); symbols += "⌥" }
        if flags.contains(.shift) { carbon |= UInt32(shiftKey); symbols += "⇧" }
        if flags.contains(.command) { carbon |= UInt32(cmdKey); symbols += "⌘" }
        let code = UInt32(event.keyCode)
        let functionKey = KeyCombo.functionKeyNames[code]
        guard carbon != 0 || functionKey != nil else { return nil }
        let keyName = functionKey
            ?? KeyCombo.specialKeyNames[code]
            ?? (event.charactersIgnoringModifiers ?? "").uppercased()
        guard !keyName.isEmpty else { return nil }
        self.keyCode = code
        self.carbonModifiers = carbon
        self.display = symbols + keyName
    }

    init(keyCode: UInt32, carbonModifiers: UInt32, display: String) {
        self.keyCode = keyCode
        self.carbonModifiers = carbonModifiers
        self.display = display
    }

    private static let functionKeyNames: [UInt32: String] = [
        UInt32(kVK_F1): "F1", UInt32(kVK_F2): "F2", UInt32(kVK_F3): "F3",
        UInt32(kVK_F4): "F4", UInt32(kVK_F5): "F5", UInt32(kVK_F6): "F6",
        UInt32(kVK_F7): "F7", UInt32(kVK_F8): "F8", UInt32(kVK_F9): "F9",
        UInt32(kVK_F10): "F10", UInt32(kVK_F11): "F11", UInt32(kVK_F12): "F12",
        UInt32(kVK_F13): "F13", UInt32(kVK_F14): "F14", UInt32(kVK_F15): "F15",
        UInt32(kVK_F16): "F16", UInt32(kVK_F17): "F17", UInt32(kVK_F18): "F18",
        UInt32(kVK_F19): "F19",
    ]

    private static let specialKeyNames: [UInt32: String] = [
        UInt32(kVK_Space): "Space", UInt32(kVK_Return): "↩", UInt32(kVK_Tab): "⇥",
        UInt32(kVK_LeftArrow): "←", UInt32(kVK_RightArrow): "→",
        UInt32(kVK_UpArrow): "↑", UInt32(kVK_DownArrow): "↓",
        UInt32(kVK_Home): "↖", UInt32(kVK_End): "↘",
        UInt32(kVK_PageUp): "⇞", UInt32(kVK_PageDown): "⇟",
    ]
}

enum HotKeyAction: UInt32, CaseIterable, Sendable {
    case recenter = 1
    case pause = 2

    var title: String {
        switch self {
        case .recenter: "Recenter"
        case .pause: "Pause output"
        }
    }

    var defaultsKey: String { "shortcut.\(rawValue).v1" }
    var defaultCombo: KeyCombo { self == .recenter ? .defaultRecenter : .defaultPause }
}

/// Registers system-wide hot keys through Carbon's RegisterEventHotKey, which
/// works while a game is frontmost and needs no extra permission. Registration
/// failures (usually another app owning the combo) are reported per action so
/// the UI can surface them and the menu commands remain as a fallback.
@MainActor
final class HotKeyManager {
    static let shared = HotKeyManager()

    var onEvent: (@MainActor (HotKeyAction, Bool) -> Void)?
    private(set) var failures: [HotKeyAction: String] = [:]

    private var references: [HotKeyAction: EventHotKeyRef] = [:]
    private var handlerInstalled = false
    private let signature: OSType = 0x5348_544B // 'SHTK'

    func combo(for action: HotKeyAction) -> KeyCombo? {
        let defaults = UserDefaults.standard
        if defaults.bool(forKey: action.defaultsKey + ".cleared") { return nil }
        guard let data = defaults.data(forKey: action.defaultsKey),
              let combo = try? JSONDecoder().decode(KeyCombo.self, from: data) else {
            return action.defaultCombo
        }
        return combo
    }

    func setCombo(_ combo: KeyCombo?, for action: HotKeyAction) {
        let defaults = UserDefaults.standard
        if let combo, let data = try? JSONEncoder().encode(combo) {
            defaults.set(data, forKey: action.defaultsKey)
            defaults.set(false, forKey: action.defaultsKey + ".cleared")
        } else {
            defaults.removeObject(forKey: action.defaultsKey)
            defaults.set(true, forKey: action.defaultsKey + ".cleared")
        }
        register(action)
    }

    func registerAll() {
        installHandlerIfNeeded()
        for action in HotKeyAction.allCases { register(action) }
    }

    func unregisterAll() {
        for action in HotKeyAction.allCases { unregister(action) }
    }

    private func register(_ action: HotKeyAction) {
        unregister(action)
        failures[action] = nil
        guard let combo = combo(for: action) else { return }
        if let other = HotKeyAction.allCases.first(where: {
            $0 != action && references[$0] != nil && self.combo(for: $0) == combo
        }) {
            failures[action] = "Already used for \(other.title)."
            return
        }
        var reference: EventHotKeyRef?
        let identifier = EventHotKeyID(signature: signature, id: action.rawValue)
        let status = RegisterEventHotKey(combo.keyCode, combo.carbonModifiers, identifier,
                                         GetApplicationEventTarget(), 0, &reference)
        if status == noErr, let reference {
            references[action] = reference
        } else {
            failures[action] = status == OSStatus(eventHotKeyExistsErr)
                ? "\(combo.display) is already taken by another app."
                : "macOS refused \(combo.display) (error \(status))."
        }
    }

    private func unregister(_ action: HotKeyAction) {
        if let reference = references.removeValue(forKey: action) {
            UnregisterEventHotKey(reference)
        }
    }

    private func installHandlerIfNeeded() {
        guard !handlerInstalled else { return }
        var specs = [
            EventTypeSpec(eventClass: OSType(kEventClassKeyboard), eventKind: UInt32(kEventHotKeyPressed)),
            EventTypeSpec(eventClass: OSType(kEventClassKeyboard), eventKind: UInt32(kEventHotKeyReleased)),
        ]
        let status = InstallEventHandler(GetApplicationEventTarget(), hotKeyEventHandler,
                                         numericCast(specs.count), &specs, nil, nil)
        handlerInstalled = status == noErr
    }

    fileprivate func dispatch(id: UInt32, pressed: Bool) {
        guard let action = HotKeyAction(rawValue: id) else { return }
        onEvent?(action, pressed)
    }
}

private func hotKeyEventHandler(
    _ next: EventHandlerCallRef?,
    _ event: EventRef?,
    _ userData: UnsafeMutableRawPointer?
) -> OSStatus {
    guard let event else { return OSStatus(eventNotHandledErr) }
    var identifier = EventHotKeyID()
    let status = GetEventParameter(event, EventParamName(kEventParamDirectObject),
                                   EventParamType(typeEventHotKeyID), nil,
                                   numericCast(MemoryLayout<EventHotKeyID>.size), nil, &identifier)
    guard status == noErr else { return status }
    let pressed = GetEventKind(event) == UInt32(kEventHotKeyPressed)
    let id = identifier.id
    // Carbon delivers application-target events on the main thread.
    MainActor.assumeIsolated {
        HotKeyManager.shared.dispatch(id: id, pressed: pressed)
    }
    return noErr
}
