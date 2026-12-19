// orientation.cpp
// Orientation filter (smoothing, recenter, gentle drift correction, axis map).
// Pure: operates only on MotionSample and the maths helpers.
#include "sony_head_tracker/orientation.hpp"

#include "sony_head_tracker/math.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace sony {

OrientationFilter::OrientationFilter(FilterConfig config) : config_(config) {}
void OrientationFilter::setConfig(FilterConfig config) {
    if (config.axes.sign != config_.axes.sign || config.axes.source != config_.axes.source ||
        config.driftCorrectionPerSecond != config_.driftCorrectionPerSecond) {
        drift_ = {};
        integratedDrift_ = {};
        gyroBias_ = {};
    }
    if (config.yawDriftDegreesPerMinute != config_.yawDriftDegreesPerMinute ||
        config.axes.sign != config_.axes.sign || config.axes.source != config_.axes.source)
        yawOffsetDegrees_ = 0;
    config_ = config;
}
void OrientationFilter::recenter() { recenterPending_ = true; }

MotionSample OrientationFilter::process(MotionSample sample) {
    if (sample.angularVelocity) sample.angularVelocity = remap(*sample.angularVelocity, config_.axes);
    if (sample.acceleration) sample.acceleration = remap(*sample.acceleration, config_.axes);
    // Missing angular velocity behaves as zero for the still-detection heuristic,
    // so an orientation-only device simply forgoes drift correction.
    const Vec3 angular = sample.angularVelocity.value_or(Vec3{});
    latestRaw_ = rotationVectorToQuaternion(sample.rotationVector);
    const auto referenceReset = haveResetCounter_ && sample.resetCounter != lastResetCounter_;
    lastResetCounter_ = sample.resetCounter;
    haveResetCounter_ = true;
    if (!initialized_ || referenceReset) {
        // Reset counter changes mean the protocol's arbitrary reference frame changed.
        filtered_ = latestRaw_;
        center_ = latestRaw_;
        yawOffsetDegrees_ = 0;
        drift_ = {};
        gyroBias_ = {};
        integratedDrift_ = {};
        last_ = sample.receivedAt;
        initialized_ = true;
        recenterPending_ = false;
    }
    const auto elapsed = std::chrono::duration<double>(sample.receivedAt - last_).count();
    const auto dt = std::clamp(elapsed, 0.0, 0.1);
    last_ = sample.receivedAt;
    const auto speed = std::sqrt(angular.x*angular.x + angular.y*angular.y + angular.z*angular.z);
    const auto fast = std::clamp(speed / std::max(0.01, config_.fastMovementRadiansPerSecond), 0.0, 1.0);
    const auto alpha = std::clamp(config_.smoothing + (1.0-config_.smoothing)*fast, 0.001, 1.0);
    filtered_ = slerp(filtered_, latestRaw_, alpha);
    // Estimate only a tiny gyro bias while nearly still. Never pull a deliberately held pose toward center.
    // 0.08 rad/s treated a deliberate 3 degrees/s pan as a stationary
    // bias. Its residual kept turning the camera long after the pan ended.
    // Only learn sub-degree motion, and never integrate stale bias through
    // a gap or a sample with no angular-velocity measurement.
    if (sample.angularVelocity && speed < 0.01 && dt < 0.1 && config_.driftCorrectionPerSecond > 0.0) {
        const auto adapt=std::clamp(config_.driftCorrectionPerSecond*dt,0.0,0.01);
        gyroBias_.x+=(angular.x-gyroBias_.x)*adapt;
        gyroBias_.y+=(angular.y-gyroBias_.y)*adapt;
        gyroBias_.z+=(angular.z-gyroBias_.z)*adapt;
        integratedDrift_.x+=gyroBias_.x*dt;integratedDrift_.y+=gyroBias_.y*dt;integratedDrift_.z+=gyroBias_.z*dt;
        drift_=rotationVectorToQuaternion(integratedDrift_);
    }
    // Apply a rate, never a pull toward center. Advance only with valid
    // sensor time so sleeping or unplugging cannot produce a yaw jump.
    if (elapsed > 0 && elapsed <= 0.5 && std::isfinite(config_.yawDriftDegreesPerMinute)) {
        const double rate = std::clamp(config_.yawDriftDegreesPerMinute, -5., 5.);
        yawOffsetDegrees_ = std::remainder(yawOffsetDegrees_ + rate * elapsed / 60., 360.);
    }
    if (recenterPending_) {
        yawOffsetDegrees_ = 0;
        // Recenter the displayed, filtered pose so the requested pose is neutral immediately.
        center_ = filtered_;
        drift_ = {};
        gyroBias_ = {};
        integratedDrift_ = {};
        recenterPending_ = false;
    }
    // Head-local motion composes on the right of the absolute protocol orientation,
    // so inverse(center) * current recovers motion in the captured head frame.
    const auto relativeRaw = multiply(conjugate(center_), filtered_);
    // AxisMapping relabels output controls, so apply it to relative motion only. This
    // intentionally supports its reflection mappings without treating them as bases.
    const auto mappedRelative = rotationVectorToQuaternion(
        remap(quaternionToRotationVector(relativeRaw), config_.axes));
    sample.orientation = multiply(conjugate(drift_), mappedRelative);
    // Left multiplication rotates about mapped world Z, preserving pitch
    // and roll. Recalibration observes the yaw before this manual term.
    originalYaw_ = quaternionToEulerDegrees(sample.orientation).yaw;
    if (yawOffsetDegrees_ != 0.) {
        const auto turn = rotationVectorToQuaternion({0, 0, -yawOffsetDegrees_ * std::numbers::pi / 180.});
        sample.orientation = multiply(turn, sample.orientation);
    }
    sample.rotationVector = quaternionToRotationVector(sample.orientation);
    sample.euler = quaternionToEulerDegrees(sample.orientation);
    return sample;
}

} // namespace sony
