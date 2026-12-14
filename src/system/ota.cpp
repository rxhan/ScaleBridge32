#include "system/ota.h"

#include <ESPAsyncWebServer.h>
#include <esp_ota_ops.h>
#include <string.h>

namespace sb32::ota {

void begin() {}
void loop() {}

Info info() {
    Info i{};
    const esp_partition_t* run = esp_ota_get_running_partition();
    const esp_partition_t* next = esp_ota_get_next_update_partition(nullptr);
    if (run) strncpy(i.runningPartition, run->label, sizeof i.runningPartition - 1);
    if (next) {
        strncpy(i.nextPartition, next->label, sizeof i.nextPartition - 1);
        i.maxSize = next->size;
    }
    return i;
}

void registerWeb(AsyncWebServer&) {}

}  // namespace sb32::ota
