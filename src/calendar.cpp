// ============================================================================
//  calendar.cpp — background download + parse of the secret iCal URL.
// ============================================================================
#include "calendar.h"
#include "google_roots.h"
#include "net_sync.h"

#include <Arduino.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include <memory>

namespace cal {
namespace {

SemaphoreHandle_t dataMtx = nullptr;
TaskHandle_t task = nullptr;
Snapshot data;                    // guarded by dataMtx
volatile bool refreshReq = true;
uint32_t lastAttemptMs = 0;
bool lastOk = false;

// Floating local times -> UTC using the clock's own zone (TZ env).
int64_t localToUtc(int y, int mo, int d, int h, int mi, int s) {
  struct tm t = {};
  t.tm_year = y - 1900; t.tm_mon = mo - 1; t.tm_mday = d;
  t.tm_hour = h; t.tm_min = mi; t.tm_sec = s; t.tm_isdst = -1;
  return (int64_t)mktime(&t);
}

void setStatus(const char* s, bool configured) {
  xSemaphoreTake(dataMtx, portMAX_DELAY);
  if (strcmp(data.status, s) || data.configured != configured || (!configured && data.n)) {
    strncpy(data.status, s, sizeof(data.status) - 1);
    data.status[sizeof(data.status) - 1] = 0;
    data.configured = configured;
    if (!configured) { data.n = 0; data.loaded = false; }   // calendar removed
    data.version++;
  }
  xSemaphoreGive(dataMtx);
}

bool timeKnown() { return time(nullptr) > 1700000000; }

void fetch() {
  if (!net::tryLockRadio()) return;               // portal / NTP busy: try later
  lastAttemptMs = millis();
  refreshReq = false;
  const String url = net::calendarUrl();
  if (!url.length()) { net::unlockRadio(); setStatus("", false); return; }
  static uint32_t lastUrlHash = 0;              // new address: drop the old status
  uint32_t h = 2166136261u;
  for (size_t i = 0; i < url.length(); i++) h = (h ^ (uint8_t)url[i]) * 16777619u;
  if (h != lastUrlHash) { lastUrlHash = h; setStatus("Downloading", true); }

  const uint32_t t0 = millis();
  bool ok = false;
  char msg[40] = "";
  if (!net::connectSta(WIFI_CONNECT_MS)) {
    snprintf(msg, sizeof(msg), net::radioPreempted() ? "Interrupted" : "WiFi failed");
  } else {
    // Declared before `http` so it is destroyed after it: ~HTTPClient still
    // calls stop() on the client it was given.
    std::unique_ptr<WiFiClientSecure> client(new WiFiClientSecure);
    client->setCACert(GOOGLE_ROOT_CAS);
    // Seconds. The TLS handshake doesn't check radioPreempted(); keep it short
    // so a waiting portal / NTP sync gets the radio soon.
    client->setHandshakeTimeout(10);
    HTTPClient http;
    http.setConnectTimeout(10000);
    http.setTimeout(15000);
    http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
    http.setReuse(false);
    // HTTP/1.0: no chunked transfer encoding. The core's chunked reader uses a
    // tiny timeout with WiFiClientSecure and failed often ("read Timeout").
    http.useHTTP10(true);
    if (!http.begin(*client, url)) {
      snprintf(msg, sizeof(msg), "Bad calendar URL");
    } else {
      const int code = http.GET();
      if (code == 200) {
        const time_t now = time(nullptr);
        ical::Parser parser(now, (int64_t)now + CAL_WINDOW_DAYS * 86400LL, localToUtc);
        // Read the body ourselves until the server closes the connection.
        WiFiClient* body = http.getStreamPtr();
        const int expected = http.getSize();                 // -1 if not sent
        uint8_t buf[1024];
        uint32_t lastData = millis(), blocks = 0;
        int wrote = 0;                                        // < 0: error
        for (;;) {
          if (net::radioPreempted()) { wrote = -1; break; }
          const int avail = body->available();
          if (avail > 0) {
            const int r = body->read(buf, avail < (int)sizeof(buf) ? avail : (int)sizeof(buf));
            if (r > 0) {
              parser.feed(reinterpret_cast<const char*>(buf), r);
              lastData = millis();
              if (++blocks % 16 == 0) vTaskDelay(1);       // let the idle task run (watchdog)
            }
          } else if (!body->connected()) {
            break;                                            // finished
          } else if (millis() - lastData > 15000) {
            wrote = -2; break;                                // stalled
          } else {
            vTaskDelay(pdMS_TO_TICKS(5));
          }
        }
        ical::Event ev[CAL_MAX_EVENTS];
        const int n = parser.finish(ev, CAL_MAX_EVENTS);
        const ical::Stats& st = parser.stats();
        Serial.printf("[cal] %u KB, %u events, %d kept, %u skipped (rrule) in %lu ms, heap %u\n",
                      (unsigned)(st.bytes / 1024), (unsigned)st.events, n,
                      (unsigned)st.skippedRule, (unsigned long)(millis() - t0),
                      (unsigned)ESP.getFreeHeap());
        if (wrote == 0 && (!st.complete || (expected > 0 && (int)st.bytes != expected))) {
          wrote = -3;                                         // cut off
          Serial.printf("[cal] incomplete: %u of %d bytes\n", (unsigned)st.bytes, expected);
        }
        if (wrote < 0) {
          snprintf(msg, sizeof(msg), wrote == -1 ? "Interrupted" : wrote == -2 ? "Download stalled"
                                                 : "Download incomplete");
        } else {
          struct tm lt; localtime_r(&now, &lt);
          snprintf(msg, sizeof(msg), "Updated %02d:%02d", lt.tm_hour, lt.tm_min);
          xSemaphoreTake(dataMtx, portMAX_DELAY);
          memcpy(data.ev, ev, sizeof(ev));
          data.n = n;
          data.loaded = true;
          data.version++;
          xSemaphoreGive(dataMtx);
          ok = true;
        }
      } else if (code > 0) {
        snprintf(msg, sizeof(msg), code == 404 ? "Calendar not found (404)" : "HTTP error %d", code);
      } else {
        snprintf(msg, sizeof(msg), "Connection failed (%d)", code);
      }
      http.end();
    }
  }
  net::radioOff();
  net::unlockRadio();
  lastOk = ok;
  Serial.printf("[cal] %s, WiFi OFF\n", msg);
  xSemaphoreTake(dataMtx, portMAX_DELAY);
  data.attempts++;
  xSemaphoreGive(dataMtx);
  setStatus(msg, true);
}

void taskFn(void*) {
  vTaskDelay(pdMS_TO_TICKS(5000));               // let boot / first time sync settle
  for (;;) {
    ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(10000));
    if (!net::hasCalendar()) { setStatus("", false); continue; }
    if (!timeKnown() || !net::haveCreds()) continue;
    const uint32_t every = lastOk ? CAL_REFRESH_MS : CAL_RETRY_MS;
    if (refreshReq || lastAttemptMs == 0 || millis() - lastAttemptMs >= every) fetch();
  }
}

}  // namespace

void begin() {
  dataMtx = xSemaphoreCreateMutex();
  data.configured = net::hasCalendar();
  // 12 KB stack: TLS handshake + parser. Core 0, low priority (UI runs on core 1).
  xTaskCreatePinnedToCore(taskFn, "cal", 12288, nullptr, 1, &task, 0);
}

uint32_t version() {
  xSemaphoreTake(dataMtx, portMAX_DELAY);
  const uint32_t v = data.version;
  xSemaphoreGive(dataMtx);
  return v;
}

void snapshot(Snapshot& out) {
  xSemaphoreTake(dataMtx, portMAX_DELAY);
  out = data;
  xSemaphoreGive(dataMtx);
}

void refreshNow() {
  refreshReq = true;
  if (task) xTaskNotifyGive(task);
}

int nextEvent(const Snapshot& s, time_t now, bool timedOnly) {
  for (int i = 0; i < s.n; i++) {
    const ical::Event& e = s.ev[i];
    if (timedOnly && e.allDay) continue;
    const bool over = e.end > e.start ? e.end <= now : e.start < now;
    if (!over) return i;
  }
  return -1;
}

}  // namespace cal
