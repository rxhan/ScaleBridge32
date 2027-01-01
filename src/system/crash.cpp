#include "system/crash.h"

#include <Arduino.h>
#include <Preferences.h>
#include <esp_app_desc.h>
#include <esp_core_dump.h>
#include <esp_partition.h>
#include <esp_system.h>
#include <string.h>

#include "net/net.h"
#include "system/log.h"
#include "system/sysinfo.h"
#include "system/version.h"

namespace sb32::crash {
namespace {

const char* TAG = "crash";
const char* NS = "sb32crash";

// What the dump itself does not contain. `id` ties it to one dump (its checksum).
struct Record {
    uint32_t id;
    uint32_t time;
    char version[24];
    char build[16];
};

Report g_rep{};
Record g_rec{};
bool g_needTime = false;
const esp_partition_t* g_part = nullptr;
uint32_t g_offset = 0;  // of the dump inside the partition

bool load(Record& r) {
    Preferences p;
    if (!p.begin(NS, true)) return false;
    bool ok = p.isKey("rec") && p.getBytesLength("rec") == sizeof r && p.getBytes("rec", &r, sizeof r) == sizeof r;
    p.end();
    return ok;
}

void store(const Record& r) {
    Preferences p;
    if (!p.begin(NS, false)) return;
    p.putBytes("rec", &r, sizeof r);
    p.end();
}

bool crashReset() {
    switch (esp_reset_reason()) {
        case ESP_RST_PANIC:
        case ESP_RST_INT_WDT:
        case ESP_RST_TASK_WDT:
        case ESP_RST_WDT:
            return true;
        default:
            return false;
    }
}

}  // namespace

void begin() {
    size_t addr = 0, size = 0;
    if (esp_core_dump_image_check() != ESP_OK || esp_core_dump_image_get(&addr, &size) != ESP_OK) return;
    g_part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_COREDUMP, nullptr);
    uint32_t id = 0;
    if (!g_part || addr < g_part->address || size < sizeof id || addr - g_part->address + size > g_part->size) return;
    g_offset = addr - g_part->address;
    if (esp_partition_read(g_part, g_offset + size - sizeof id, &id, sizeof id) != ESP_OK) return;
    g_rep.size = size;
    auto* s = static_cast<esp_core_dump_summary_t*>(malloc(sizeof(esp_core_dump_summary_t)));
    if (s && esp_core_dump_get_summary(s) == ESP_OK) {
        snprintf(g_rep.task, sizeof g_rep.task, "%.16s", s->exc_task);
        snprintf(g_rep.elfSha, sizeof g_rep.elfSha, "%.16s", reinterpret_cast<const char*>(s->app_elf_sha256));
    }
    free(s);

    if (!load(g_rec) || g_rec.id != id) {
        // a dump not seen before; its time is known only if it was written just now
        g_rec = Record{};
        g_rec.id = id;
        char sha[17] = "";
        esp_app_get_elf_sha256(sha, sizeof sha);
        size_t n = strlen(g_rep.elfSha) < strlen(sha) ? strlen(g_rep.elfSha) : strlen(sha);
        if (n && strncmp(sha, g_rep.elfSha, n) == 0) {  // otherwise another firmware crashed (rollback)
            snprintf(g_rec.version, sizeof g_rec.version, "%s", kVersion);
            snprintf(g_rec.build, sizeof g_rec.build, "%s", kBuild);
        }
        store(g_rec);
        g_needTime = crashReset();
        if (g_needTime) LOGE(TAG, "restarted after a crash in task %s, report saved", g_rep.task);
    }
    g_rep.time = g_rec.time;
    memcpy(g_rep.version, g_rec.version, sizeof g_rep.version);
    memcpy(g_rep.build, g_rec.build, sizeof g_rep.build);
    g_rep.present = true;
}

void loop() {
    if (!g_needTime || !net::timeValid()) return;
    g_needTime = false;
    // the restart follows the crash within about a second
    g_rec.time = net::now() - sysinfo::uptimeSeconds();
    g_rep.time = g_rec.time;
    store(g_rec);
}

const Report& report() {
    return g_rep;
}

size_t read(size_t offset, uint8_t* buf, size_t len) {
    if (!g_rep.present || offset >= g_rep.size) return 0;
    if (len > g_rep.size - offset) len = g_rep.size - offset;
    return esp_partition_read(g_part, g_offset + offset, buf, len) == ESP_OK ? len : 0;
}

void erase() {
    g_rep = Report{};
    g_needTime = false;
    esp_core_dump_image_erase();
    Preferences p;
    if (!p.begin(NS, false)) return;
    p.clear();
    p.end();
}

}  // namespace sb32::crash
