import Foundation

/// Timed stillness test (roadmap Q09). Records the filtered pose while the user
/// holds still, discards the interval on any interruption, and reports signed
/// drift per axis from a least-squares fit, so a single jump cannot masquerade
/// as gradual drift.
struct DriftAnalyzer: Sendable {
    struct Sample: Sendable {
        let time: TimeInterval
        let yaw: Double
        let pitch: Double
        let roll: Double
    }

    struct AxisResult: Sendable, Equatable {
        let degreesPerMinute: Double
        let maxExcursion: Double
    }

    enum Outcome: Sendable, Equatable {
        case measured
        case inconclusive(String)
        case interrupted(String)
    }

    struct Result: Sendable, Equatable, Identifiable {
        let id = UUID()
        let finishedAt: Date
        let duration: TimeInterval
        let outcome: Outcome
        let yaw: AxisResult
        let pitch: AxisResult
        let roll: AxisResult
        let gapCount: Int
        let sampleCount: Int
        /// Yaw rate fitted separately over each half of the interval.
        var yawFirstHalf: Double = 0
        var yawSecondHalf: Double = 0
        /// Largest yaw distance from the straight-line fit: a settling jump shows here.
        var yawFitResidual: Double = 0
        /// Correction already applied while measuring; the reading is what remains.
        var appliedYawCorrection: Double = 0
        /// Seconds between the first sample of the tracking session and the test start.
        var warmUpSeconds: TimeInterval = .infinity
    }

    /// Samples further apart than this count as a packet gap.
    static let gapThreshold: TimeInterval = 0.25
    /// A gap this long breaks the uninterrupted segment.
    static let interruptionThreshold: TimeInterval = 1.0
    /// Larger excursions mean the head moved; the drift figure would be meaningless.
    static let movementThreshold = 12.0

    private(set) var samples: [Sample] = []
    private(set) var gapCount = 0
    private(set) var interruption: String?
    private var lastResetCounter: UInt8?
    private var unwrapOffset = 0.0
    private var lastRawYaw: Double?

    mutating func add(time: TimeInterval, yaw rawYaw: Double, pitch: Double, roll: Double,
                      resetCounter: UInt8) {
        guard interruption == nil else { return }
        if let lastResetCounter, lastResetCounter != resetCounter {
            interruption = "The headset reset its reference frame."
            return
        }
        lastResetCounter = resetCounter
        if let last = samples.last {
            let delta = time - last.time
            if delta > Self.interruptionThreshold {
                interruption = "Samples stopped for \(delta.formatted(.number.precision(.fractionLength(1)))) s."
                return
            }
            if delta > Self.gapThreshold { gapCount += 1 }
        }
        // Unwrap yaw across ±180° so a drift through the seam stays continuous.
        if let lastRawYaw {
            let step = rawYaw - lastRawYaw
            if step > 180 { unwrapOffset -= 360 } else if step < -180 { unwrapOffset += 360 }
        }
        lastRawYaw = rawYaw
        samples.append(Sample(time: time, yaw: rawYaw + unwrapOffset, pitch: pitch, roll: roll))
    }

    mutating func interrupt(_ reason: String) {
        if interruption == nil { interruption = reason }
    }

    func finish(at date: Date) -> Result {
        let duration = (samples.last?.time ?? 0) - (samples.first?.time ?? 0)
        let yaw = Self.axis(samples.map { ($0.time, $0.yaw) })
        let pitch = Self.axis(samples.map { ($0.time, $0.pitch) })
        let roll = Self.axis(samples.map { ($0.time, $0.roll) })
        let outcome: Outcome
        if let interruption {
            outcome = .interrupted(interruption)
        } else if samples.count < 20 || duration < 9.5 {
            outcome = .inconclusive("Too few samples to fit a trend.")
        } else if max(yaw.maxExcursion, pitch.maxExcursion, roll.maxExcursion) > Self.movementThreshold {
            outcome = .inconclusive("The pose moved more than \(Int(Self.movementThreshold))°; hold still and retry.")
        } else {
            outcome = .measured
        }
        var result = Result(finishedAt: date, duration: duration, outcome: outcome,
                            yaw: yaw, pitch: pitch, roll: roll,
                            gapCount: gapCount, sampleCount: samples.count)
        if let first = samples.first, samples.count >= 20 {
            let mid = first.time + duration / 2
            result.yawFirstHalf = Self.axis(samples.filter { $0.time <= mid }.map { ($0.time, $0.yaw) }).degreesPerMinute
            result.yawSecondHalf = Self.axis(samples.filter { $0.time >= mid }.map { ($0.time, $0.yaw) }).degreesPerMinute
            let slope = yaw.degreesPerMinute / 60
            let n = Double(samples.count)
            let meanT = samples.reduce(0) { $0 + $1.time } / n
            let meanV = samples.reduce(0) { $0 + $1.yaw } / n
            result.yawFitResidual = samples.reduce(0) {
                max($0, abs($1.yaw - (meanV + slope * ($1.time - meanT))))
            }
        }
        return result
    }

