#include "storage/upload_queue.h"

#include <LittleFS.h>
#include <string.h>

#include "system/log.h"

namespace sb32::queue {
namespace {

const char* TAG = "queue";
const char* kPath = "/queue.bin";
constexpr uint32_t kMagic = 0x31514253;  // "SBQ1"

struct Header {
    uint32_t magic;
    uint16_t capacity;
    uint16_t entrySize;
    uint16_t head;  // index of the oldest entry
    uint16_t count;
};

Header g_hdr;
bool g_ok = false;

size_t slotOffset(size_t slot) {
    return sizeof(Header) + slot * sizeof(Entry);
}
size_t slotOf(size_t i) {
    return (g_hdr.head + i) % kCapacity;
}

bool writeAt(size_t off, const void* data, size_t len) {
    File f = LittleFS.open(kPath, "r+");
    if (!f) return false;
    bool ok = f.seek(off) && f.write(static_cast<const uint8_t*>(data), len) == len;
    f.close();
    return ok;
}

bool readAt(size_t off, void* data, size_t len) {
    File f = LittleFS.open(kPath, "r");
    if (!f) return false;
    bool ok = f.seek(off) && f.read(static_cast<uint8_t*>(data), len) == len;
    f.close();
    return ok;
}

// Blood pressure entries are stored with a person number outside 1..8: firmware before 0.2.0 does not
// know Measurement::kind and would upload them as weights after a downgrade; this way it drops them.
constexpr uint8_t kBpPersonFlag = 0x80;

bool writeEntry(size_t slot, Entry e) {
    if (e.m.isBp()) e.m.person |= kBpPersonFlag;
    return writeAt(slotOffset(slot), &e, sizeof e);
}

bool readEntry(size_t slot, Entry& e) {
    if (!readAt(slotOffset(slot), &e, sizeof e)) return false;
    if (e.m.isBp()) e.m.person &= static_cast<uint8_t>(~kBpPersonFlag);
    return true;
}

bool saveHeader() {
    return writeAt(0, &g_hdr, sizeof g_hdr);
}

bool create() {
    File f = LittleFS.open(kPath, "w");
    if (!f) return false;
    g_hdr = {kMagic, static_cast<uint16_t>(kCapacity), static_cast<uint16_t>(sizeof(Entry)), 0, 0};
    f.write(reinterpret_cast<const uint8_t*>(&g_hdr), sizeof g_hdr);
    Entry empty{};
    for (size_t i = 0; i < kCapacity; ++i) f.write(reinterpret_cast<const uint8_t*>(&empty), sizeof empty);
    f.close();
    return true;
}

}  // namespace

bool begin() {
    g_ok = false;
    if (LittleFS.exists(kPath) && readAt(0, &g_hdr, sizeof g_hdr) && g_hdr.magic == kMagic &&
        g_hdr.capacity == kCapacity && g_hdr.entrySize == sizeof(Entry) && g_hdr.head < kCapacity &&
        g_hdr.count <= kCapacity) {
        g_ok = true;
    } else {
        LOGW(TAG, "no valid queue file, creating a new one");
        g_ok = create();
    }
    if (!g_ok)
        LOGE(TAG, "queue unavailable (LittleFS)");
    else
        LOGI(TAG, "%u measurement(s) waiting for upload", (unsigned)g_hdr.count);
    return g_ok;
}

size_t count() {
    return g_ok ? g_hdr.count : 0;
}

bool push(const Measurement& m) {
    if (!g_ok) return false;
    Entry e{};
    e.m = m;
    if (g_hdr.count == kCapacity) {
        LOGW(TAG, "queue full, dropping oldest measurement");
        g_hdr.head = (g_hdr.head + 1) % kCapacity;
        --g_hdr.count;
    }
    size_t slot = slotOf(g_hdr.count);
    if (!writeEntry(slot, e)) return false;
    ++g_hdr.count;
    return saveHeader();
}

bool at(size_t i, Entry& out) {
    if (!g_ok || i >= g_hdr.count) return false;
    return readEntry(slotOf(i), out);
}

bool update(size_t i, const Entry& e) {
    if (!g_ok || i >= g_hdr.count) return false;
    return writeEntry(slotOf(i), e);
}

bool remove(size_t i) {
    if (!g_ok || i >= g_hdr.count) return false;
    if (i == 0) {
        g_hdr.head = (g_hdr.head + 1) % kCapacity;
    } else {
        // shift later entries one slot towards the head (queue is small)
        Entry e;
        for (size_t k = i; k + 1 < g_hdr.count; ++k) {
            if (!at(k + 1, e) || !writeEntry(slotOf(k), e)) return false;
        }
    }
    --g_hdr.count;
    return saveHeader();
}

void clear() {
    if (!g_ok) return;
    g_hdr.head = 0;
    g_hdr.count = 0;
    saveHeader();
    LOGI(TAG, "queue cleared");
}

}  // namespace sb32::queue
