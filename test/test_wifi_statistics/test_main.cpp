// Host unit tests for 802.11 metadata parsing and the traffic classifier.
// Run: pio test -e native -f test_wifi_statistics
//
// The traffic generators below are SYNTHETIC models of typical behaviour used
// to check the algorithm's logic. They are not measurements; real captures
// must be collected as described in docs/validation.md.
#include <unity.h>

#include <cstring>

#include "TrafficAnalyzer.h"

using namespace wifi;

namespace {

const uint8_t kAp[6] = {0x00, 0x1A, 0x2B, 0x00, 0x00, 0x01};
const uint8_t kCam[6] = {0x00, 0x1A, 0x2B, 0x00, 0x00, 0x02};
const uint8_t kPhone[6] = {0x00, 0x1A, 0x2B, 0x00, 0x00, 0x03};
const uint8_t kRandom[6] = {0x02, 0x1A, 0x2B, 0x00, 0x00, 0x04};  // locally administered
const uint8_t kBroadcast[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

FrameMeta frame(const uint8_t *a1, const uint8_t *a2, const uint8_t *a3, uint8_t type, uint8_t subtype, uint8_t flags,
                uint16_t len, uint32_t t, int8_t rssi = -55) {
  FrameMeta m{};
  m.tMs = t;
  m.len = len;
  m.rssi = rssi;
  m.channel = 6;
  m.type = type;
  m.subtype = subtype;
  m.flags = flags;
  std::memcpy(m.addr1, a1, 6);
  std::memcpy(m.addr2, a2, 6);
  std::memcpy(m.addr3, a3, 6);
  return m;
}

FrameMeta upstream(const uint8_t *sta, uint16_t len, uint32_t t) {
  return frame(kAp, sta, kAp, kTypeData, 8, kFlagToDs | kFlagProtected, len, t);
}
FrameMeta downstream(const uint8_t *sta, uint16_t len, uint32_t t) {
  return frame(sta, kAp, kAp, kTypeData, 8, kFlagFromDs | kFlagProtected, len, t);
}
FrameMeta beacon(uint32_t t) { return frame(kBroadcast, kAp, kAp, kTypeMgmt, 8, 0, 250, t); }

// Camera-like model: 25 fps, every 40 ms a burst of 5 x 1400 B upstream
// (~175 kB/s) plus a small TCP ACK downstream.
void cameraStream(TrafficAnalyzer &a, const uint8_t *sta, uint32_t start, uint32_t durMs) {
  for (uint32_t t = start; t < start + durMs; t += 40) {
    for (int i = 0; i < 5; ++i) a.onFrame(upstream(sta, 1400, t + i));
    a.onFrame(downstream(sta, 120, t + 6));
    if ((t / 40) % 3 == 0) a.onFrame(beacon(t + 20));
  }
}

DeviceReport findReport(DeviceReport *r, size_t n, const uint8_t *mac) {
  for (size_t i = 0; i < n; ++i)
    if (macEqual(r[i].dev->mac, mac)) return r[i];
  DeviceReport none{};
  none.dev = nullptr;
  return none;
}

DeviceReport gReports[kMaxDevices];

}  // namespace

void setUp() {}
void tearDown() {}

// ---- parsing ----------------------------------------------------------------------
void test_parse_qos_data_to_ds() {
  uint8_t buf[32] = {0x88, 0x41};  // QoS data, ToDS + Protected
  std::memcpy(buf + 4, kAp, 6);
  std::memcpy(buf + 10, kCam, 6);
  std::memcpy(buf + 16, kAp, 6);
  FrameMeta m;
  TEST_ASSERT_TRUE(parseFrame(buf, sizeof(buf), 1400, -60, 6, 1000, m));
  TEST_ASSERT_EQUAL_UINT8(kTypeData, m.type);
  TEST_ASSERT_EQUAL_UINT8(8, m.subtype);
  TEST_ASSERT_TRUE(m.flags & kFlagToDs);
  TEST_ASSERT_FALSE(m.flags & kFlagFromDs);
  TEST_ASSERT_TRUE(m.flags & kFlagProtected);
  TEST_ASSERT_EQUAL_MEMORY(kCam, m.addr2, 6);
  TEST_ASSERT_EQUAL_UINT16(1400, m.len);
  TEST_ASSERT_EQUAL_INT8(-60, m.rssi);
}

void test_parse_beacon_and_reject_control_and_short() {
  uint8_t buf[32] = {0x80, 0x00};
  FrameMeta m;
  TEST_ASSERT_TRUE(parseFrame(buf, sizeof(buf), 200, -40, 1, 0, m));
  TEST_ASSERT_EQUAL_UINT8(kTypeMgmt, m.type);
  TEST_ASSERT_EQUAL_UINT8(8, m.subtype);
  uint8_t ack[32] = {0xD4, 0x00};
  TEST_ASSERT_FALSE(parseFrame(ack, sizeof(ack), 14, -40, 1, 0, m));
  TEST_ASSERT_FALSE(parseFrame(buf, 10, 10, -40, 1, 0, m));
  uint8_t badVersion[32] = {0x81, 0x00};
  TEST_ASSERT_FALSE(parseFrame(badVersion, sizeof(badVersion), 200, -40, 1, 0, m));
}

void test_mac_helpers_and_vendor_lookup() {
  uint8_t mac[6];
  TEST_ASSERT_TRUE(parseMac("AA:bb:0C:1d:2E:3f", mac));
  TEST_ASSERT_EQUAL_HEX8(0xAA, mac[0]);
  TEST_ASSERT_EQUAL_HEX8(0x3F, mac[5]);
  TEST_ASSERT_FALSE(parseMac("AA:BB:CC:DD:EE", mac));
  TEST_ASSERT_FALSE(parseMac("AA:BB:CC:DD:EE:FG", mac));
  char text[18];
  formatMac(mac, text, sizeof(text));
  TEST_ASSERT_EQUAL_STRING("AA:BB:0C:1D:2E:3F", text);

  // first generated table entry must be found by binary search
  const uint32_t p = oui::kOuiTable[0].prefix;
  const uint8_t v[6] = {static_cast<uint8_t>(p >> 16), static_cast<uint8_t>(p >> 8), static_cast<uint8_t>(p), 1, 2, 3};
  TEST_ASSERT_NOT_NULL(lookupVendor(v));
  const uint32_t q = oui::kOuiTable[oui::kOuiTableSize - 1].prefix;
  const uint8_t w[6] = {static_cast<uint8_t>(q >> 16), static_cast<uint8_t>(q >> 8), static_cast<uint8_t>(q), 1, 2, 3};
  TEST_ASSERT_NOT_NULL(lookupVendor(w));
  TEST_ASSERT_NULL(lookupVendor(kRandom));  // randomized: no vendor claim
}

void test_ssid_hint() {
  TEST_ASSERT_TRUE(ssidLooksLikeCamera("IPC_3F21A"));
  TEST_ASSERT_TRUE(ssidLooksLikeCamera("MyWiFiCam"));
  TEST_ASSERT_FALSE(ssidLooksLikeCamera("HomeNetwork"));
  TEST_ASSERT_FALSE(ssidLooksLikeCamera(""));
  TEST_ASSERT_FALSE(ssidLooksLikeCamera(nullptr));
}

void test_camera_names_that_warn_without_traffic() {
  TEST_ASSERT_TRUE(ssidNamesCamera("IPC_3F21A"));
  TEST_ASSERT_TRUE(ssidNamesCamera("Tapo_Cam_9B2C"));
  TEST_ASSERT_TRUE(ssidNamesCamera("EZVIZ_C1234567"));
  TEST_ASSERT_TRUE(ssidLooksLikeCamera("Reolink-AP"));
  // generic words stay a hint; a brand's plug is not a camera
  TEST_ASSERT_FALSE(ssidNamesCamera("Campus-Guest"));
  TEST_ASSERT_FALSE(ssidNamesCamera("Tapo_Plug_1A2B"));
  TEST_ASSERT_FALSE(ssidNamesCamera(nullptr));
}

static void makerMac(uint8_t out[6]) {
  uint32_t prefix = 0;
  for (size_t i = 0; i < oui::kOuiTableSize && prefix == 0; ++i)
    if (oui::kVendors[oui::kOuiTable[i].vendor].category == oui::VendorCategory::CameraVendor)
      prefix = oui::kOuiTable[i].prefix;
  const uint8_t m[6] = {static_cast<uint8_t>(prefix >> 16), static_cast<uint8_t>(prefix >> 8),
                        static_cast<uint8_t>(prefix), 1, 2, 3};
  std::memcpy(out, m, 6);
}

void test_camera_identity_needs_an_unknown_device() {
  uint8_t maker[6];
  makerMac(maker);
  TrafficAnalyzer a;
  TEST_ASSERT_EQUAL_UINT32(evidence::kWifiCameraVendorOui, a.cameraIdentity(maker, nullptr));
  TEST_ASSERT_EQUAL_UINT32(evidence::kWifiCameraLikeSsid, a.cameraIdentity(kRandom, "IPC_3F21A"));
  TEST_ASSERT_EQUAL_UINT32(0, a.cameraIdentity(kPhone, "HomeNetwork"));
  a.addKnownDevice(maker);
  TEST_ASSERT_EQUAL_UINT32(0, a.cameraIdentity(maker, "IPC_3F21A"));
}

void test_ordinary_names_are_not_cameras() {
  const char *ordinary[] = {"AirportWiFiCampus", "Limousine_Guest", "PHILIPC_5G", "Hannke-WLAN",
                            "Priyi Home",        "HDWiFi-Family",   "MVR_Office", "MV1234",
                            "HSC_Library"};
  for (const char *n : ordinary) TEST_ASSERT_FALSE_MESSAGE(ssidNamesCamera(n), n);
  const char *cameras[] = {"IPC365_88A1", "IPCAM_TEST", "HDWiFiCam_0012", "MV12345678", "HSC_12345678", "My-IMOU"};
  for (const char *n : cameras) TEST_ASSERT_TRUE_MESSAGE(ssidNamesCamera(n), n);
}

static size_t watchOnce(CameraWatch &w, const uint8_t *mac, int8_t a, int8_t b, WifiSuspect *out) {
  size_t n = 0;
  w.beginCycle();
  w.add(mac, evidence::kWifiCameraLikeSsid, "IPCAM_TEST", 6, a, true);
  w.add(mac, 0, nullptr, 6, b, false);
  w.finish(out, n, 4);
  return n;
}

void test_camera_distance_is_judged_on_the_average() {
  CameraWatch w;
  WifiSuspect out[4];
  // one strong packet from next door is not enough
  TEST_ASSERT_EQUAL_UINT32(0, watchOnce(w, kRandom, -68, -84, out));
  TEST_ASSERT_EQUAL_UINT32(1, watchOnce(w, kRandom, -68, -70, out));
  TEST_ASSERT_EQUAL_STRING("IPCAM_TEST", out[0].name);
  // once reported it is held a little further out, then dropped, and re-entry
  // needs the stricter limit again
  TEST_ASSERT_EQUAL_UINT32(1, watchOnce(w, kRandom, -73, -74, out));
  TEST_ASSERT_EQUAL_UINT32(0, watchOnce(w, kRandom, -78, -78, out));
  TEST_ASSERT_EQUAL_UINT32(0, watchOnce(w, kRandom, -73, -74, out));
}

void test_fainter_copies_on_other_channels_do_not_move_the_camera() {
  CameraWatch w;
  WifiSuspect out[4];
  size_t n = 0;
  w.add(kRandom, evidence::kWifiCameraLikeSsid, "IPCAM_TEST", 6, -45, true);
  w.add(kRandom, 0, nullptr, 6, -47, false);
  for (int i = 0; i < 5; ++i) w.add(kRandom, 0, nullptr, 8, -68, false);
  w.finish(out, n, 4);
  TEST_ASSERT_EQUAL_UINT8(6, out[0].channel);
  TEST_ASSERT_EQUAL_INT8(-46, out[0].rssi);
  // a station has no advertised channel: the loudest one wins
  n = 0;
  w.beginCycle();
  for (int i = 0; i < 3; ++i) w.add(kCam, evidence::kWifiCameraVendorOui, nullptr, 8, -66, false);
  for (int i = 0; i < 2; ++i) w.add(kCam, evidence::kWifiCameraVendorOui, nullptr, 11, -50, false);
  w.finish(out, n, 4);
  TEST_ASSERT_EQUAL_UINT8(11, out[0].channel);
}

void test_screen_shows_the_named_camera_first() {
  WifiSummary s;
  TEST_ASSERT_NULL(featuredSuspect(s));
  s.reportedSuspects = 2;
  s.suspects[0].score = 90;
  s.suspects[1].score = 50;
  s.suspects[1].evidence = evidence::kWifiCameraVendorOui;
  s.suspects[1].vendor = "Hangzhou Hikvision D";
  TEST_ASSERT_TRUE(featuredSuspect(s) == &s.suspects[1]);
  char label[22];
  deviceLabel(s.suspects[1], label, sizeof(label));
  TEST_ASSERT_EQUAL_STRING("Hikvision camera", label);
  deviceLabel(s.suspects[0], label, sizeof(label));
  TEST_ASSERT_EQUAL_STRING("", label);
}

// A call sends and receives; a private-address device is a phone or laptop.
void test_calls_and_phones_do_not_warn_on_traffic_alone() {
  TrafficAnalyzer a;
  a.beginSession(6, 0);
  for (uint32_t t = 0; t < 20000; t += 40) {
    for (int i = 0; i < 4; ++i) a.onFrame(upstream(kPhone, 1200, t + i));
    for (int i = 0; i < 4; ++i) a.onFrame(downstream(kPhone, 1200, t + i + 10));
    for (int i = 0; i < 5; ++i) a.onFrame(upstream(kRandom, 1400, t + i + 20));
  }
  const size_t n = a.finishSession(20000, gReports, kMaxDevices);
  TEST_ASSERT_TRUE(findReport(gReports, n, kPhone).cls.score < cfg::kBandSuspicious);
  TEST_ASSERT_TRUE(findReport(gReports, n, kRandom).cls.score < cfg::kBandSuspicious);
}

void test_signal_finder_guides_a_slow_walk() {
  SignalFinder f;
  uint32_t t = 0;
  for (; t < 3000; t += 100) f.add(-60, t);
  for (int i = 0; i < 100; ++i, t += 100) {  // +1 dB a second for 10 s
    f.add(static_cast<int8_t>(-60 + i / 10), t);
    if (i >= 50) TEST_ASSERT_TRUE(f.read(t).trend == Trend::Warmer);  // and stays so after 5 s
  }
}

void test_suspect_list_merges_sorts_and_stays_bounded() {
  WifiSuspect list[2];
  size_t n = 0;
  WifiSuspect named;
  named.mac[5] = 1;
  named.score = 50;
  named.evidence = evidence::kWifiCameraLikeSsid;
  upsertSuspect(list, n, 2, named);

  WifiSuspect streaming = named;
  streaming.score = 80;
  streaming.bytesPerSec = 1000;
  streaming.evidence = evidence::kWifiSustainedData;
  upsertSuspect(list, n, 2, streaming);
  upsertSuspect(list, n, 2, named);  // heard again: neither repeated nor downgraded
  TEST_ASSERT_EQUAL_UINT32(1, n);
  TEST_ASSERT_EQUAL_UINT8(80, list[0].score);
  TEST_ASSERT_EQUAL_FLOAT(1000, list[0].bytesPerSec);
  TEST_ASSERT_EQUAL_UINT32(evidence::kWifiCameraLikeSsid | evidence::kWifiSustainedData, list[0].evidence);

  WifiSuspect other = named;
  other.mac[5] = 2;
  upsertSuspect(list, n, 2, other);
  other.mac[5] = 3;
  other.score = 90;
  upsertSuspect(list, n, 2, other);
  TEST_ASSERT_EQUAL_UINT32(2, n);
  TEST_ASSERT_EQUAL_UINT8(3, list[0].mac[5]);
  TEST_ASSERT_EQUAL_UINT8(1, list[1].mac[5]);
}

void test_signal_finder_says_warmer_colder_and_lost() {
  SignalFinder f;
  TEST_ASSERT_FALSE(f.read(0).heard);
  uint32_t t = 0;
  for (; t < 2000; t += 100) f.add(-70, t);
  TEST_ASSERT_TRUE(f.read(t).heard);
  TEST_ASSERT_EQUAL_UINT8(33, f.read(t).level);
  TEST_ASSERT_TRUE(f.read(t).trend == Trend::Same);
  for (; t < 4000; t += 100) f.add(-50, t);
  TEST_ASSERT_TRUE(f.read(t).trend == Trend::Warmer);
  const uint8_t best = f.read(t).peak;
  for (; t < 6500; t += 100) f.add(-75, t);
  TEST_ASSERT_TRUE(f.read(t).trend == Trend::Colder);
  TEST_ASSERT_TRUE(f.read(t).peak >= best);
  TEST_ASSERT_TRUE(f.read(t).level < best);
  TEST_ASSERT_TRUE(f.read(t - 200).heard);  // reading slightly behind the last frame
  TEST_ASSERT_FALSE(f.read(t + cfg::kFinderLostMs + 200).heard);
  f.add(-40, t + 10000);  // heard again: starts afresh, no false "warmer"
  TEST_ASSERT_TRUE(f.read(t + 10000).trend == Trend::Same);
  f.reset();
  TEST_ASSERT_EQUAL_UINT8(0, f.read(t + 10000).peak);
}

// ---- statistics ---------------------------------------------------------------------
void test_rate_continuity_and_direction_statistics() {
  TrafficAnalyzer a;
  a.beginSession(6, 0);
  cameraStream(a, kCam, 0, 20000);
  a.tick(20000);
  DeviceStats const *cam = nullptr;
  size_t n = a.evaluate(20000, gReports, kMaxDevices);
  DeviceReport r = findReport(gReports, n, kCam);
  TEST_ASSERT_NOT_NULL(r.dev);
  cam = r.dev;
  TEST_ASSERT_TRUE(cam->upBytes > 0);
  TEST_ASSERT_FLOAT_WITHIN(10000.0f, 175000.0f, r.features.txBytesPerSec);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 1.0f, r.features.continuity);
  TEST_ASSERT_TRUE(r.features.upstreamRatio > 0.95f);
  TEST_ASSERT_FLOAT_WITHIN(1.0f, 1400.0f, r.features.meanFrameLen);
  TEST_ASSERT_TRUE(r.features.burstPeriodicity > 0.9f);
  TEST_ASSERT_FLOAT_WITHIN(1.0f, 25.0f, r.features.burstsPerSec);
  TEST_ASSERT_TRUE(r.features.completedBins >= 18);
  // the AP was identified from beacons / FromDS frames
  DeviceReport ap = findReport(gReports, n, kAp);
  TEST_ASSERT_NOT_NULL(ap.dev);
  TEST_ASSERT_TRUE(ap.dev->isAp);
}

