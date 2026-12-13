// ============================================================================
//  pins.h  —  ESP32 "RJ9 Adapter" board  →  Smart Desk Clock
//  Pin map transcribed directly from the project schematic
//  (ESP32 RJ9 Adapter, Rev 1.0). Do not guess — these are the real nets.
// ============================================================================
#pragma once

// ---- TFT display: ST7789 240x320 on the VSPI bus ------------------------
//  The display is an ST7789 panel (NOT ILI9341, despite the BOM label) driven
//  by TFT_eSPI. Its SPI pins + TOUCH_CS are configured via build flags in
//  platformio.ini (TFT_SCLK=18, TFT_MOSI=23, TFT_MISO=19, TFT_CS=25,
//  TFT_DC=26, TFT_RST=27, TOUCH_CS=13) — do NOT redefine them here or
//  TFT_eSPI will clash. Panel needs BGR colour order + no inversion.
//  Backlight is hardwired on (no GPIO), so night "dimming" is software-drawn.

// ---- Resistive touch controller: XPT2046 (shares the SPI bus) -----------
//  TOUCH_CS (13) is a TFT_eSPI build flag. Only the pen-down IRQ is ours:
#define TOUCH_IRQ  14   // TOUCH_IRQ  (pen-down interrupt)

// ---- microSD card slot on the display module (shares the SPI bus) -------
#define SD_CS      33   // SD_CS

// ---- GPS: ATK-NEO-6M ----------------------------------------------------
//  Only the GPS TX line is wired (NMEA out -> ESP32). The GPS RX pin is
//  left unconnected, so we can READ time/position but cannot send config.
#define GPS_RX     32   // ESP32 receives NMEA here (GPS module's TX pin)
#define GPS_TX     -1   // not connected
#define GPS_BAUD   9600

// ---- User I/O -----------------------------------------------------------
//  Buttons are on input-ONLY GPIOs with external 10k pull-ups to 3V3 and a
//  switch to GND  ->  ACTIVE LOW. No internal pull-up is available here.
#define BTN1       39   // "Programmable Button 1" (input-only)
#define BTN2       36   // "Programmable Button 2" (input-only)
//  The BOOT button (GPIO0, also the download-mode strapping pin) is free to
//  read once the app is running: it toggles the clock + calendar screen.
#define BTN_BOOT   0

//  One user-controllable LED (active HIGH, 470R). The 2nd on-board LED is a
//  hardwired power indicator and cannot be controlled.
#define LED_USER   2    // GPIO2 (also a boot strapping pin — safe as output)
