#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct SHTHandle SHTHandle;

typedef struct {
    double rotation_vector[3];
    double quaternion[4];
    double ypr_degrees[3];
    double gyroscope[3];
    double accelerometer[3];
    bool has_gyroscope;
    bool has_accelerometer;
    uint8_t reset_counter;
    double packets_per_second;
    double receive_latency_ms;
    bool paused;                 // output is paused; the sensor keeps streaming
} SHTSample;

typedef struct {
    double smoothing;
    uint16_t udp_port;
    unsigned axis_source[3];
    double axis_sign[3];
} SHTConfig;

typedef enum {
    SHT_STATUS_STOPPED = 0,
    SHT_STATUS_SCANNING = 1,
    SHT_STATUS_CONNECTED = 2,
    SHT_STATUS_RECONNECTING = 3,
    SHT_STATUS_PERMISSION_DENIED = 4,
    SHT_STATUS_NOT_VISIBLE = 5,
    SHT_STATUS_NOT_VERIFIED = 6,
    SHT_STATUS_FEATURE_WRITE_FAILED = 7,
    SHT_STATUS_STREAM_TIMEOUT = 8,
    SHT_STATUS_UDP_ERROR = 9,
    SHT_STATUS_ERROR = 10
} SHTStatus;

typedef void (*SHTSampleCallback)(const SHTSample *sample, void *context);
typedef void (*SHTStatusCallback)(SHTStatus status,
                                  const char *message_utf8,
                                  void *context);

SHTHandle *sht_create(void);
void sht_destroy(SHTHandle *handle);
bool sht_start(SHTHandle *handle,
               uint16_t base_port,
               SHTSampleCallback sample_callback,
               SHTStatusCallback status_callback,
               void *context);
void sht_stop(SHTHandle *handle);
void sht_recenter(SHTHandle *handle);
void sht_set_filter(SHTHandle *handle,
                    double smoothing,
                    const unsigned axis_source[3],
                    const double axis_sign[3]);

// Signed observed yaw drift in degrees per minute (positive subtracts a
// positive yaw creep). Clamped to -5..5; 0 disables. Applied live and kept for
// later sessions of this handle; persistence is the caller's job. Returns false,
// changing nothing, for a non-finite value.
bool sht_set_yaw_drift(SHTHandle *handle, double degrees_per_minute);
double sht_get_yaw_drift(SHTHandle *handle);

// Pause keeps the sensor and filter running but stops every UDP output, so the
// receiver holds its last pose. Safe to call at any time, including while stopped.
void sht_set_paused(SHTHandle *handle, bool paused);
bool sht_is_paused(SHTHandle *handle);

// Per-output switches and the optional OSC /ypr destination (0 disables OSC).
// Applied live on the next sample and kept for later sessions. Returns false,
// changing nothing, when osc_port equals the current base port or base port + 1.
bool sht_set_outputs(SHTHandle *handle, bool open_track, bool json, uint16_t osc_port);

// Number of samples for which at least one UDP datagram was sent.
uint64_t sht_packets_sent(SHTHandle *handle);
bool sht_set_response(SHTHandle *handle, double gain, double dead_zone);

// Returns the required UTF-8 buffer size including the trailing NUL. When
// buffer is non-null and capacity is nonzero, writes a NUL-terminated,
// shareable diagnostic snapshot with personal device identifiers omitted.
size_t sht_get_diagnostics(SHTHandle *handle, char *buffer, size_t capacity);
bool sht_load_config(SHTConfig *config);
bool sht_save_config(const SHTConfig *config);

#ifdef __cplusplus
}
#endif