void test_retries_and_null_frames_not_counted_as_payload() {
  TrafficAnalyzer a;
  a.beginSession(6, 0);
  for (uint32_t t = 0; t < 5000; t += 10) {
    a.onFrame(frame(kAp, kPhone, kAp, kTypeData, 8, kFlagToDs | kFlagRetry, 1400, t));
    a.onFrame(frame(kAp, kPhone, kAp, kTypeData, 12, kFlagToDs, 30, t + 1));  // QoS-Null
  }
  a.tick(5000);
  size_t n = a.evaluate(5000, gReports, kMaxDevices);
  DeviceReport r = findReport(gReports, n, kPhone);
  TEST_ASSERT_NOT_NULL(r.dev);
  TEST_ASSERT_EQUAL_UINT32(0, r.dev->txDataBytes);
  TEST_ASSERT_TRUE(r.features.retryFrac > 0.4f);
  TEST_ASSERT_EQUAL_UINT8(0, r.cls.score);
}

// ---- classification -------------------------------------------------------------------
void test_camera_like_stream_needs_two_sessions_for_strong() {
  TrafficAnalyzer a;
  a.beginSession(6, 0);
  cameraStream(a, kCam, 0, 20000);
  size_t n = a.finishSession(20000, gReports, kMaxDevices);
  DeviceReport r1 = findReport(gReports, n, kCam);
  TEST_ASSERT_TRUE(r1.cls.score >= cfg::kBandSuspicious);
  TEST_ASSERT_TRUE(r1.cls.score < cfg::kBandStrong);  // first session capped
  TEST_ASSERT_TRUE(r1.cls.evidence & evidence::kWifiSustainedData);
  TEST_ASSERT_TRUE(r1.cls.evidence & evidence::kWifiUpstreamDominant);

  a.beginSession(6, 60000);
  cameraStream(a, kCam, 60000, 20000);
  n = a.finishSession(80000, gReports, kMaxDevices);
  DeviceReport r2 = findReport(gReports, n, kCam);
  TEST_ASSERT_EQUAL_UINT8(2, r2.sessions);
  TEST_ASSERT_TRUE(r2.cls.score >= cfg::kBandStrong);
  TEST_ASSERT_TRUE(r2.cls.evidence & evidence::kWifiPersistent);
}

