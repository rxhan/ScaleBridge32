// Unit tests for the Runalyze JSON payload (pio test -e native).
#include <string.h>
#include <unity.h>

#include "runalyze/payload.h"

using namespace sb32;
using namespace sb32::runalyze;

void setUp() {}
void tearDown() {}

void test_iso_format() {
    char b[21];
    formatIsoUtc(0, b);
    TEST_ASSERT_EQUAL_STRING("1970-01-01T00:00:00Z", b);
    formatIsoUtc(1453329006, b);
    TEST_ASSERT_EQUAL_STRING("2016-01-20T22:30:06Z", b);
    formatIsoUtc(1709164800, b);  // leap day
    TEST_ASSERT_EQUAL_STRING("2024-02-29T00:00:00Z", b);
    formatIsoUtc(1798761599, b);
    TEST_ASSERT_EQUAL_STRING("2026-12-31T23:59:59Z", b);
    formatIsoUtc(0xFFFFFFFF, b);
    TEST_ASSERT_EQUAL_STRING("2106-02-07T06:28:15Z", b);
}

void test_iso_offset() {
    char b[26];
    formatIsoOffset(1797318638, 3600, b);  // 2026-12-15 07:10:38 UTC, CET
    TEST_ASSERT_EQUAL_STRING("2026-12-15T08:10:38+01:00", b);
    formatIsoOffset(1782000000, 7200, b);  // summer time
    TEST_ASSERT_EQUAL_STRING("2026-06-21T02:00:00+02:00", b);
    formatIsoOffset(1797318638, -16200, b);  // -04:30, crosses the day backwards
    TEST_ASSERT_EQUAL_STRING("2026-12-15T02:40:38-04:30", b);
    formatIsoOffset(1797318638, 0, b);
    TEST_ASSERT_EQUAL_STRING("2026-12-15T07:10:38Z", b);
    TEST_ASSERT_EQUAL_INT32(3600, utcOffsetFrom(1797318638, 2026, 12, 15, 8, 10, 38));
    TEST_ASSERT_EQUAL_INT32(-16200, utcOffsetFrom(1797318638, 2026, 12, 15, 2, 40, 38));
    TEST_ASSERT_EQUAL_INT32(19800, utcOffsetFrom(1797318638, 2026, 12, 15, 12, 40, 38));  // +05:30
    TEST_ASSERT_EQUAL_INT32(-3600, utcOffsetFrom(1797292800, 2026, 12, 14, 23, 0, 0));    // over midnight
    Measurement m{};
    m.timestamp = 1797318638;
    m.weight10g = 9740;
    char out[128];
    TEST_ASSERT_TRUE(buildBodyCompositionJson(m, out, sizeof out, 3600) > 0);
    TEST_ASSERT_EQUAL_STRING("{\"date_time\":\"2026-12-15T08:10:38+01:00\",\"weight\":97.40}", out);
}

void test_full_payload() {
    Measurement m{};
    m.timestamp = 1453329006;
    m.person = 2;
    m.weight10g = 7820;
    m.fatPermille = 184;
    m.waterPermille = 639;
    m.musclePermille = 363;
    m.bone100g = 30;  // 3.0 kg -> 3.836 % -> 3.8
    char b[256];
    size_t n = buildBodyCompositionJson(m, b, sizeof b);
    TEST_ASSERT_EQUAL_STRING(
        "{\"date_time\":\"2016-01-20T22:30:06Z\",\"weight\":78.20,\"fat_percentage\":18.4,"
        "\"water_percentage\":63.9,\"muscle_percentage\":36.3,\"bone_percentage\":3.8}",
        b);
    TEST_ASSERT_EQUAL(strlen(b), n);
}

void test_weight_only_payload() {
    Measurement m{};
    m.timestamp = 1709164800;
    m.weight10g = 10005;
    char b[128];
    buildBodyCompositionJson(m, b, sizeof b);
    TEST_ASSERT_EQUAL_STRING("{\"date_time\":\"2024-02-29T00:00:00Z\",\"weight\":100.05}", b);
}

void test_bone_rounding() {
    Measurement m{};
    m.timestamp = 0;
    m.weight10g = 8000;  // 80 kg
    m.bone100g = 33;     // 3.3 kg -> 4.125 % -> 4.1
    char b[128];
    buildBodyCompositionJson(m, b, sizeof b);
    TEST_ASSERT_NOT_NULL(strstr(b, "\"bone_percentage\":4.1}"));
    m.bone100g = 35;  // 3.5 kg -> 4.375 % -> 4.4
    buildBodyCompositionJson(m, b, sizeof b);
    TEST_ASSERT_NOT_NULL(strstr(b, "\"bone_percentage\":4.4}"));
}

void test_buffer_too_small() {
    Measurement m{};
    m.weight10g = 8000;
    char b[20];
    TEST_ASSERT_EQUAL(0, buildBodyCompositionJson(m, b, sizeof b));
}

void test_blood_pressure() {
    Measurement m{};
    m.kind = Kind::BloodPressure;
    m.timestamp = 1797318638;
    m.systolic = 128;
    m.diastolic = 82;
    m.pulse = 64;
    char b[128];
    TEST_ASSERT_GREATER_THAN(0, buildBloodPressureJson(m, b, sizeof b, 3600));
    TEST_ASSERT_EQUAL_STRING(
        "{\"date_time\":\"2026-12-15T08:10:38+01:00\",\"systolic\":128,\"diastolic\":82,\"heart_rate\":64}", b);
    m.pulse = 0;
    buildBloodPressureJson(m, b, sizeof b, 3600);
    TEST_ASSERT_NULL(strstr(b, "heart_rate"));
    TEST_ASSERT_EQUAL(0, buildBloodPressureJson(m, b, 30));
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_iso_format);
    RUN_TEST(test_iso_offset);
    RUN_TEST(test_full_payload);
    RUN_TEST(test_weight_only_payload);
    RUN_TEST(test_bone_rounding);
    RUN_TEST(test_buffer_too_small);
    RUN_TEST(test_blood_pressure);
    return UNITY_END();
}
