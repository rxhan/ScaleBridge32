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
    m.bone100g = 35;     // 3.5 kg -> 4.375 % -> 4.4
    buildBodyCompositionJson(m, b, sizeof b);
    TEST_ASSERT_NOT_NULL(strstr(b, "\"bone_percentage\":4.4}"));
}

void test_buffer_too_small() {
    Measurement m{};
    m.weight10g = 8000;
    char b[20];
    TEST_ASSERT_EQUAL(0, buildBodyCompositionJson(m, b, sizeof b));
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_iso_format);
    RUN_TEST(test_full_payload);
    RUN_TEST(test_weight_only_payload);
    RUN_TEST(test_bone_rounding);
    RUN_TEST(test_buffer_too_small);
    return UNITY_END();
}