void test_short_high_rate_burst_is_not_sustained() {
  // Smartphone loading a page: 3 s at 400 kB/s, then idle.
  TrafficAnalyzer a;
  a.beginSession(6, 0);
  for (uint32_t t = 0; t < 3000; t += 4) a.onFrame(upstream(kPhone, 1500, t));
  for (uint32_t t = 3000; t < 20000; t += 2000) a.onFrame(upstream(kPhone, 200, t));
  size_t n = a.finishSession(20000, gReports, kMaxDevices);
  DeviceReport r = findReport(gReports, n, kPhone);
  TEST_ASSERT_TRUE(r.cls.score < cfg::kBandSuspicious);
  TEST_ASSERT_FALSE(r.cls.evidence & evidence::kWifiSustainedData);
}

void test_bulk_upload_is_penalised() {
  // Laptop uploading a large file at ~3 MB/s.
  TrafficAnalyzer a;
  a.beginSession(6, 0);
  for (uint32_t t = 0; t < 20000; ++t)
    for (int i = 0; i < 2; ++i) a.onFrame(upstream(kPhone, 1500, t));
  size_t n = a.finishSession(20000, gReports, kMaxDevices);
  DeviceReport r = findReport(gReports, n, kPhone);
  TEST_ASSERT_TRUE(r.cls.evidence & evidence::kWifiBulkTransferLike);
  TEST_ASSERT_TRUE(r.cls.score < cfg::kBandSuspicious);
}

