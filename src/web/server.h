#pragma once
// Web UI and JSON API (ESPAsyncWebServer). Handlers run in the AsyncTCP task;
// anything slow or touching BLE / Wi-Fi state is deferred to web::loop().

class AsyncWebServerRequest;

namespace sb32::web {

void begin();
void loop();

// True if the request carries a valid session and the CSRF header. Needed for
// upload handlers, which receive data before the middleware has run.
bool authorized(AsyncWebServerRequest* req);

}  // namespace sb32::web
