// report_parser_tests.cpp
// Exercises the HID report-descriptor walker against a synthetic descriptor that
// mirrors the Android Head Tracker shape: a rotation vector (3x int16) plus a
// reset counter (uint8), all under report ID 1 on the sensor page.
#include "test_framework.hpp"

#include "sony_head_tracker/hid_report_parser.hpp"
#include "sony_head_tracker/hid_usages.hpp"
#include "sony_head_tracker/macos_support.hpp"

#include <cstdint>
#include <vector>

using namespace sony;

namespace {

// Item prefix helpers keep the descriptor readable.
constexpr std::uint8_t kUsagePage16 = 0x06, kUsage8 = 0x09, kUsage16 = 0x0A;
constexpr std::uint8_t kCollection = 0xA1, kEndCollection = 0xC0;
constexpr std::uint8_t kReportId8 = 0x85, kReportSize8 = 0x75, kReportCount8 = 0x95;
constexpr std::uint8_t kLogicalMin8 = 0x15, kLogicalMin16 = 0x16, kLogicalMax16 = 0x26;
constexpr std::uint8_t kInput = 0x81, kFeature = 0xB1;

std::vector<std::uint8_t> sampleDescriptor() {
    return {
        kUsagePage16, 0x20, 0x00,          // Usage Page (Sensor 0x20)
        kUsage8, 0xE1,                     // Usage (0xE1)
        kCollection, 0x01,                 // Collection (Application)
          kReportId8, 0x01,                // Report ID 1
          // Rotation vector: 3 x int16
          kUsage16, 0x44, 0x05,            // Usage (Rotation 0x0544)
          kLogicalMin16, 0x00, 0x80,       // Logical Min -32768
          kLogicalMax16, 0xFF, 0x7F,       // Logical Max 32767
          kReportSize8, 0x10,              // Report Size 16
          kReportCount8, 0x03,             // Report Count 3
          kInput, 0x02,                    // Input (Data,Var,Abs)
          // Reset counter: 1 x uint8
          kUsage16, 0x46, 0x05,            // Usage (ResetCounter 0x0546)
          kLogicalMin8, 0x00,              // Logical Min 0
          kLogicalMax16, 0xFF, 0x00,       // Logical Max 255
          kReportSize8, 0x08,              // Report Size 8
          kReportCount8, 0x01,             // Report Count 1
          kInput, 0x02,                    // Input (Data,Var,Abs)
          // Feature: report interval, 1 x uint16
          kUsage16, 0x0E, 0x03,            // Usage (Report Interval 0x030E)
          kReportSize8, 0x10,              // Report Size 16
          kReportCount8, 0x01,             // Report Count 1
          kFeature, 0x02,                  // Feature (Data,Var,Abs)
        kEndCollection,
    };
}

const ParsedField* findInput(const ParsedDescriptor& d, std::uint16_t usage) {
    for (const auto& f : d.fields)
        if (f.kind == ReportKind::input && f.field.usage == usage) return &f;
    return nullptr;
}

} // namespace

TEST(parser_captures_report_ids_and_top_usage) {
    const auto d = parseReportDescriptor(sampleDescriptor());
    CHECK(d.usesReportIds);
    CHECK(d.topUsagePage == kSensorPage);
    CHECK(d.topUsage == kOtherCustom);
}

TEST(parser_groups_rotation_vector_into_one_field) {
    const auto d = parseReportDescriptor(sampleDescriptor());
    const auto* rot = findInput(d, kRotation);
    CHECK(rot != nullptr);
    if (!rot) return;
    CHECK(rot->field.usagePage == kSensorPage);
    CHECK(rot->field.reportCount == 3);
    CHECK(rot->field.bitSize == 16);
    CHECK(rot->bitOffset == 0);
    CHECK(rot->field.logicalMin == -32768);
    CHECK(rot->field.logicalMax == 32767);
    CHECK(rot->field.reportId == 1);
}

TEST(parser_places_reset_counter_after_rotation) {
    const auto d = parseReportDescriptor(sampleDescriptor());
    const auto* reset = findInput(d, kResetCounter);
    CHECK(reset != nullptr);
    if (!reset) return;
    CHECK(reset->field.bitSize == 8);
    CHECK(reset->bitOffset == 48);   // 3 x 16 bits of rotation precede it
    CHECK(reset->field.reportCount == 1);
}

TEST(parser_computes_report_buffer_length) {
    const auto d = parseReportDescriptor(sampleDescriptor());
    // Input report 1 payload: 48 + 8 = 56 bits = 7 bytes, +1 report-ID byte.
    CHECK(d.reportBufferBytes(ReportKind::input, 1) == 8);
}

TEST(parser_finds_feature_interval_field) {
    const auto d = parseReportDescriptor(sampleDescriptor());
    const ParsedField* interval = nullptr;
    for (const auto& f : d.fields)
        if (f.kind == ReportKind::feature && f.field.usage == kReportInterval) interval = &f;
    CHECK(interval != nullptr);
    if (!interval) return;
    CHECK(interval->bitOffset == 0);      // its own feature report, starts at 0
    CHECK(interval->field.bitSize == 16);
    CHECK(d.reportBufferBytes(ReportKind::feature, 1) == 3);   // 16 bits + report-ID byte
}

