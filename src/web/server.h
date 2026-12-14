#pragma once
// Web UI and JSON API (ESPAsyncWebServer). Handlers run in the AsyncTCP task;
// anything slow or touching BLE / Wi-Fi state is deferred to web::loop().

namespace sb32::web {

void begin();
void loop();

}  // namespace sb32::web
