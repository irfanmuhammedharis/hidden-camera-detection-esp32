/**
 * Push notifications for new detection events.
 *
 * Runs server-side with the Admin SDK, so FCM credentials never touch the
 * ESP32 firmware. Fires once per newly created event: the firmware writes
 * events with PUT to deterministic ids, so a retried upload overwrites the
 * same node and does not trigger a second notification.
 *
 * App side: store the FCM registration token at
 *   /users/{uid}/fcmTokens/{token} = true
 * and optionally the minimum level at
 *   /users/{uid}/notificationSettings/minClassification
 */
const {onValueCreated} = require("firebase-functions/database");
const {logger} = require("firebase-functions");
const {initializeApp} = require("firebase-admin/app");
const {getDatabase} = require("firebase-admin/database");
const {getMessaging} = require("firebase-admin/messaging");

initializeApp();

const LEVELS = {
  low: 0,
  weak_indication: 1,
  requires_verification: 2,
  strong_anomaly_verify_manually: 3,
};

const LABELS = {
  weak_indication: "Weak indication",
  requires_verification: "Suspicious observation",
  strong_anomaly_verify_manually: "Strong anomaly",
};

exports.notifyOnDetection = onValueCreated(
    {ref: "/users/{userId}/devices/{deviceId}/detections/{eventId}"},
    async (event) => {
      const det = event.data.val();
      if (!det || typeof det !== "object") return;
      const {userId, deviceId, eventId} = event.params;

      const db = getDatabase();
      const minSnap = await db.ref(`/users/${userId}/notificationSettings/minClassification`).get();
      const minLevel = LEVELS[minSnap.val()] ?? LEVELS.requires_verification;
      if ((LEVELS[det.classification] ?? 0) < minLevel) return;

      const tokensSnap = await db.ref(`/users/${userId}/fcmTokens`).get();
      const tokens = Object.keys(tokensSnap.val() || {});
      if (tokens.length === 0) return;

      const what = det.eventType === "wifi_activity_anomaly" ?
        "Sustained wireless activity - source unverified" :
        "IR / thermal anomaly at the inspected spot";
      const response = await getMessaging().sendEachForMulticast({
        tokens,
        notification: {
          title: `${LABELS[det.classification] || "Detection"} - verify manually`,
          body: `${deviceId}: ${what}. Heuristic result, not a confirmed camera.`,
        },
        data: {deviceId, eventId, classification: String(det.classification)},
      });

      // Remove tokens that FCM reports as permanently invalid.
      const stale = [];
      response.responses.forEach((r, i) => {
        const code = r.error && r.error.code;
        if (code === "messaging/registration-token-not-registered" ||
            code === "messaging/invalid-registration-token") {
          stale.push(db.ref(`/users/${userId}/fcmTokens/${tokens[i]}`).remove());
        }
      });
      await Promise.all(stale);
      logger.info("detection notification", {userId, deviceId, eventId, sent: response.successCount});
    });