void test_downstream_streaming_tv_and_router_not_suspicious() {
  // Smart TV streaming video: AP -> TV 250 kB/s, TV sends small ACKs.
  TrafficAnalyzer a;
  a.beginSession(6, 0);
  for (uint32_t t = 0; t < 20000; t += 40) {
    for (int i = 0; i < 7; ++i) a.onFrame(downstream(kPhone, 1450, t + i));
    a.onFrame(upstream(kPhone, 90, t + 8));
  }
  size_t n = a.finishSession(20000, gReports, kMaxDevices);
  DeviceReport tv = findReport(gReports, n, kPhone);
  DeviceReport ap = findReport(gReports, n, kAp);
  TEST_ASSERT_TRUE(tv.cls.score < cfg::kBandWeak);
  TEST_ASSERT_TRUE(ap.dev->isAp);
  TEST_ASSERT_TRUE(ap.cls.score < cfg::kBandSuspicious);  // router capped without camera SSID hint
}

void test_ap_mode_camera_with_camera_ssid_can_score() {
  // Many cheap cameras host their own hotspot and stream FromDS to a phone.
  TrafficAnalyzer a;
  a.addCameraBssid(kAp);
  a.beginSession(6, 0);
  for (uint32_t t = 0; t < 20000; t += 40) {
    a.onFrame(beacon(t));
    for (int i = 0; i < 5; ++i) a.onFrame(downstream(kPhone, 1400, t + i + 1));
  }
  size_t n = a.finishSession(20000, gReports, kMaxDevices);
  DeviceReport ap = findReport(gReports, n, kAp);
  TEST_ASSERT_TRUE(ap.cls.evidence & evidence::kWifiApSource);
  TEST_ASSERT_TRUE(ap.cls.evidence & evidence::kWifiCameraLikeSsid);
  TEST_ASSERT_TRUE(ap.cls.score >= cfg::kBandSuspicious);
}

