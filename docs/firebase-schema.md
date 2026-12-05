# Firebase schema, security and app integration

## 1. Database tree

```text
/deviceRegistry/{deviceAuthUid}            written by the owner (app or console)
    owner:    "<app user uid>"
    deviceId: "HCD-A1B2C3"

/users/{ownerUid}/
    fcmTokens/{token}: true                 app; used by the Cloud Function
    notificationSettings/minClassification  app; default "requires_verification"
    devices/{deviceId}/
        status            device, overwritten every sync
        readings/latest   device, overwritten every sync
        detections/{eventId}   device, one node per event (PUT, idempotent)
        settings          app writes, device reads at each sync
```

### status

| Field | Type | Meaning |
|---|---|---|
| online | bool | true when written (stale `lastSeen` = offline) |
| deviceId, firmware | string | |
| lastSeen | number | device UNIX seconds (NTP) |
| lastSeenServer | number | server timestamp, ms |
| state | string | state machine state at sync time |
| uptimeSec, bootId | number | bootId increments every reboot (watchdog resets are visible) |
| freeHeap, minFreeHeap | number | bytes |
| queueDepth, droppedEvents, rejectedEvents | number | offline event queue; rejected = refused by rules validation and dropped |
| health.ir / thermal / wifi / oled | string | `ok`, `degraded`, `failed`, `absent`... |

### readings/latest

`timestamp`, `ir{score, signal, baseline, z, peaks, calibrated, quality, module, modules}`
(`module` = 1-based IR module with the strongest evidence, `modules` = modules fitted),
`thermal{ambientC, objectC, deltaC, relDeltaC, variationC, score, calibrated, quality}`,
`wifi{channel, apCount, devicesSeen, suspectCount, observedSec, busiestChannelBytesPerSecond, topScore, framesCaptured, framesDropped}`,
`detection{physicalScore, wirelessScore, physicalBand, wirelessBand, quality, recommendation, confidenceBasis, uncertainty[]}`.

### detections/{eventId}

```json
{
  "eventId": "evt_00000012",
  "deviceId": "HCD-A1B2C3",
  "timestamp": 1792600000,
  "timeSource": "ntp",
  "receivedAt": 1792600031512,
  "bootId": 7,
  "uptimeMs": 513200,
  "eventType": "wifi_activity_anomaly",
  "classification": "requires_verification",
  "irScore": 20,
  "thermalScore": 0,
  "thermalDeltaC": 0.12,
  "wifiSuspicionScore": 66,
  "observedTrafficBytesPerSecond": 125000,
  "wifiChannel": 6,
  "rssi": -58,
  "deviceTag": "9f3c01aa",
  "vendorHint": "Espressif Inc",
  "summary": "Sustained wireless activity - source unverified",
  "confidenceBasis": "heuristic",
  "recommendation": "identify_wireless_device",
  "evidence": ["sustained_data_frames", "upstream_dominant", "repeated_activity_bursts"],
  "uncertainty": ["heuristic_only", "no_5ghz_coverage", "encrypted_payload_metadata_only", "physical_and_wireless_not_associated"]
}
```

The values above are illustrative, not validated thresholds.

* `eventType`: `physical_anomaly` | `wifi_activity_anomaly` | `combined_anomaly`
  (combined only after a user-confirmed association).
* `classification`: `low` | `weak_indication` | `requires_verification` |
  `strong_anomaly_verify_manually` (score bands 0–24 / 25–49 / 50–74 / 75–100).
* `timestamp` is `null` when the clock was never synchronised for that boot;
  `timeSource: estimated_from_uptime` means it was back-dated from uptime after
  the first NTP sync of the same boot.
* `deviceTag` is a salted FNV-1a hash of the suspect's MAC address. The MAC
  itself is never uploaded. This is pseudonymisation, not anonymisation.

### settings (app → device)

| Key | Range | Effect |
|---|---|---|
| irSensitivity | 0.25–4 | IR threshold = 4 σ / sensitivity |
| thermalAnomalyC | 0.5–10 | hot-spot threshold above reference (°C) |
| associationConfirmed | bool | allow combined physical + wireless events |
| buzzerEnabled | bool | beep on new events |

Out-of-range values are rejected both by the rules and by the firmware.

## 2. Security model

* The device signs in as its **own** Firebase Auth email/password user. No
  service-account or admin key is ever placed in firmware.
* `firebase/database.rules.json` denies everything by default. A device may
  write `status`, `readings` and `detections` and read `settings` **only**
  under the owner and device id registered for its UID in
  `/deviceRegistry/{deviceUid}`. A registry entry can be created only by the
  owner it names and never taken over by another user.
* Only the owner can read their devices and write settings, tokens and
  notification preferences.
* Events are validated: id format `evt_########`, matching `deviceId`,
  `confidenceBasis == "heuristic"`, scores 0–100, server-time `receivedAt`.
* TLS: the firmware verifies Firebase server certificates against the pinned
  GTS Root R1 and R4 (`include/RootCA.h`). There is no insecure fallback.
* Credentials live in `include/secrets.h`, which is git-ignored.

## 3. Setup steps

1. Create a Firebase project and a Realtime Database (locked mode).
2. Authentication → enable **Email/Password**.
3. Create a user for the detector (e.g. `detector-01@example.com` with a long
   random password) and note its **UID**. Your own app account is the owner.
4. Create the registry entry while signed in as the owner (from the app, or
   via the console's rules playground for testing):
   `/deviceRegistry/{detectorUid} = {"owner": "<your uid>", "deviceId": "HCD-A1B2C3"}`.
   The device id is printed on the serial console at boot.
5. Deploy rules and the notification function:
   ```bash
   cd firebase
   firebase deploy --only database          # rules
   (cd functions && npm install) && firebase deploy --only functions
   ```
6. Copy `include/secrets.example.h` to `include/secrets.h` and fill in the
   Wi-Fi credentials, Web API key, database host, detector email/password,
   owner UID and a random `SECRET_TAG_SALT`.

**Single-account shortcut (testing only):** leave `SECRET_OWNER_UID` empty
and let the device sign in with the same account as the app. The device then
writes under its own UID. This needs no registry entry, but shares one
password between the app and the device.

## 4. Mobile application

`mobile/detector_listener.dart` (Flutter) and `mobile/DetectorListener.kt`
(Android) show minimal listeners for status, latest readings and detection
history (ordered by `receivedAt`, newest first), plus a settings writer. Both
examples always present results as heuristic evidence that needs manual
verification. They are illustrative and are not compiled in this repository.

Push notifications are sent by `firebase/functions/index.js`
(`notifyOnDetection`, RTDB `onValueCreated`). The app stores its FCM token
at `/users/{uid}/fcmTokens/{token} = true`. Retried uploads overwrite the same
event node and do not trigger a second notification.
