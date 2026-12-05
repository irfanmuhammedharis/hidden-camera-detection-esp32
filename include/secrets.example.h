// TEMPLATE - copy to include/secrets.h (git-ignored) and fill in.
//
// With this template the firmware still builds and runs fully offline:
// empty Wi-Fi / Firebase values disable the cloud phases.
//
// NEVER put a Firebase service-account private key on the device. The device
// signs in as an ordinary Firebase Auth email/password user whose rights are
// limited by database.rules.json.
#pragma once

// Wi-Fi network used for cloud synchronisation (2.4 GHz).
#define SECRET_WIFI_SSID ""
#define SECRET_WIFI_PASSWORD ""

// Firebase project settings (Project settings > General > Web API key).
#define SECRET_FIREBASE_API_KEY ""
// Host only, no scheme, e.g. "my-project-default-rtdb.asia-southeast1.firebasedatabase.app"
#define SECRET_FIREBASE_DATABASE_URL ""

// Dedicated Firebase Auth account for THIS detector (Authentication > Users).
#define SECRET_DEVICE_EMAIL ""
#define SECRET_DEVICE_PASSWORD ""

// UID of the app user who owns the detector. Data is written under
// /users/{OWNER_UID}/devices/{DEVICE_ID}; see docs/firebase-schema.md.
#define SECRET_OWNER_UID ""

// Leave empty to derive "HCD-xxxxxx" from the ESP32 eFuse MAC.
#define SECRET_DEVICE_ID ""

// Random 32-bit value used to pseudonymise observed MAC addresses before
// upload. Generate one per device, e.g.  python3 -c "import secrets;print(hex(secrets.randbits(32)))"
// 0 = derive from the eFuse MAC (weaker: guessable by anyone who knows it).
#define SECRET_TAG_SALT 0x00000000u

// Your own devices (excluded from suspicion), nullptr-terminated.
#define SECRET_KNOWN_DEVICE_MACS \
  { nullptr }
// Cameras you own and use for validation: labelled "known_camera" in the
// serial feature log for dataset collection. nullptr-terminated.
#define SECRET_KNOWN_CAMERA_MACS \
  { nullptr }
