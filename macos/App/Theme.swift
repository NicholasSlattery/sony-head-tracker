import SwiftUI

/// Visual language for the v3 app: deep navy surfaces with a mint accent.
/// Colors are paired with symbols or text everywhere state is shown, so the
/// palette never carries meaning on its own.
enum Theme {
    static let background = Color(red: 0x0d / 255, green: 0x12 / 255, blue: 0x1b / 255)
    static let sidebar = Color(red: 0x10 / 255, green: 0x16 / 255, blue: 0x21 / 255)
    static let surface = Color(red: 0x15 / 255, green: 0x1c / 255, blue: 0x28 / 255)
    static let surfaceRaised = Color(red: 0x1b / 255, green: 0x24 / 255, blue: 0x33 / 255)
    static let stroke = Color(red: 0x26 / 255, green: 0x31 / 255, blue: 0x43 / 255)
    static let mint = Color(red: 0x58 / 255, green: 0xe0 / 255, blue: 0xba / 255)
    static let mintDim = Color(red: 0x58 / 255, green: 0xe0 / 255, blue: 0xba / 255).opacity(0.16)
    static let textPrimary = Color(red: 0xe8 / 255, green: 0xee / 255, blue: 0xf6 / 255)
    static let textSecondary = Color(red: 0x8b / 255, green: 0x98 / 255, blue: 0xad / 255)
    static let warning = Color(red: 0xf5 / 255, green: 0xb7 / 255, blue: 0x4f / 255)
    static let danger = Color(red: 0xf2 / 255, green: 0x6d / 255, blue: 0x6d / 255)
    static let yaw = mint
    static let pitch = Color(red: 0x6c / 255, green: 0xa8 / 255, blue: 0xff / 255)
    static let roll = Color(red: 0xf5 / 255, green: 0xb7 / 255, blue: 0x4f / 255)

    static let cornerRadius: CGFloat = 14
}

struct CardModifier: ViewModifier {
    var padding: CGFloat = 16

    func body(content: Content) -> some View {
        content
            .padding(padding)
            .frame(maxWidth: .infinity, alignment: .leading)
            .background(Theme.surface, in: .rect(cornerRadius: Theme.cornerRadius))
            .overlay(
                RoundedRectangle(cornerRadius: Theme.cornerRadius)
                    .strokeBorder(Theme.stroke, lineWidth: 1)
            )
    }
}

extension View {
    func card(padding: CGFloat = 16) -> some View {
        modifier(CardModifier(padding: padding))
    }
}

struct SectionTitle: View {
    let title: String
    var systemImage: String?

    var body: some View {
        HStack(spacing: 8) {
            if let systemImage {
                Image(systemName: systemImage)
                    .foregroundStyle(Theme.mint)
                    .accessibilityHidden(true)
            }
            Text(title)
                .font(.headline)
                .foregroundStyle(Theme.textPrimary)
        }
    }
}

struct MintButtonStyle: ButtonStyle {
    var prominent = true

    func makeBody(configuration: Configuration) -> some View {
        MintButton(configuration: configuration, prominent: prominent)
    }

    private struct MintButton: View {
        let configuration: ButtonStyleConfiguration
        let prominent: Bool
        @Environment(\.isEnabled) private var isEnabled

        var body: some View {
            configuration.label
                .font(.system(.body, weight: .semibold))
                .padding(.horizontal, 14)
                .padding(.vertical, 7)
                .foregroundStyle(prominent ? Theme.background : Theme.textPrimary)
                .background(
                    prominent ? Theme.mint : Theme.surfaceRaised,
                    in: .rect(cornerRadius: 9)
                )
                .overlay(
                    RoundedRectangle(cornerRadius: 9)
                        .strokeBorder(prominent ? Color.clear : Theme.stroke, lineWidth: 1)
                )
                .opacity(isEnabled ? (configuration.isPressed ? 0.8 : 1) : 0.4)
                .contentShape(.rect(cornerRadius: 9))
        }
    }
}

extension ButtonStyle where Self == MintButtonStyle {
    static var mint: MintButtonStyle { MintButtonStyle(prominent: true) }
    static var mintSecondary: MintButtonStyle { MintButtonStyle(prominent: false) }
}

/// Small capsule that pairs a color with a symbol and a word.
struct StatusPill: View {
    let text: String
    let systemImage: String
    let tint: Color

    var body: some View {
        Label(text, systemImage: systemImage)
            .font(.caption.weight(.semibold))
            .padding(.horizontal, 9)
            .padding(.vertical, 4)
            .foregroundStyle(tint)
            .background(tint.opacity(0.14), in: .capsule)
    }
}
