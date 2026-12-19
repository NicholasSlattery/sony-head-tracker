import SwiftUI

/// Attitude indicator plus numeric yaw/pitch/roll readouts.
struct OrientationReadoutView: View {
    let tracker: TrackerModel

    var body: some View {
        HStack(alignment: .center, spacing: 20) {
            AttitudeIndicator(yaw: tracker.yaw, pitch: tracker.pitch, roll: tracker.roll,
                              active: tracker.isRunning && !tracker.isPaused)
                .frame(width: 190, height: 190)
                .accessibilityHidden(true)

            VStack(spacing: 10) {
                AngleBar(label: "Yaw", value: tracker.yaw, color: Theme.yaw, range: 180)
                AngleBar(label: "Pitch", value: tracker.pitch, color: Theme.pitch, range: 90)
                AngleBar(label: "Roll", value: tracker.roll, color: Theme.roll, range: 90)
            }
        }
        .card(padding: 18)
        .accessibilityElement(children: .contain)
        .accessibilityLabel("Head orientation")
    }
}

/// Live signed bar for one axis; used on the dashboard and in the axis check.
struct AngleBar: View {
    let label: String
    let value: Double
    let color: Color
    var range: Double = 90

    var body: some View {
        VStack(alignment: .leading, spacing: 5) {
            HStack {
                Text(label)
                    .font(.callout.weight(.medium))
                    .foregroundStyle(Theme.textSecondary)
                Spacer()
                Text("\(value, format: .number.precision(.fractionLength(1)))°")
                    .font(.system(.title3, design: .rounded, weight: .semibold).monospacedDigit())
                    .foregroundStyle(Theme.textPrimary)
                    .contentTransition(.numericText())
            }
            GeometryReader { proxy in
                let width = proxy.size.width
                let fraction = max(-1, min(1, value / range))
                ZStack(alignment: .leading) {
                    Capsule().fill(Theme.surfaceRaised)
                    Rectangle()
                        .fill(Theme.stroke)
                        .frame(width: 1)
                        .offset(x: width / 2)
                    Capsule()
                        .fill(color)
                        .frame(width: abs(fraction) * width / 2, height: 6)
                        .offset(x: fraction >= 0 ? width / 2 : width / 2 * (1 + fraction))
                }
            }
            .frame(height: 6)
        }
        .accessibilityElement(children: .ignore)
        .accessibilityLabel(label)
        .accessibilityValue("\(value.formatted(.number.precision(.fractionLength(1)))) degrees")
    }
}

/// Horizon that rolls and pitches with the head, ringed by a yaw compass.
struct AttitudeIndicator: View {
    let yaw: Double
    let pitch: Double
    let roll: Double
    let active: Bool

    var body: some View {
        Canvas { context, size in
            let side = min(size.width, size.height)
            let center = CGPoint(x: size.width / 2, y: size.height / 2)
            let radius = side / 2 - 14
            let disc = Path(ellipseIn: CGRect(x: center.x - radius, y: center.y - radius,
                                              width: radius * 2, height: radius * 2))

            // Horizon: sky and ground, rotated by roll and shifted by pitch.
            var horizon = context
            horizon.clip(to: disc)
            horizon.translateBy(x: center.x, y: center.y)
            horizon.rotate(by: .degrees(-roll))
            let pitchOffset = CGFloat(max(-60, min(60, pitch))) / 60 * radius
            horizon.fill(Path(CGRect(x: -side, y: -side * 2 + pitchOffset, width: side * 2, height: side * 2)),
                         with: .color(Theme.surfaceRaised))
            horizon.fill(Path(CGRect(x: -side, y: pitchOffset, width: side * 2, height: side * 2)),
                         with: .color(Theme.mint.opacity(active ? 0.22 : 0.08)))
            var line = Path()
            line.move(to: CGPoint(x: -side, y: pitchOffset))
            line.addLine(to: CGPoint(x: side, y: pitchOffset))
            horizon.stroke(line, with: .color(Theme.mint.opacity(active ? 0.9 : 0.35)), lineWidth: 1.5)
            for step in [-20.0, -10.0, 10.0, 20.0] {
                let y = pitchOffset - CGFloat(step) / 60 * radius
                var tick = Path()
                let half = step.magnitude == 10 ? radius * 0.18 : radius * 0.3
                tick.move(to: CGPoint(x: -half, y: y))
                tick.addLine(to: CGPoint(x: half, y: y))
                horizon.stroke(tick, with: .color(Theme.textSecondary.opacity(0.5)), lineWidth: 1)
            }

            // Fixed aircraft-style reference marker.
            var marker = Path()
            marker.move(to: CGPoint(x: center.x - radius * 0.38, y: center.y))
            marker.addLine(to: CGPoint(x: center.x - radius * 0.12, y: center.y))
            marker.addLine(to: CGPoint(x: center.x, y: center.y + radius * 0.08))
            marker.addLine(to: CGPoint(x: center.x + radius * 0.12, y: center.y))
            marker.addLine(to: CGPoint(x: center.x + radius * 0.38, y: center.y))
            context.stroke(marker, with: .color(Theme.textPrimary), style: StrokeStyle(lineWidth: 2.5, lineCap: .round, lineJoin: .round))

            // Compass ring with a yaw needle.
            context.stroke(disc, with: .color(Theme.stroke), lineWidth: 1)
            let ringRadius = radius + 8
            for index in 0..<36 {
                let angle = Angle.degrees(Double(index) * 10 - 90)
                let major = index % 9 == 0
                let inner = ringRadius - (major ? 6 : 3)
                var tick = Path()
                tick.move(to: CGPoint(x: center.x + cos(angle.radians) * inner, y: center.y + sin(angle.radians) * inner))
                tick.addLine(to: CGPoint(x: center.x + cos(angle.radians) * ringRadius, y: center.y + sin(angle.radians) * ringRadius))
                context.stroke(tick, with: .color(Theme.textSecondary.opacity(major ? 0.8 : 0.35)), lineWidth: major ? 1.5 : 1)
            }
            let yawAngle = Angle.degrees(yaw - 90)
            let needle = CGPoint(x: center.x + cos(yawAngle.radians) * ringRadius,
                                 y: center.y + sin(yawAngle.radians) * ringRadius)
            context.fill(Path(ellipseIn: CGRect(x: needle.x - 5, y: needle.y - 5, width: 10, height: 10)),
                         with: .color(Theme.mint))
        }
    }
}
