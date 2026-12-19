#pragma once
#include "sony_head_tracker/types.hpp"
#include <algorithm>
#include <cmath>

namespace sony {
// A short interval can be useful for a quick check but extrapolating a
// single step or a startup transient makes a poor persistent correction.
// Fit unwrapped yaw against sample time in constant space, and compare
// independent halves before offering a rate. Thresholds are conservative
// screening heuristics, not a guarantee that the headset was stationary.
class DriftMeasurement {
    struct Fit {
        int count{};
        double x{}, y{}, xx{}, xy{}, yy{};
        void add(double t, double yaw) {
            const auto dx = t - x, dy = yaw - y;
            ++count;
            x += dx / count;
            y += dy / count;
            xx += dx * (t - x);
            xy += dx * (yaw - y);
            yy += dy * (yaw - y);
        }
        double rate() const { return xx > 0 ? 60 * xy / xx : 0; }
        double residual() const {
            return xx > 0 ? std::sqrt(std::max(0., (yy - xy * xy / xx) / count)) : 0;
        }
    } fit_, first_, second_;
    std::chrono::steady_clock::time_point start_{}, last_{};
    double lastYaw_{}, pitch_{}, roll_{}, delta_{}, peak_{}, elapsed_{};
    int seconds_{};
    std::uint8_t counter_{};
public:
    enum class Status { idle, running, measured, interrupted, moved, unstable, negligible };
    Status status{Status::idle};
    void begin(int seconds) {
        *this = {};
        seconds_ = seconds;
        status = Status::running;
    }
    void interrupt() {
        if (status == Status::running) status = Status::interrupted;
    }
    void observe(const MotionSample &m, double yaw) {
        if (status != Status::running) return;
        if (!fit_.count) {
            start_ = last_ = m.receivedAt;
            counter_ = m.resetCounter;
            lastYaw_ = yaw;
            pitch_ = m.euler.pitch;
            roll_ = m.euler.roll;
        }
        const double dt = std::chrono::duration<double>(m.receivedAt - last_).count();
        if (counter_ != m.resetCounter || dt < 0 || dt > .5) {
            interrupt();
            return;
        }
        const auto step = std::remainder(yaw - lastYaw_, 360.);
        const auto g = m.angularVelocity.value_or(Vec3{});
        if (std::abs(step) > .5 || std::abs(m.euler.pitch - pitch_) > .8 ||
            std::abs(std::remainder(m.euler.roll - roll_, 360.)) > .8 ||
            std::hypot(g.x, g.y, g.z) > .06) {
            status = Status::moved;
            return;
        }
        lastYaw_ = yaw;
        last_ = m.receivedAt;
        delta_ += step;
        peak_ = std::max(peak_, std::abs(delta_));
        elapsed_ = std::chrono::duration<double>(last_ - start_).count();
        fit_.add(elapsed_, delta_);
        (elapsed_ < seconds_ * .5 ? first_ : second_).add(elapsed_, delta_);
        if (elapsed_ < seconds_) return;
        const double rate = fit_.rate();
        if (first_.count < 10 || second_.count < 10 || std::abs(rate) > 5 ||
            fit_.residual() > .12 ||
            std::abs(first_.rate() - second_.rate()) > std::max(.08, std::abs(rate) * .55)) {
            status = Status::unstable;
        } else if (std::abs(rate) < .03 || std::abs(rate) * elapsed_ / 60 < .08) {
            status = Status::negligible;
        } else if (first_.rate() * second_.rate() <= 0.) {
            status = Status::unstable;
        } else {
            status = Status::measured;
        }
    }
    double rate() const { return fit_.rate(); }
    double peak() const { return peak_; }
    double delta() const { return delta_; }
    double remaining() const { return std::max(0., seconds_ - elapsed_); }
};
} // namespace sony
