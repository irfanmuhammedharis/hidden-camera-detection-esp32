// Hardware bring-up 5/5: passive Wi-Fi scan and promiscuous capture.
//   pio run -e hwtest_wifi -t upload && pio device monitor
//
// 1. passive AP scan (beacons only, nothing transmitted)
// 2. 2 s on each channel in promiscuous mode, counting management and data
//    frames, observed bytes and distinct transmitters
// Headers only: payloads are never inspected or stored.
#include <Arduino.h>
#include <WiFi.h>
#include <esp_wifi.h>

#include <atomic>
#include <cstring>

#include "AppConfig.h"
#include "TrafficAnalyzer.h"

static std::atomic<uint32_t> mgmt{0}, data{0}, bytes{0}, other{0};
static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
static uint8_t transmitters[64][6];
static volatile size_t txCount = 0;

static void cb(void *buf, wifi_promiscuous_pkt_type_t type) {
  const auto *p = static_cast<const wifi_promiscuous_pkt_t *>(buf);
  wifi::FrameMeta m;
  if (!wifi::parseFrame(p->payload, p->rx_ctrl.sig_len, p->rx_ctrl.sig_len, p->rx_ctrl.rssi, p->rx_ctrl.channel,
                        millis(), m)) {
    other.fetch_add(1);
    return;
  }
  (m.type == wifi::kTypeData ? data : mgmt).fetch_add(1);
  bytes.fetch_add(m.len);
  portENTER_CRITICAL(&mux);
  bool seen = false;
  for (size_t i = 0; i < txCount && !seen; ++i) seen = wifi::macEqual(transmitters[i], m.addr2);
  if (!seen && txCount < 64) std::memcpy(transmitters[txCount++], m.addr2, 6);
  portEXIT_CRITICAL(&mux);
}

void setup() {
  Serial.begin(115200);
  delay(500);
  Serial.println("\n=== hwtest_wifi ===");
  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  const int n = WiFi.scanNetworks(false, true, true, cfg::kApScanMsPerChannel);
  Serial.printf("passive scan: %d access points\n", n);
  for (int i = 0; i < n; ++i)
    Serial.printf("  ch%2d %4d dBm %s %s%s\n", WiFi.channel(i), WiFi.RSSI(i), WiFi.BSSIDstr(i).c_str(),
                  WiFi.SSID(i).length() ? WiFi.SSID(i).c_str() : "<hidden>",
                  wifi::ssidLooksLikeCamera(WiFi.SSID(i).c_str()) ? "  [camera-like SSID]" : "");
  WiFi.scanDelete();

  wifi_promiscuous_filter_t f = {};
  f.filter_mask = WIFI_PROMIS_FILTER_MASK_MGMT | WIFI_PROMIS_FILTER_MASK_DATA;
  esp_wifi_set_promiscuous_filter(&f);
  esp_wifi_set_promiscuous_rx_cb(cb);
  const esp_err_t e = esp_wifi_set_promiscuous(true);
  Serial.printf("promiscuous mode: %s\n", esp_err_to_name(e));
}

void loop() {
  for (uint8_t ch = cfg::kWifiFirstChannel; ch <= cfg::kWifiLastChannel; ++ch) {
    mgmt = data = bytes = other = 0;
    portENTER_CRITICAL(&mux);
    txCount = 0;
    portEXIT_CRITICAL(&mux);
    esp_wifi_set_channel(ch, WIFI_SECOND_CHAN_NONE);
    delay(2000);
    Serial.printf("ch%2u: mgmt %5lu data %5lu  %7.1f kB/s  transmitters %u\n", ch,
                  static_cast<unsigned long>(mgmt.load()), static_cast<unsigned long>(data.load()),
                  bytes.load() / 2000.0f, static_cast<unsigned>(txCount));
  }
  Serial.println("--- (2.4 GHz only; 5 GHz devices are invisible to the ESP32) ---");
}
