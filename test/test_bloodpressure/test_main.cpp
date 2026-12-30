// Unit tests for the blood pressure profile (pio test -e native). The raw frames are captures of a
// BW 360 connect published in github.com/bkbilly/medisanabp_ble pull request 12.
#include <string.h>
#include <unity.h>

#include "scale/bloodpressure.h"

using namespace sb32;
using namespace sb32::bp;

void setUp() {}
void tearDown() {}

namespace {

const uint8_t kUser1[] = {0x1e, 0x92, 0x00, 0x58, 0x00, 0x6b, 0x00, 0xea, 0x07, 0x01,
                          0x08, 0x0d, 0x2a, 0x28, 0x4b, 0x00, 0x00, 0x00, 0x00};
const uint8_t kUser2Irregular[] = {0x1e, 0x80, 0x00, 0x5d, 0x00, 0x68, 0x00, 0xea, 0x07, 0x02,
                                   0x18, 0x13, 0x20, 0x1a, 0x3d, 0x00, 0x01, 0x04, 0x00};

constexpr uint32_t kDstStart = 1774746000;  // 2026-03-29 01:00 UTC
constexpr uint32_t kDstEnd = 1792890000;    // 2026-10-25 01:00 UTC
int32_t berlin(uint32_t t) {
    return t >= kDstStart && t < kDstEnd ? 7200 : 3600;
}

const uint8_t kPersons[2] = {1, 2};
Session s;
Measurement out[Session::kCapacity];

// record with a given wall time
void feed(uint32_t wall, uint8_t user, uint8_t sys = 120) {
    uint8_t f[19];
    memcpy(f, kUser1, sizeof f);
    uint8_t ct[10];
    buildCurrentTime(wall, ct);
    f[1] = sys;
    memcpy(f + 7, ct, 7);
    f[16] = user;
    TEST_ASSERT_TRUE(s.onRecord(f, sizeof f));
}

}  // namespace

void test_parse_captures() {
    Record r;
    TEST_ASSERT_TRUE(parseMeasurement(kUser1, sizeof kUser1, r));
    TEST_ASSERT_EQUAL(146, r.systolic);
    TEST_ASSERT_EQUAL(88, r.diastolic);
    TEST_ASSERT_EQUAL(75, r.pulse);
    TEST_ASSERT_EQUAL(1, r.user);
    TEST_ASSERT_EQUAL_UINT32(1767879760, r.wall);  // 2026-01-08 13:42:40
    TEST_ASSERT_TRUE(parseMeasurement(kUser2Irregular, sizeof kUser2Irregular, r));
    TEST_ASSERT_EQUAL(128, r.systolic);
    TEST_ASSERT_EQUAL(93, r.diastolic);
    TEST_ASSERT_EQUAL(61, r.pulse);
    TEST_ASSERT_EQUAL(2, r.user);
    TEST_ASSERT_EQUAL_HEX16(0x0004, r.status);
}

void test_parse_rejects() {
    Record r;
    TEST_ASSERT_FALSE(parseMeasurement(kUser1, sizeof kUser1 - 1, r));  // truncated
    TEST_ASSERT_FALSE(parseMeasurement(kUser1, 0, r));
    uint8_t f[19];
    memcpy(f, kUser1, sizeof f);
    f[1] = 0xFF;
    f[2] = 0x07;  // NaN = measurement failed
    TEST_ASSERT_FALSE(parseMeasurement(f, sizeof f, r));
    memcpy(f, kUser1, sizeof f);
    f[9] = 13;  // month
    TEST_ASSERT_TRUE(parseMeasurement(f, sizeof f, r));
    TEST_ASSERT_EQUAL_UINT32(0, r.wall);
}

void test_kpa_and_exponent() {
    // 16.0 / 10.7 kPa with exponent -1, no optional fields
    const uint8_t f[] = {0x01, 0xA0, 0xF0, 0x6B, 0xF0, 0x00, 0x00};
    Record r;
    TEST_ASSERT_TRUE(parseMeasurement(f, sizeof f, r));
    TEST_ASSERT_EQUAL(120, r.systolic);
    TEST_ASSERT_EQUAL(80, r.diastolic);
    TEST_ASSERT_EQUAL(0, r.pulse);
}

void test_current_time() {
    uint8_t b[10];
    buildCurrentTime(1767879760, b);
    const uint8_t want[] = {0xea, 0x07, 0x01, 0x08, 0x0d, 0x2a, 0x28, 4, 0, 1};  // a Thursday
    TEST_ASSERT_EQUAL_HEX8_ARRAY(want, b, 10);
    TEST_ASSERT_EQUAL_UINT32(1767879760, parseDateTime(b, sizeof b));
    const uint8_t feb30[] = {0xea, 0x07, 2, 30, 0, 0, 0};
    TEST_ASSERT_EQUAL_UINT32(0, parseDateTime(feb30, sizeof feb30));
}

