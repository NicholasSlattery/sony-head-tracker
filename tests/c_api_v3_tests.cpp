// c_api_v3_tests.cpp
// v3 additions to the macOS C bridge: pause, per-output switches and OSC port
// validation. Runs without hardware; nothing here starts the engine thread.
#include "test_framework.hpp"

#include "sony_head_tracker_c.h"

#include <cstdint>
#include <limits>

TEST(c_api_pause_round_trips_and_tolerates_null) {
    sht_set_paused(nullptr, true);
    CHECK(!sht_is_paused(nullptr));
    auto* handle = sht_create();
    CHECK(handle != nullptr);
    CHECK(!sht_is_paused(handle));
    sht_set_paused(handle, true);
    CHECK(sht_is_paused(handle));
    sht_set_paused(handle, false);
    CHECK(!sht_is_paused(handle));
    sht_destroy(handle);
}

TEST(c_api_outputs_validate_osc_port) {
    CHECK(!sht_set_outputs(nullptr, true, true, 0));
    auto* handle = sht_create();
    CHECK(handle != nullptr);
    CHECK(sht_set_outputs(handle, true, true, 0));
    CHECK(sht_set_outputs(handle, false, true, 9000));
    CHECK(!sht_set_outputs(handle, true, true, UINT16_MAX));
    CHECK(sht_packets_sent(handle) == 0);
    CHECK(sht_packets_sent(nullptr) == 0);
    sht_destroy(handle);
}

TEST(c_api_start_rejects_base_port_colliding_with_osc) {
    auto* handle = sht_create();
    CHECK(handle != nullptr);
    CHECK(sht_set_outputs(handle, true, true, 5000));
    CHECK(!sht_start(handle, 5000, nullptr, nullptr, nullptr));
    CHECK(!sht_start(handle, 4999, nullptr, nullptr, nullptr));   // JSON would use 5000
    sht_destroy(handle);
}

TEST(c_api_yaw_drift_is_preserved_across_filter_changes) {
    auto* handle = sht_create();
    CHECK(handle != nullptr);
    CHECK(!sht_set_yaw_drift(nullptr, 1.));
    CHECK_NEAR(sht_get_yaw_drift(handle), 0., 1e-8);
    CHECK(sht_set_yaw_drift(handle, -0.75));
    const unsigned source[3] = {1, 0, 2};
    const double sign[3] = {-1., 1., -1.};
    sht_set_filter(handle, 0.35, source, sign);
    CHECK(!sht_set_yaw_drift(handle, std::numeric_limits<double>::quiet_NaN()));
    CHECK_NEAR(sht_get_yaw_drift(handle), -0.75, 1e-8);
    CHECK(sht_set_yaw_drift(handle, 6.));
    CHECK_NEAR(sht_get_yaw_drift(handle), 5., 1e-8);
    CHECK(sht_set_yaw_drift(handle, 0.));
    CHECK_NEAR(sht_get_yaw_drift(handle), 0., 1e-8);
    sht_destroy(handle);
}
