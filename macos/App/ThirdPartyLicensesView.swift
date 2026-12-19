import SwiftUI

struct ThirdPartyLicensesView: View {
    var body: some View {
        VStack(alignment: .leading, spacing: 8) {
            Text("Sony Head Tracker")
                .font(.headline)
            Text("MIT licensed. Unofficial and not affiliated with or endorsed by Sony.")
            if let repositoryURL = URL(
                string: "https://github.com/NicholasSlattery/sony-head-tracker"
            ) {
                Link("NicholasSlattery/sony-head-tracker", destination: repositoryURL)
            }
            Text(Self.licenseText)
                .font(.caption.monospaced())
                .textSelection(.enabled)
                .frame(maxHeight: 220)
        }
    }

    private static let licenseText: String = {
        guard let url = Bundle.main.url(
            forResource: "sony-head-tracker-LICENSE",
            withExtension: "txt"
        ) else {
            return "License resource is unavailable."
        }
        return (try? String(contentsOf: url, encoding: .utf8))
            ?? "License resource could not be read."
    }()
}

/// Version, release link and license (Q37). Release checks are explicit:
/// the app never polls or installs updates on its own.
struct AboutView: View {
    private var version: String {
        let short = Bundle.main.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String ?? "?"
        let build = Bundle.main.object(forInfoDictionaryKey: "CFBundleVersion") as? String ?? "?"
        return "\(short) (\(build))"
    }

    var body: some View {
        PageScaffold(title: "About", subtitle: "Sony Head Tracker for macOS") {
            VStack(alignment: .leading, spacing: 10) {
                HStack {
                    Text("Version").foregroundStyle(Theme.textSecondary)
                    Spacer()
                    Text(version).monospacedDigit().foregroundStyle(Theme.textPrimary)
                }
                HStack {
                    Button("Check Releases", systemImage: "arrow.down.circle") {
                        SystemLinks.open(SystemLinks.releases)
                    }
                    .buttonStyle(.mint)
                    Button("macOS Guide", systemImage: "book") {
                        SystemLinks.open(SystemLinks.macGuide)
                    }
                    .buttonStyle(.mintSecondary)
                }
                Text("Opens the official download page in your browser. Nothing is downloaded automatically.")
                    .font(.caption)
                    .foregroundStyle(Theme.textSecondary)
            }
            .card()

            ThirdPartyLicensesView()
                .foregroundStyle(Theme.textPrimary)
                .card()
        }
    }
}
