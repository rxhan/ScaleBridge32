#include <string.h>
#include <unity.h>

#include "update/autoplan.h"
#include "update/manifest.h"

using namespace sb32::update;

void setUp() {}
void tearDown() {}

static int cmp(const char* a, const char* b) {
    Version va, vb;
    TEST_ASSERT_TRUE(parseVersion(a, va));
    TEST_ASSERT_TRUE(parseVersion(b, vb));
    return compareVersions(va, vb);
}

void test_parse_versions() {
    Version v;
    TEST_ASSERT_TRUE(parseVersion("v1.2.3", v));
    TEST_ASSERT_EQUAL(1, v.major);
    TEST_ASSERT_EQUAL(2, v.minor);
    TEST_ASSERT_EQUAL(3, v.patch);
    TEST_ASSERT_EQUAL_STRING("", v.pre);
    TEST_ASSERT_TRUE(parseVersion("0.2.0-rc.1+abc", v));
    TEST_ASSERT_EQUAL_STRING("rc.1", v.pre);
    TEST_ASSERT_FALSE(parseVersion("1.2", v));
    TEST_ASSERT_FALSE(parseVersion("x1.2.3", v));
    TEST_ASSERT_FALSE(parseVersion("1.2.3-", v));
    TEST_ASSERT_FALSE(parseVersion(nullptr, v));
}

void test_compare_versions() {
    TEST_ASSERT_TRUE(cmp("0.1.0", "0.2.0") < 0);
    TEST_ASSERT_TRUE(cmp("0.10.0", "0.9.9") > 0);  // numeric, not lexical
    TEST_ASSERT_TRUE(cmp("1.0.0", "1.0.0") == 0);
    TEST_ASSERT_TRUE(cmp("1.0.0-rc.1", "1.0.0") < 0);
    TEST_ASSERT_TRUE(cmp("1.0.0-rc.2", "1.0.0-rc.1") > 0);
    TEST_ASSERT_TRUE(cmp("v2.0.0", "1.99.99") > 0);
}

static const char* kManifest =
    "{\"name\":\"ScaleBridge32\",\"version\":\"0.2.0\",\"published\":\"2027-01-10T12:00:00Z\","
    "\"notes\":\"https://github.com/o/r/releases/tag/v0.2.0\",\"builds\":{"
    "\"esp32c3\":{\"url\":\"https://github.com/o/r/releases/download/v0.2.0/scalebridge32-0.2.0-esp32c3.bin\","
    "\"size\":1763168,\"sha256\":\"00112233445566778899aabbccddeeff00112233445566778899AABBCCDDEEFF\"},"
    "\"esp32\":{\"url\":\"http://example.org/x.bin\",\"size\":1000000,"
    "\"sha256\":\"00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff\"}}}";

void test_manifest_ok() {
    Manifest m;
    char err[64] = "";
    TEST_ASSERT_TRUE(parseManifest(kManifest, strlen(kManifest), "esp32c3", m, err, sizeof err));
    TEST_ASSERT_EQUAL_STRING("0.2.0", m.version);
    TEST_ASSERT_EQUAL_UINT32(1763168, m.build.size);
    TEST_ASSERT_EQUAL_HEX8(0x00, m.build.sha256[0]);
    TEST_ASSERT_EQUAL_HEX8(0xff, m.build.sha256[31]);
    TEST_ASSERT_EQUAL_STRING("https://github.com/o/r/releases/tag/v0.2.0", m.notesUrl);
}

void test_manifest_errors() {
    Manifest m;
    char err[64];
    TEST_ASSERT_FALSE(parseManifest(kManifest, strlen(kManifest), "esp32s3", m, err, sizeof err));
    TEST_ASSERT_EQUAL_STRING("release has no build for this chip", err);
    TEST_ASSERT_FALSE(parseManifest(kManifest, strlen(kManifest), "esp32", m, err, sizeof err));  // plain http
    TEST_ASSERT_EQUAL_STRING("build URL missing or not https", err);
    TEST_ASSERT_TRUE(parseManifest(kManifest, strlen(kManifest), "esp32", m, err, sizeof err, true));
    const char* bad = "{\"version\":\"latest\"}";
    TEST_ASSERT_FALSE(parseManifest(bad, strlen(bad), "esp32c3", m, err, sizeof err));
    TEST_ASSERT_FALSE(parseManifest("<html>", 6, "esp32c3", m, err, sizeof err));
    TEST_ASSERT_EQUAL_STRING("manifest is not valid JSON", err);
}

static struct tm at(int h, int m, int s = 0, int yday = 100) {
    struct tm t = {};
    t.tm_year = 126;
    t.tm_yday = yday;
    t.tm_hour = h;
    t.tm_min = m;
    t.tm_sec = s;
    return t;
}

void test_auto_window() {
    TEST_ASSERT_FALSE(inAutoWindow(at(1, 59, 59)));
    TEST_ASSERT_TRUE(inAutoWindow(at(2, 0)));
    TEST_ASSERT_TRUE(inAutoWindow(at(4, 59, 59)));
    TEST_ASSERT_FALSE(inAutoWindow(at(5, 0)));
    // the wake-up lands just inside the window, from any time of the day
    TEST_ASSERT_EQUAL_UINT32(61, secondsToAutoWindow(at(1, 59, 59)));
    TEST_ASSERT_EQUAL_UINT32(24 * 3600 + 60, secondsToAutoWindow(at(2, 0)));
    TEST_ASSERT_EQUAL_UINT32(17 * 3600 + 60, secondsToAutoWindow(at(9, 0)));
    for (int min = 0; min < 24 * 60; ++min) {
        uint32_t end = min * 60 + secondsToAutoWindow(at(min / 60, min % 60));
        TEST_ASSERT_EQUAL_UINT32(2 * 3600 + 60, end % (24 * 3600));
    }
    TEST_ASSERT_TRUE(nightId(at(2, 0)) == nightId(at(4, 59)));
    TEST_ASSERT_TRUE(nightId(at(2, 0, 0, 0)) != 0);
    TEST_ASSERT_TRUE(nightId(at(2, 0, 0, 100)) != nightId(at(2, 0, 0, 101)));
}

void test_auto_wanted() {
    TEST_ASSERT_TRUE(wantsAutoInstall("0.2.1", "0.2.0", ""));
    TEST_ASSERT_TRUE(wantsAutoInstall("0.2.2", "0.2.0", "0.2.1"));
    TEST_ASSERT_FALSE(wantsAutoInstall("0.2.1", "0.2.0", "0.2.1"));  // was rolled back
    TEST_ASSERT_FALSE(wantsAutoInstall("0.2.1", "0.2.1", ""));       // already running
    TEST_ASSERT_FALSE(wantsAutoInstall("0.2.0", "0.2.1", ""));
    TEST_ASSERT_FALSE(wantsAutoInstall("", "0.2.0", ""));
    TEST_ASSERT_FALSE(wantsAutoInstall("garbage", "0.2.0", ""));
}

int main() {
    UNITY_BEGIN();
    RUN_TEST(test_parse_versions);
    RUN_TEST(test_compare_versions);
    RUN_TEST(test_manifest_ok);
    RUN_TEST(test_manifest_errors);
    RUN_TEST(test_auto_window);
    RUN_TEST(test_auto_wanted);
    return UNITY_END();
}
