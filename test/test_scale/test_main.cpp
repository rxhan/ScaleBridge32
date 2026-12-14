// Unit tests for the BS44x parser and session merger (pio test -e native).
// Example byte strings are from keptenkurk/BS440, BS440.py lines 44-46 (MIT).
#include <string.h>
#include <unity.h>

#include "scale/bs44x.h"
#include "scale/session.h"

using namespace sb32;
using namespace sb32::bs44x;

static const uint8_t kPerson[] = {0x84, 0x53, 0x02, 0x80, 0x01, 0x34, 0xb6, 0xe0, 0x00, 0x00,
                                  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
static const uint8_t kWeight[] = {0x1d, 0x8c, 0x1e, 0x00, 0xfe, 0x6e, 0x0a, 0xa0, 0x56, 0x45,
                                  0x11, 0x00, 0xff, 0x02, 0x09, 0x00, 0x00, 0x00, 0x00};
static const uint8_t kBody[] = {0x6f, 0x6e, 0x0a, 0xa0, 0x56, 0x02, 0x44, 0x0a, 0xb8, 0xf0,
                                0x7f, 0xf2, 0x6b, 0xf1, 0x1e, 0xf0, 0x00, 0x00, 0x00};
static const uint32_t kSampleRaw = 0x56A00A6E;  // 2016-01-20 as Unix time
static const uint32_t kNow2016 = 1453400000;    // shortly after the sample
static const uint32_t kNow2026 = 1796083200;    // 2026-12-01T00:00:00Z

// Builds weight/body frames with arbitrary values.
static void makeWeight(uint8_t* d, uint8_t person, uint32_t raw, uint16_t w10g) {
    memset(d, 0, 19);
    d[0] = 0x1d;
    d[1] = w10g & 0xff;
    d[2] = w10g >> 8;
    d[5] = raw & 0xff;
    d[6] = (raw >> 8) & 0xff;
    d[7] = (raw >> 16) & 0xff;
    d[8] = raw >> 24;
    d[13] = person;
}
static void makeBody(uint8_t* d, uint8_t person, uint32_t raw, uint16_t fat, uint16_t water, uint16_t muscle,
                     uint16_t bone) {
    memset(d, 0, 19);
    d[0] = 0x6f;
    d[1] = raw & 0xff;
    d[2] = (raw >> 8) & 0xff;
    d[3] = (raw >> 16) & 0xff;
    d[4] = raw >> 24;
    d[5] = person;
    uint16_t v[4] = {fat, water, muscle, bone};
    for (int i = 0; i < 4; ++i) {
        uint16_t x = 0xF000 | v[i];
        d[8 + 2 * i] = x & 0xff;
        d[9 + 2 * i] = x >> 8;
    }
}

void setUp() {}
void tearDown() {}

// ---------------------------------------------------------------- parser
void test_parse_person_sample() {
    PersonRecord p;
    TEST_ASSERT_TRUE(parsePerson(kPerson, sizeof kPerson, p));
    TEST_ASSERT_EQUAL_UINT8(2, p.person);
    TEST_ASSERT_EQUAL_UINT8(1, p.gender);
    TEST_ASSERT_EQUAL_UINT8(52, p.age);
    TEST_ASSERT_EQUAL_UINT8(182, p.heightCm);
    TEST_ASSERT_EQUAL_UINT8(0, p.activity);
}

void test_parse_weight_sample() {
    WeightRecord w;
    TEST_ASSERT_TRUE(parseWeight(kWeight, sizeof kWeight, w));
    TEST_ASSERT_EQUAL_UINT16(7820, w.weight10g);
    TEST_ASSERT_EQUAL_HEX32(kSampleRaw, w.rawTime);
    TEST_ASSERT_EQUAL_UINT8(2, w.person);
}

void test_parse_body_sample() {
    BodyRecord b;
    TEST_ASSERT_TRUE(parseBody(kBody, sizeof kBody, b));
    TEST_ASSERT_EQUAL_HEX32(kSampleRaw, b.rawTime);
    TEST_ASSERT_EQUAL_UINT8(2, b.person);
    TEST_ASSERT_EQUAL_UINT16(2628, b.kcal);
    TEST_ASSERT_EQUAL_UINT16(184, b.fatPermille);
    TEST_ASSERT_EQUAL_UINT16(639, b.waterPermille);
    TEST_ASSERT_EQUAL_UINT16(363, b.musclePermille);
    TEST_ASSERT_EQUAL_UINT16(30, b.bone100g);
}

void test_parse_rejects_bad_input() {
    PersonRecord p;
    WeightRecord w;
    BodyRecord b;
    TEST_ASSERT_FALSE(parsePerson(kPerson, 8, p));
    TEST_ASSERT_FALSE(parseWeight(kWeight, 13, w));
    TEST_ASSERT_FALSE(parseBody(kBody, 15, b));
    TEST_ASSERT_FALSE(parseWeight(kBody, sizeof kBody, w));    // wrong marker
    TEST_ASSERT_FALSE(parseBody(kWeight, sizeof kWeight, b));  // wrong marker
    TEST_ASSERT_FALSE(parseWeight(nullptr, 20, w));
    uint8_t d[19];
    makeWeight(d, 9, kSampleRaw, 7000);  // person out of range
    TEST_ASSERT_FALSE(parseWeight(d, sizeof d, w));
    makeWeight(d, 0, kSampleRaw, 7000);
    TEST_ASSERT_FALSE(parseWeight(d, sizeof d, w));
    makeWeight(d, 1, kSampleRaw, 0);  // zero weight
    TEST_ASSERT_FALSE(parseWeight(d, sizeof d, w));
}

void test_body_missing_values() {
    uint8_t d[19];
    makeBody(d, 1, kSampleRaw, 0, 0x0FFF, 0, 0x0FFF);
    BodyRecord b;
    TEST_ASSERT_TRUE(parseBody(d, sizeof d, b));
    TEST_ASSERT_EQUAL_UINT16(0, b.fatPermille);
    TEST_ASSERT_EQUAL_UINT16(0, b.waterPermille);
    TEST_ASSERT_EQUAL_UINT16(0, b.musclePermille);
    TEST_ASSERT_EQUAL_UINT16(0, b.bone100g);
}

// ---------------------------------------------------------------- time sync / epoch
void test_time_sync_unix() {
    uint8_t c[5];
    TEST_ASSERT_EQUAL(5, buildTimeSync(0x56A00A6E, Epoch::Unix, c));
    const uint8_t exp[] = {0x02, 0x6e, 0x0a, 0xa0, 0x56};
    TEST_ASSERT_EQUAL_HEX8_ARRAY(exp, c, 5);
}

void test_time_sync_2010() {
    uint8_t c[5];
    TEST_ASSERT_EQUAL(5, buildTimeSync(kEpoch2010Offset + 0x01020304, Epoch::Y2010, c));
    const uint8_t exp[] = {0x02, 0x04, 0x03, 0x02, 0x01};
    TEST_ASSERT_EQUAL_HEX8_ARRAY(exp, c, 5);
    TEST_ASSERT_EQUAL(0, buildTimeSync(kNow2026, Epoch::Auto, c));
}

void test_detect_epoch() {
    TEST_ASSERT_EQUAL(Epoch::Unix, detectEpoch(kSampleRaw, kNow2016));
    TEST_ASSERT_EQUAL(Epoch::Unix, detectEpoch(kSampleRaw, 0));    // no clock yet
    uint32_t raw2010 = kNow2026 - 86400 * 200 - kEpoch2010Offset;  // 200 days old record
    TEST_ASSERT_EQUAL(Epoch::Y2010, detectEpoch(raw2010, kNow2026));
    TEST_ASSERT_EQUAL(Epoch::Y2010, detectEpoch(raw2010, 0));
    TEST_ASSERT_EQUAL(Epoch::Auto, detectEpoch(0, kNow2026));
    TEST_ASSERT_EQUAL(Epoch::Auto, detectEpoch(0xFFFFFFFF, kNow2026));
    // record from the future (clock wrongly synced) is not plausible
    TEST_ASSERT_EQUAL(Epoch::Auto, detectEpoch(kNow2026 + 86400 * 30, kNow2026));
}

void test_to_unix() {
    TEST_ASSERT_EQUAL_UINT32(123, toUnix(123, Epoch::Unix));
    TEST_ASSERT_EQUAL_UINT32(kEpoch2010Offset + 5, toUnix(5, Epoch::Y2010));
    TEST_ASSERT_EQUAL_UINT32(0, toUnix(5, Epoch::Auto));
    TEST_ASSERT_EQUAL_UINT32(0, toUnix(0xFFFFFFF0, Epoch::Y2010));  // overflow
}

void test_epoch_from_name() {
    TEST_ASSERT_EQUAL(Epoch::Y2010, epochFromName("0202B6332211CCBBAA"));
    TEST_ASSERT_EQUAL(Epoch::Y2010, epochFromName("013197abcdef"));
    TEST_ASSERT_EQUAL(Epoch::Unix, epochFromName("0203B1234"));
    TEST_ASSERT_EQUAL(Epoch::Auto, epochFromName("Something"));
    TEST_ASSERT_EQUAL(Epoch::Auto, epochFromName(nullptr));
    TEST_ASSERT_TRUE(nameLooksLikeBs44x("0202b6aabb"));
    TEST_ASSERT_FALSE(nameLooksLikeBs44x("MI_SCALE"));
}

// ---------------------------------------------------------------- session
static uint32_t gLast[kMaxPersons + 1];

void test_session_merges_sample() {
    ScaleSession s;
    s.reset(Epoch::Auto, kNow2016);
    TEST_ASSERT_TRUE(s.onPerson(kPerson, sizeof kPerson));
    TEST_ASSERT_TRUE(s.onWeight(kWeight, sizeof kWeight));
    TEST_ASSERT_TRUE(s.onBody(kBody, sizeof kBody));
    TEST_ASSERT_EQUAL(Epoch::Unix, s.epoch());
    TEST_ASSERT_FALSE(s.epochCorrected());
    memset(gLast, 0, sizeof gLast);
    Measurement m[4];
    TEST_ASSERT_EQUAL(1, s.merge(gLast, 0, m, 4));
    TEST_ASSERT_EQUAL_UINT32(kSampleRaw, m[0].timestamp);
    TEST_ASSERT_EQUAL_UINT8(2, m[0].person);
    TEST_ASSERT_EQUAL_UINT16(7820, m[0].weight10g);
    TEST_ASSERT_EQUAL_UINT16(184, m[0].fatPermille);
    TEST_ASSERT_EQUAL_UINT16(639, m[0].waterPermille);
    TEST_ASSERT_EQUAL_UINT16(363, m[0].musclePermille);
    TEST_ASSERT_EQUAL_UINT16(30, m[0].bone100g);
    TEST_ASSERT_EQUAL_UINT16(2628, m[0].kcal);
    TEST_ASSERT_NOT_NULL(s.person(2));
    TEST_ASSERT_NULL(s.person(1));
}

void test_session_duplicates_and_filters() {
    ScaleSession s;
    s.reset(Epoch::Y2010, kNow2026);
    uint8_t d[19];
    const uint32_t day = 86400;
    uint32_t t1 = kNow2026 - 3 * day - kEpoch2010Offset;
    uint32_t t2 = kNow2026 - 2 * day - kEpoch2010Offset;
    uint32_t t3 = kNow2026 - 1 * day - kEpoch2010Offset;
    makeWeight(d, 1, t3, 8000);
    TEST_ASSERT_TRUE(s.onWeight(d, 19));
    makeWeight(d, 1, t1, 8100);
    TEST_ASSERT_TRUE(s.onWeight(d, 19));
    makeWeight(d, 1, t2, 8050);
    TEST_ASSERT_TRUE(s.onWeight(d, 19));
    makeWeight(d, 1, t2, 8050);
    TEST_ASSERT_FALSE(s.onWeight(d, 19));  // duplicate
    makeWeight(d, 3, t2, 6000);
    TEST_ASSERT_TRUE(s.onWeight(d, 19));  // other person, same time
    makeBody(d, 1, t2, 200, 550, 400, 32);
    TEST_ASSERT_TRUE(s.onBody(d, 19));
    makeBody(d, 1, t3 + 1, 200, 550, 400, 32);
    TEST_ASSERT_TRUE(s.onBody(d, 19));  // orphan
    TEST_ASSERT_EQUAL(1, s.duplicateCount());
    TEST_ASSERT_EQUAL(Epoch::Y2010, s.epoch());

    memset(gLast, 0, sizeof gLast);
    gLast[1] = kNow2026 - 3 * day;  // t1 already uploaded
    Measurement m[8];
    size_t n = s.merge(gLast, 0, m, 8);
    TEST_ASSERT_EQUAL(3, n);
    // sorted by time: p1@t2, p3@t2, p1@t3 (p1/p3 at t2 keep insertion order)
    TEST_ASSERT_EQUAL_UINT32(kNow2026 - 2 * day, m[0].timestamp);
    TEST_ASSERT_EQUAL_UINT32(kNow2026 - 2 * day, m[1].timestamp);
    TEST_ASSERT_EQUAL_UINT32(kNow2026 - 1 * day, m[2].timestamp);
    TEST_ASSERT_EQUAL_UINT8(1, m[0].person);
    TEST_ASSERT_EQUAL_UINT16(200, m[0].fatPermille);
    TEST_ASSERT_EQUAL_UINT8(3, m[1].person);
    TEST_ASSERT_FALSE(m[1].hasFat());  // no body record for person 3
    TEST_ASSERT_FALSE(m[2].hasFat());  // body timestamp did not match

    // minTime (backfill limit) drops older records
    memset(gLast, 0, sizeof gLast);
    n = s.merge(gLast, kNow2026 - day - 60, m, 8);
    TEST_ASSERT_EQUAL(1, n);
}

void test_session_epoch_correction() {
    ScaleSession s;
    s.reset(Epoch::Y2010, kNow2016);  // configured wrongly
    TEST_ASSERT_TRUE(s.onWeight(kWeight, sizeof kWeight));
    TEST_ASSERT_EQUAL(Epoch::Unix, s.epoch());
    TEST_ASSERT_TRUE(s.epochCorrected());
}

void test_session_implausible_time_dropped() {
    ScaleSession s;
    s.reset(Epoch::Unix, kNow2026);
    uint8_t d[19];
    makeWeight(d, 1, 12345, 8000);  // 1970
    TEST_ASSERT_TRUE(s.onWeight(d, 19));
    memset(gLast, 0, sizeof gLast);
    Measurement m[2];
    TEST_ASSERT_EQUAL(0, s.merge(gLast, 0, m, 2));
}

void test_session_capacity_keeps_newest() {
    ScaleSession s;
    s.reset(Epoch::Unix, kNow2026);
    uint8_t d[19];
    for (uint32_t i = 0; i < ScaleSession::kCapacity + 10; ++i) {
        makeWeight(d, 1, kNow2026 - 86400 * 100 + i * 3600, 8000);
        s.onWeight(d, 19);
    }
    TEST_ASSERT_EQUAL(ScaleSession::kCapacity, s.weightCount());
    memset(gLast, 0, sizeof gLast);
    static Measurement m[ScaleSession::kCapacity];
    size_t n = s.merge(gLast, 0, m, ScaleSession::kCapacity);
    TEST_ASSERT_EQUAL(ScaleSession::kCapacity, n);
    TEST_ASSERT_EQUAL_UINT32(kNow2026 - 86400 * 100 + 10 * 3600, m[0].timestamp);
}

void test_sanitize_body() {
    Measurement m{};
    m.weight10g = 8000;
    m.fatPermille = 5;  // 0.5 % implausible
    m.waterPermille = 550;
    m.musclePermille = 900;  // 90 % implausible
    m.bone100g = 32;
    sanitizeBody(m);
    TEST_ASSERT_EQUAL_UINT16(0, m.fatPermille);
    TEST_ASSERT_EQUAL_UINT16(550, m.waterPermille);
    TEST_ASSERT_EQUAL_UINT16(0, m.musclePermille);
    TEST_ASSERT_EQUAL_UINT16(32, m.bone100g);
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_parse_person_sample);
    RUN_TEST(test_parse_weight_sample);
    RUN_TEST(test_parse_body_sample);
    RUN_TEST(test_parse_rejects_bad_input);
    RUN_TEST(test_body_missing_values);
    RUN_TEST(test_time_sync_unix);
    RUN_TEST(test_time_sync_2010);
    RUN_TEST(test_detect_epoch);
    RUN_TEST(test_to_unix);
    RUN_TEST(test_epoch_from_name);
    RUN_TEST(test_session_merges_sample);
    RUN_TEST(test_session_duplicates_and_filters);
    RUN_TEST(test_session_epoch_correction);
    RUN_TEST(test_session_implausible_time_dropped);
    RUN_TEST(test_session_capacity_keeps_newest);
    RUN_TEST(test_sanitize_body);
    return UNITY_END();
}
