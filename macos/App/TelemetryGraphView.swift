import SwiftUI

/// Recent orientation. Each axis has its own color and line style, so the graph
/// still reads in grayscale or for color-blind users (Q32).
struct TelemetryGraphView: View {
    let history: [OrientationPoint]

    var body: some View {
        VStack(alignment: .leading, spacing: 10) {
            HStack {
                SectionTitle(title: "Recent motion", systemImage: "waveform.path.ecg")
                Spacer()
                GraphLegend(label: "Yaw", color: Theme.yaw, dash: [])
                GraphLegend(label: "Pitch", color: Theme.pitch, dash: [6, 3])
                GraphLegend(label: "Roll", color: Theme.roll, dash: [2, 3])
            }
            Canvas { context, size in
                drawGrid(context: &context, size: size)
                draw(history.map(\.yaw), color: Theme.yaw, dash: [], context: &context, size: size)
                draw(history.map(\.pitch), color: Theme.pitch, dash: [6, 3], context: &context, size: size)
                draw(history.map(\.roll), color: Theme.roll, dash: [2, 3], context: &context, size: size)
            }
            .frame(height: 150)
            .background(Theme.background.opacity(0.6), in: .rect(cornerRadius: 10))
        }
        .card()
        .accessibilityElement(children: .ignore)
        .accessibilityLabel("Recent orientation graph")
        .accessibilityValue(summary)
    }

    private var summary: String {
        guard let latest = history.last else { return "No samples" }
        return "Latest yaw \(latest.yaw.formatted(.number.precision(.fractionLength(1)))) degrees, "
            + "pitch \(latest.pitch.formatted(.number.precision(.fractionLength(1)))) degrees, "
            + "roll \(latest.roll.formatted(.number.precision(.fractionLength(1)))) degrees"
    }

    private func drawGrid(context: inout GraphicsContext, size: CGSize) {
        for fraction in [0.25, 0.5, 0.75] {
            var line = Path()
            let y = size.height * fraction
            line.move(to: CGPoint(x: 0, y: y))
            line.addLine(to: CGPoint(x: size.width, y: y))
            context.stroke(line, with: .color(Theme.stroke.opacity(fraction == 0.5 ? 1 : 0.5)), lineWidth: 1)
        }
    }

    /// Plots ±90° full scale so typical head motion fills the graph.
    private func draw(
        _ values: [Double],
        color: Color,
        dash: [CGFloat],
        context: inout GraphicsContext,
        size: CGSize
    ) {
        guard values.count > 1 else { return }
        var path = Path()
        for (index, value) in values.enumerated() {
            let x = size.width * CGFloat(index) / CGFloat(values.count - 1)
            let normalized = max(-90, min(90, value)) / 180 + 0.5
            let point = CGPoint(x: x, y: size.height * CGFloat(1 - normalized))
            if index == 0 { path.move(to: point) } else { path.addLine(to: point) }
        }
        context.stroke(path, with: .color(color), style: StrokeStyle(lineWidth: 1.6, lineCap: .round, dash: dash))
    }
}

private struct GraphLegend: View {
    let label: String
    let color: Color
    let dash: [CGFloat]

    var body: some View {
        HStack(spacing: 5) {
            Canvas { context, size in
                var line = Path()
                line.move(to: CGPoint(x: 0, y: size.height / 2))
                line.addLine(to: CGPoint(x: size.width, y: size.height / 2))
                context.stroke(line, with: .color(color), style: StrokeStyle(lineWidth: 2, dash: dash))
            }
            .frame(width: 18, height: 8)
            Text(label)
                .font(.caption)
                .foregroundStyle(Theme.textSecondary)
        }
    }
}