void test_short_observation_capped() {
  TrafficAnalyzer a;
  a.beginSession(6, 0);
  cameraStream(a, kCam, 0, 5000);
  size_t n = a.finishSession(5000, gReports, kMaxDevices);
  DeviceReport r = findReport(gReports, n, kCam);
  TEST_ASSERT_TRUE(r.cls.score < cfg::kBandWeak);
  TEST_ASSERT_TRUE(r.cls.uncertainty & uncertainty::kShortObservation);
}

void test_known_device_excluded_and_randomized_mac_reduced() {
  TrafficAnalyzer a;
  a.addKnownDevice(kCam);
  a.beginSession(6, 0);
  cameraStream(a, kCam, 0, 20000);
  cameraStream(a, kRandom, 0, 20000);
  size_t n = a.finishSession(20000, gReports, kMaxDevices);
  DeviceReport known = findReport(gReports, n, kCam);
  DeviceReport rnd = findReport(gReports, n, kRandom);
  TEST_ASSERT_TRUE(known.known);
  TEST_ASSERT_EQUAL_UINT8(0, known.cls.score);
  TEST_ASSERT_TRUE(rnd.cls.evidence & evidence::kWifiRandomizedMac);
  TEST_ASSERT_NULL(rnd.vendor);
}

void test_own_mac_ignored_and_table_bounded() {
  TrafficAnalyzer a;
  a.setOwnMac(kCam);
  a.beginSession(6, 0);
  a.onFrame(upstream(kCam, 1400, 1));
  TEST_ASSERT_EQUAL_UINT16(0, a.deviceCount());
  uint8_t mac[6] = {0x00, 0x10, 0x20, 0, 0, 0};
  for (int i = 0; i < 80; ++i) {
    mac[5] = static_cast<uint8_t>(i);
    a.onFrame(upstream(mac, 100, 10));
  }
  // upstream frames create only transmitter entries; table is hard-bounded
  TEST_ASSERT_EQUAL_UINT16(kMaxDevices, a.deviceCount());
  TEST_ASSERT_EQUAL_UINT32(80 - kMaxDevices, a.tableFullDrops());
  // once an entry has been quiet for > 3 s it can be evicted for a new device
  mac[5] = 200;
  a.onFrame(upstream(mac, 100, 5000));
  TEST_ASSERT_EQUAL_UINT16(kMaxDevices, a.deviceCount());
  TEST_ASSERT_EQUAL_UINT32(80 - kMaxDevices, a.tableFullDrops());
}