void test_wall_to_unix_dst() {
    TEST_ASSERT_EQUAL_UINT32(kDstStart - 60, wallToUnix(kDstStart - 60 + 3600, berlin));
    TEST_ASSERT_EQUAL_UINT32(kDstStart + 60, wallToUnix(kDstStart + 60 + 7200, berlin));
    TEST_ASSERT_EQUAL_UINT32(kDstEnd - 7200, wallToUnix(kDstEnd - 7200 + 7200, berlin));
    TEST_ASSERT_EQUAL_UINT32(kDstEnd + 7200, wallToUnix(kDstEnd + 7200 + 3600, berlin));
}

void test_correct_clock() {
    const uint32_t now = 1798000000;
    uint32_t last[9] = {0};
    last[2] = now - 4000;
    s.reset();
    s.setClock(now + 3600 + 2, now);
    feed(now + 3600 - 60, 0, 130);
    feed(now + 3600 - 5000, 1, 140);  // already known for person 2
    feed(now + 3600 - 300, 1, 141);
    TEST_ASSERT_EQUAL(2, s.merge(kPersons, last, berlin, out, Session::kCapacity));
    TEST_ASSERT_EQUAL_UINT32(now - 300, out[0].timestamp);  // sorted across users
    TEST_ASSERT_EQUAL(2, out[0].person);
    TEST_ASSERT_EQUAL(141, out[0].systolic);
    TEST_ASSERT_TRUE(out[0].isBp());
    TEST_ASSERT_EQUAL_UINT32(now - 60, out[1].timestamp);
    TEST_ASSERT_EQUAL(1, out[1].person);
}

void test_wrong_clock_uses_age() {
    const uint32_t now = 1798000000, dev = 1768993587;  // the monitor believes it is January
    uint32_t last[9] = {0};
    s.reset();
    s.setClock(dev, now);
    feed(dev - 86400, 0);
    feed(dev - 30, 0);
    feed(1797900000 + 3600, 0);  // taken before the battery change with a correct clock
    TEST_ASSERT_EQUAL(3, s.merge(kPersons, last, berlin, out, Session::kCapacity));
    TEST_ASSERT_EQUAL_UINT32(1797900000, out[0].timestamp);
    TEST_ASSERT_EQUAL_UINT32(now - 86400, out[1].timestamp);
    TEST_ASSERT_EQUAL_UINT32(now - 30, out[2].timestamp);
}

void test_clock_one_hour_off_after_dst() {
    // monitor still on summer time, record from before the change
    const uint32_t now = kDstEnd + 40000;
    uint32_t last[9] = {0};
    s.reset();
    s.setClock(now + 7200, now);
    feed(kDstEnd - 10000 + 7200, 0);
    TEST_ASSERT_EQUAL(1, s.merge(kPersons, last, berlin, out, Session::kCapacity));
    TEST_ASSERT_EQUAL_UINT32(kDstEnd - 10000, out[0].timestamp);
}

void test_ignored_user_future_and_duplicates() {
    const uint32_t now = 1798000000;
    uint32_t last[9] = {0};
    const uint8_t only1[2] = {1, 0};
    s.reset();
    s.setClock(now + 3600, now);
    feed(now + 3600 - 10, 1);
    feed(now + 3600 + 90000, 0);
    TEST_ASSERT_EQUAL(0, s.merge(only1, last, berlin, out, Session::kCapacity));
    TEST_ASSERT_EQUAL(1, s.undated());
    TEST_ASSERT_TRUE(s.onRecord(kUser1, sizeof kUser1));
    TEST_ASSERT_FALSE(s.onRecord(kUser1, sizeof kUser1));
    TEST_ASSERT_EQUAL(1, s.duplicates());
    // a resent record a few seconds off after a clock correction is not a new reading
    last[1] = now - 15;
    s.reset();
    s.setClock(now + 3600, now);
    feed(now + 3600 - 10, 0);
    TEST_ASSERT_EQUAL(0, s.merge(only1, last, berlin, out, Session::kCapacity));
}

void test_overflow_keeps_newest() {
    const uint32_t now = 1798000000;
    uint32_t last[9] = {0};
    s.reset();
    s.setClock(now + 3600, now);
    for (uint32_t i = 0; i < Session::kCapacity + 20; ++i) feed(now + 3600 - 100000 + i * 60, 0);
    TEST_ASSERT_EQUAL(Session::kCapacity, s.count());
    TEST_ASSERT_EQUAL(10, s.merge(kPersons, last, berlin, out, 10));
    TEST_ASSERT_EQUAL_UINT32(now - 100000 + (Session::kCapacity + 19) * 60, out[9].timestamp);
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_parse_captures);
    RUN_TEST(test_parse_rejects);
    RUN_TEST(test_kpa_and_exponent);
    RUN_TEST(test_current_time);
    RUN_TEST(test_wall_to_unix_dst);
    RUN_TEST(test_correct_clock);
    RUN_TEST(test_wrong_clock_uses_age);
    RUN_TEST(test_clock_one_hour_off_after_dst);
    RUN_TEST(test_ignored_user_future_and_duplicates);
    RUN_TEST(test_overflow_keeps_newest);
    return UNITY_END();
}
