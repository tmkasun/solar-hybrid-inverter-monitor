#pragma once
#include <Arduino.h>
#include <WiFi.h>
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include "LocalStatus.h"

class StatusUi {
  // The upper half of this board's OLED is damaged. Clip every page to the
  // usable lower half, including while sliding between pages.
  static constexpr int16_t contentTop = 32;
  static constexpr int16_t contentHeight = 32;
  Adafruit_SSD1306 display_{128, 64, &Wire, -1};
  GFXcanvas1 canvas_{128, contentHeight};
  LocalStatus::Carousel carousel_;
  LocalStatus::Melody melody_;
  bool displayReady_ = false;
  uint32_t drawnAt_ = 0;
  static constexpr uint8_t buzzerChannel = 0;

  void drawPage(uint8_t page, int x, bool wifi, bool wifiWasConnected,
                bool bms, const LocalStatus::Current& current, uint32_t epoch, uint32_t now) {
    canvas_.fillScreen(0);
    canvas_.setTextColor(1);
    canvas_.setTextWrap(false);
    canvas_.setTextSize(1);
    canvas_.setCursor(0, 0);
    canvas_.print(page == 0 ? "Wi-Fi: " : "BMS: ");
    if (page == 0) {
      canvas_.print(wifi ? "Connected" : wifiWasConnected ? "Disconnected" : "Connecting...");
      if (wifi) {
        canvas_.setCursor(0, 12);
        canvas_.print(WiFi.SSID().substring(0, 21));
        canvas_.setCursor(0, 24);
        canvas_.print(WiFi.localIP());
      }
    } else {
      canvas_.print(bms ? "Connected" : "Disconnected");
      canvas_.setCursor(0, 8);
      if (bms && current.fresh(now, epoch)) {
        canvas_.print(current.milliamps > 0 ? "Charging" : current.milliamps < 0 ? "Discharging" : "Idle");
        canvas_.setTextSize(2);
        canvas_.setCursor(0, 16);
        // int64_t handles INT32_MIN without signed overflow.
        const int64_t magnitude = current.milliamps < 0 ? -int64_t(current.milliamps) : current.milliamps;
        canvas_.print(double(magnitude) / 1000.0, 2);
        canvas_.print(" A");
      } else if (bms) {
        canvas_.setCursor(0, 16);
        canvas_.print(current.valid && current.generation == epoch ? "Current stale" : "Waiting for data");
      }
    }
    display_.drawBitmap(x, contentTop, canvas_.getBuffer(), 128, contentHeight, SSD1306_WHITE, SSD1306_BLACK);
  }

 public:
  void begin() {
    ledcSetup(buzzerChannel, 1000, 8);
    ledcAttachPin(BUZZER, buzzerChannel);
    ledcWriteTone(buzzerChannel, 0);
    Wire.begin(SDA, SCL);
    Wire.setTimeOut(20);
    Wire.beginTransmission(0x3C);
    const bool present = Wire.endTransmission() == 0;
    displayReady_ = present && canvas_.getBuffer()
                 && display_.begin(SSD1306_SWITCHCAPVCC, 0x3C, false, false);
    if (!displayReady_) Serial.println("OLED unavailable; continuing without display");
    carousel_.begin(millis());
    drawnAt_ = millis() - 250;
  }

  void tick(uint32_t now, QueueHandle_t sounds, bool wifi, bool wifiWasConnected,
            bool bms, const LocalStatus::Current& current, uint32_t epoch) {
    if (!melody_.active) {
      LocalStatus::Sound sound;
      if (xQueueReceive(sounds, &sound, 0) == pdTRUE) melody_.start(sound, now);
    }
    const int frequency = melody_.tick(now);
    if (frequency >= 0) ledcWriteTone(buzzerChannel, frequency);
    if (!displayReady_) return;
    const bool wasSliding = carousel_.sliding;
    const uint8_t oldPage = carousel_.page;
    carousel_.tick(now);
    const bool transition = wasSliding != carousel_.sliding || oldPage != carousel_.page;
    if (!transition && uint32_t(now - drawnAt_) < (carousel_.sliding ? 50U : 250U)) return;
    drawnAt_ = now;
    display_.clearDisplay();
    const int offset = carousel_.offset(now);
    drawPage(carousel_.page, -offset, wifi, wifiWasConnected, bms, current, epoch, now);
    if (carousel_.sliding) {
      drawPage(carousel_.page ^ 1, 128 - offset, wifi, wifiWasConnected, bms, current, epoch, now);
    }
    display_.display();
  }
};