    // MARK: Optional manual yaw-drift correction

    /// A drift figure the user may choose to load as a correction, or why not.
    struct YawSuggestion: Sendable, Equatable {
        /// Total observed yaw drift (residual plus what was already applied), or nil.
        let observed: Double?
        let summary: String
        let caveats: [String]
    }

    static let warmUpSeconds: TimeInterval = 120
    static let tinyReading = 0.1
    static let maxCorrection = 5.0
    static let maxFitResidual = 1.0

    /// Never extrapolates a settling jump: a step away from the fitted line,
    /// halves that disagree, or a test started during warm-up yields no figure.
    static func yawSuggestion(for result: Result) -> YawSuggestion {
        guard result.outcome == .measured else {
            return YawSuggestion(observed: nil,
                                 summary: "Only a completed, steady test can suggest a correction.",
                                 caveats: [])
        }
        if result.warmUpSeconds < warmUpSeconds {
            return YawSuggestion(observed: nil,
                                 summary: "Started \(Int(result.warmUpSeconds)) s after tracking began. Headsets often settle "
                                     + "with a one-off jump in the first minute or two; wait \(Int(warmUpSeconds)) s and measure again.",
                                 caveats: [])
        }
        if result.yawFitResidual > maxFitResidual {
            return YawSuggestion(observed: nil,
                                 summary: "Yaw stepped \(result.yawFitResidual.formatted(.number.precision(.fractionLength(1))))° "
                                     + "away from a steady trend. A one-off settling jump is not drift; measure again once it is steady.",
                                 caveats: [])
        }
        let first = result.yawFirstHalf, second = result.yawSecondHalf
        if abs(first - second) > max(0.3, 0.5 * max(abs(first), abs(second))) {
            return YawSuggestion(observed: nil,
                                 summary: "The rate changed during the test (\(signed(first)) then \(signed(second)) °/min). "
                                     + "A fixed rate cannot correct unstable drift; try a longer test after warm-up.",
                                 caveats: [])
        }
        let total = result.yaw.degreesPerMinute + result.appliedYawCorrection
        if abs(total) < tinyReading {
            return YawSuggestion(observed: nil,
                                 summary: "Yaw drift is under \(tinyReading.formatted()) °/min, within measurement noise. No correction needed.",
                                 caveats: [])
        }
        var caveats: [String] = []
        if result.appliedYawCorrection != 0 {
            caveats.append("Measured with \(signed(result.appliedYawCorrection)) °/min already applied; the figure adds it back.")
        }
        if result.duration < 60 {
            caveats.append("Short test: a 1 or 10 minute test gives a far more reliable rate.")
        }
        var observed = total
        if abs(total) > maxCorrection {
            observed = total > 0 ? maxCorrection : -maxCorrection
            caveats.append("Reading exceeds the ±\(Int(maxCorrection)) °/min limit and was capped. "
                           + "Drift this large usually means movement or a headset still settling.")
        }
        return YawSuggestion(observed: observed,
                             summary: "Observed yaw drift: \(signed(observed)) °/min. Load it into the correction below, "
                                 + "choose a strength and apply it yourself.",
                             caveats: caveats)
    }

    static func signed(_ value: Double) -> String {
        "\(value >= 0 ? "+" : "−")\(abs(value).formatted(.number.precision(.fractionLength(2))))"
    }

    private static func axis(_ points: [(TimeInterval, Double)]) -> AxisResult {
        guard let first = points.first, points.count > 1 else {
            return AxisResult(degreesPerMinute: 0, maxExcursion: 0)
        }
        let n = Double(points.count)
        let meanT = points.reduce(0) { $0 + ($1.0 - first.0) } / n
        let meanV = points.reduce(0) { $0 + $1.1 } / n
        var numerator = 0.0
        var denominator = 0.0
        var excursion = 0.0
        for (time, value) in points {
            let t = time - first.0 - meanT
            numerator += t * (value - meanV)
            denominator += t * t
            excursion = max(excursion, abs(value - first.1))
        }
        let slope = denominator > 0 ? numerator / denominator : 0
        return AxisResult(degreesPerMinute: slope * 60, maxExcursion: excursion)
    }
}