void test_classifier_is_pure_and_bounded() {
  DeviceFeatures f;
  ClassifierConfig c;
  TEST_ASSERT_EQUAL_UINT8(0, classifyFeatures(f, c).score);
  f.completedBins = 20;
  f.dataFrames = 5000;
  f.observedSec = 20;
  f.txBytesPerSec = 1e9f;  // absurd value must not overflow the score
  f.continuity = 1;
  f.upstreamRatio = 1;
  f.largeFrac = 1;
  f.burstPeriodicity = 1;
  const Classification r = classifyFeatures(f, c);
  TEST_ASSERT_TRUE(r.score <= 100);
  TEST_ASSERT_TRUE(r.evidence & evidence::kWifiBulkTransferLike);
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_parse_qos_data_to_ds);
  RUN_TEST(test_parse_beacon_and_reject_control_and_short);
  RUN_TEST(test_mac_helpers_and_vendor_lookup);
  RUN_TEST(test_ssid_hint);
  RUN_TEST(test_camera_names_that_warn_without_traffic);
  RUN_TEST(test_camera_identity_needs_an_unknown_device);
  RUN_TEST(test_ordinary_names_are_not_cameras);
  RUN_TEST(test_camera_distance_is_judged_on_the_average);
  RUN_TEST(test_fainter_copies_on_other_channels_do_not_move_the_camera);
  RUN_TEST(test_screen_shows_the_named_camera_first);
  RUN_TEST(test_calls_and_phones_do_not_warn_on_traffic_alone);
  RUN_TEST(test_signal_finder_guides_a_slow_walk);
  RUN_TEST(test_suspect_list_merges_sorts_and_stays_bounded);
  RUN_TEST(test_signal_finder_says_warmer_colder_and_lost);
  RUN_TEST(test_rate_continuity_and_direction_statistics);
  RUN_TEST(test_retries_and_null_frames_not_counted_as_payload);
  RUN_TEST(test_camera_like_stream_needs_two_sessions_for_strong);
  RUN_TEST(test_short_high_rate_burst_is_not_sustained);
  RUN_TEST(test_bulk_upload_is_penalised);
  RUN_TEST(test_downstream_streaming_tv_and_router_not_suspicious);
  RUN_TEST(test_ap_mode_camera_with_camera_ssid_can_score);
  RUN_TEST(test_short_observation_capped);
  RUN_TEST(test_known_device_excluded_and_randomized_mac_reduced);
  RUN_TEST(test_own_mac_ignored_and_table_bounded);
  RUN_TEST(test_classifier_is_pure_and_bounded);
  return UNITY_END();
}