namespace {

// Report Interval in the shape the Android head tracker reference uses: a 6-bit
// logical 0..63 spread over a physical 10..100 ms. Linux used to write the
// physical target (10, meaning 10 ms) straight into this logical field, which the
// device reads as about 24 ms; the value has to go through the physical range.
std::vector<std::uint8_t> referenceIntervalDescriptor() {
    return {
        0x05, 0x20,              // Usage Page (Sensor)
        0x09, 0xE1,              // Usage (Other: Custom)
        0xA1, 0x01,              // Collection (Application)
          0x85, 0x01,            // Report ID 1
          0x0A, 0x0E, 0x03,      // Usage (Report Interval 0x030E)
          0x15, 0x00,            // Logical Min 0
          0x25, 0x3F,            // Logical Max 63
          0x35, 0x0A,            // Physical Min 10
          0x45, 0x64,            // Physical Max 100
          0x55, 0x0D,            // Unit Exponent -3 (milliseconds)
          0x75, 0x06,            // Report Size 6
          0x95, 0x01,            // Report Count 1
          0xB1, 0x02,            // Feature (Data,Var,Abs)
        0xC0,
    };
}

// Report descriptor read from a WH-1000XM5 (firmware 2.5.1) over Bluetooth.
const std::vector<std::uint8_t> kWh1000xm5Descriptor = {
    0x05, 0x20, 0x09, 0xE1, 0xA1, 0x01, 0x85, 0x02, 0x0A, 0x08, 0x03, 0x15,
    0x00, 0x25, 0x7F, 0x75, 0x08, 0x95, 0x17, 0xB1, 0x03, 0x0A, 0x02, 0x03,
    0x15, 0x80, 0x25, 0x7F, 0x75, 0x08, 0x95, 0x10, 0xB1, 0x03, 0x85, 0x01,
    0x0A, 0x16, 0x03, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x01, 0xA1,
    0x02, 0x0A, 0x40, 0x08, 0x0A, 0x41, 0x08, 0xB1, 0x00, 0xC0, 0x0A, 0x19,
    0x03, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x01, 0xA1, 0x02, 0x0A,
    0x55, 0x08, 0x0A, 0x51, 0x08, 0xB1, 0x00, 0xC0, 0x0A, 0x0E, 0x03, 0x15,
    0x00, 0x25, 0x3F, 0x35, 0x28, 0x45, 0x29, 0x75, 0x06, 0x95, 0x01, 0x66,
    0x01, 0x10, 0x55, 0x0D, 0xB1, 0x02, 0x0A, 0x44, 0x05, 0x16, 0x01, 0x80,
    0x26, 0xFF, 0x7F, 0x37, 0x60, 0x4F, 0x46, 0xED, 0x47, 0xA1, 0xB0, 0xB9,
    0x12, 0x55, 0x08, 0x75, 0x10, 0x95, 0x03, 0x81, 0x02, 0x0A, 0x45, 0x05,
    0x16, 0x01, 0x80, 0x26, 0xFF, 0x7F, 0x35, 0xE0, 0x45, 0x20, 0x55, 0x00,
    0x75, 0x10, 0x95, 0x03, 0x81, 0x02, 0x0A, 0x46, 0x05, 0x15, 0x00, 0x25,
    0x7F, 0x35, 0x00, 0x45, 0x00, 0x55, 0x00, 0x75, 0x08, 0x95, 0x01, 0x81,
    0x02, 0xC0,
};

const ParsedField* findIntervalField(const ParsedDescriptor& d) {
    for (const auto& f : d.fields)
        if (f.kind == ReportKind::feature && f.field.usagePage == kSensorPage && f.field.usage == kReportInterval) return &f;
    return nullptr;
}

} // namespace

TEST(interval_uses_the_physical_range_of_the_reference_field) {
    const auto d = parseReportDescriptor(referenceIntervalDescriptor());
    const auto* interval = findIntervalField(d);
    CHECK(interval != nullptr);
    if (!interval) return;
    CHECK(interval->field.physicalMin == 10);
    CHECK(interval->field.physicalMax == 100);
    CHECK(interval->field.unitExponent == -3);
    const auto choice = chooseReportInterval(interval->field);
    CHECK(choice.has_value());
    if (!choice) return;
    CHECK(choice->raw == 1);                  // not 10, which would mean ~24 ms
    CHECK(choice->seconds >= 0.010 && choice->seconds <= 0.020);
}

TEST(interval_stays_inside_the_wh1000xm5_range) {
    const auto d = parseReportDescriptor(kWh1000xm5Descriptor);
    const auto* interval = findIntervalField(d);
    CHECK(interval != nullptr);
    if (!interval) return;
    CHECK(interval->field.logicalMin == 0);
    CHECK(interval->field.logicalMax == 63);
    CHECK(interval->field.physicalMin == 40);
    CHECK(interval->field.physicalMax == 41);
    const auto choice = chooseReportInterval(interval->field);
    CHECK(choice.has_value());
    if (!choice) return;
    CHECK(choice->raw == 0);                  // 40 ms, the fastest this headset offers
    CHECK(choice->seconds >= 0.040 && choice->seconds <= 0.041);
}
