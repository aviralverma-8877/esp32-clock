// ============================================================================
//  gps_probe.cpp  —  standalone GPS diagnostic for the Smart Desk Clock board
//  Build/flash:  pio run -e gps-probe -t upload
//  Then:         pio device monitor   (115200)
//
//  What it does:
//   1) Scans common baud rates on GPIO32 and reports how many bytes arrive at
//      each — this tells us if the GPS is powered/wired and at what baud.
//   2) Locks onto the best baud and streams raw NMEA to USB serial, while
//      TinyGPS++ reports satellites / fix / position / time every 2 s.
//
//  Reading the result:
//   - bytes = 0 at every baud  -> GPS not sending: check +5V, GND, and that
//     the module's TX reaches ESP32 GPIO32. (Antenna does NOT affect this —
//     a powered NEO-6M emits NMEA even with no fix.)
//   - bytes > 0 but "sats 0 / no fix" -> GPS alive, just needs sky view/time.
//   - valid date/time -> fully working.
// ============================================================================
#include <Arduino.h>
#include <TinyGPSPlus.h>

static const int   GPS_RX_PIN = 32;     // NEO-6M TX -> ESP32 RX (RX-only board)
static const int   GPS_TX_PIN = -1;     // not connected
static const long  BAUDS[]    = {9600, 38400, 115200, 4800, 57600};

HardwareSerial GPSser(1);
TinyGPSPlus gps;

static void banner() {
  Serial.println("\n========================================================");
  Serial.println(" GPS PROBE  —  ESP32 GPIO32  (NEO-6M, RX-only)");
  Serial.println("========================================================");
}

void setup() {
  Serial.begin(115200);
  delay(300);
  banner();

  // ---- 1) Baud scan -----------------------------------------------------
  long bestBaud = 9600;
  uint32_t bestCount = 0;
  for (long b : BAUDS) {
    GPSser.begin(b, SERIAL_8N1, GPS_RX_PIN, GPS_TX_PIN);
    delay(60);
    while (GPSser.available()) GPSser.read();   // flush
    uint32_t bytes = 0, printable = 0, dollars = 0;
    String sample;
    unsigned long t0 = millis();
    while (millis() - t0 < 2500) {              // listen 2.5 s
      while (GPSser.available()) {
        char c = GPSser.read();
        bytes++;
        if (c >= 32 && c < 127) printable++;
        if (c == '$') dollars++;
        if (sample.length() < 80 && c >= 32 && c < 127) sample += c;
      }
    }
    Serial.printf("[SCAN] %6ld baud : %5u bytes, %4u printable, %3u '$'  %s\n",
                  b, bytes, printable, dollars,
                  bytes ? ("sample: " + sample).c_str() : "(silence)");
    if (bytes > bestCount) { bestCount = bytes; bestBaud = b; }
    GPSser.end();
    delay(40);
  }

  Serial.println("--------------------------------------------------------");
  if (bestCount == 0) {
    Serial.println("[RESULT] NO DATA at any baud.");
    Serial.println("         -> GPS not responding. Check: module +5V present,");
    Serial.println("            GND common, module TX actually reaching GPIO32,");
    Serial.println("            and that the module is a 3.3V-logic TX (NEO-6M ok).");
  } else {
    Serial.printf("[RESULT] Data detected. Best baud = %ld (%u bytes).\n",
                  bestBaud, bestCount);
    Serial.println("         Streaming raw NMEA + fix stats below...");
  }
  Serial.println("--------------------------------------------------------");

  GPSser.begin(bestBaud ? bestBaud : 9600, SERIAL_8N1, GPS_RX_PIN, GPS_TX_PIN);
}

void loop() {
  // stream raw NMEA and feed the parser
  while (GPSser.available()) {
    char c = GPSser.read();
    Serial.write(c);
    gps.encode(c);
  }

  // periodic parsed summary
  static unsigned long last = 0;
  if (millis() - last >= 2000) {
    last = millis();
    Serial.printf(
      "\n[STAT] rx=%lu chars  sentences=%lu  checksumErr=%lu  sats=%d  fix=%s",
      gps.charsProcessed(), gps.sentencesWithFix(), gps.failedChecksum(),
      gps.satellites.isValid() ? gps.satellites.value() : -1,
      gps.location.isValid() ? "YES" : "no");
    if (gps.location.isValid())
      Serial.printf("  lat=%.6f lon=%.6f", gps.location.lat(), gps.location.lng());
    if (gps.time.isValid() && gps.date.isValid())
      Serial.printf("  utc=%04d-%02d-%02d %02d:%02d:%02d",
                    gps.date.year(), gps.date.month(), gps.date.day(),
                    gps.time.hour(), gps.time.minute(), gps.time.second());
    if (gps.charsProcessed() < 10)
      Serial.print("  <-- almost no data: wiring/power/baud problem");
    Serial.println();
  }
}
