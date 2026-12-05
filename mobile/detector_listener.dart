// Minimal Flutter listener for the detector data (illustrative example, not
// built as part of this repository).
//
// pubspec.yaml:
//   firebase_core, firebase_auth, firebase_database (FlutterFire)
//
// The app user signs in with their own account. The detector writes under
// /users/{appUserUid}/devices/{deviceId}/... once it is registered in
// /deviceRegistry/{deviceAuthUid} = {owner: appUserUid, deviceId: deviceId}.
import 'dart:async';

import 'package:firebase_auth/firebase_auth.dart';
import 'package:firebase_database/firebase_database.dart';

class DetectorStatus {
  DetectorStatus(this.raw);
  final Map<String, dynamic> raw;
  bool get online => raw['online'] == true;
  int get lastSeen => (raw['lastSeen'] ?? 0) as int;
  String get state => (raw['state'] ?? '') as String;
  Map get health => (raw['health'] ?? const {}) as Map;
}

class DetectionEvent {
  DetectionEvent(this.id, this.raw);
  final String id;
  final Map<String, dynamic> raw;
  String get type => raw['eventType'] as String;
  String get classification => raw['classification'] as String;
  int get wifiScore => (raw['wifiSuspicionScore'] ?? 0) as int;
  int get irScore => (raw['irScore'] ?? 0) as int;
  num get thermalDeltaC => (raw['thermalDeltaC'] ?? 0) as num;
  List get evidence => (raw['evidence'] ?? const []) as List;
  List get uncertainty => (raw['uncertainty'] ?? const []) as List;
  // Always present the result as heuristic evidence that needs manual checking.
  String get headline => type == 'wifi_activity_anomaly'
      ? 'Sustained wireless activity - source unverified'
      : 'IR / thermal anomaly - verify manually';
}

class DetectorRepository {
  DetectorRepository(this.deviceId);
  final String deviceId;

  DatabaseReference get _base {
    final uid = FirebaseAuth.instance.currentUser!.uid;
    return FirebaseDatabase.instance.ref('users/$uid/devices/$deviceId');
  }

  /// Live device status (online flag, firmware state, sensor health).
  Stream<DetectorStatus?> status() => _base.child('status').onValue.map((e) {
        final v = e.snapshot.value;
        return v is Map ? DetectorStatus(Map<String, dynamic>.from(v)) : null;
      });

  /// Latest readings: IR, ambient/object temperature, differential, Wi-Fi summary.
  Stream<Map<String, dynamic>?> latestReadings() => _base.child('readings/latest').onValue.map((e) {
        final v = e.snapshot.value;
        return v is Map ? Map<String, dynamic>.from(v) : null;
      });

  /// Detection history, newest first.
  Stream<List<DetectionEvent>> history({int limit = 50}) => _base
          .child('detections')
          .orderByChild('receivedAt')
          .limitToLast(limit)
          .onValue
          .map((e) {
        final list = <DetectionEvent>[];
        for (final child in e.snapshot.children) {
          final v = child.value;
          if (v is Map) list.add(DetectionEvent(child.key!, Map<String, dynamic>.from(v)));
        }
        return list.reversed.toList();
      });

  /// Settings read by the detector at its next cloud sync.
  Future<void> updateSettings({double? irSensitivity, double? thermalAnomalyC, bool? buzzerEnabled}) {
    final m = <String, Object>{};
    if (irSensitivity != null) m['irSensitivity'] = irSensitivity;
    if (thermalAnomalyC != null) m['thermalAnomalyC'] = thermalAnomalyC;
    if (buzzerEnabled != null) m['buzzerEnabled'] = buzzerEnabled;
    return _base.child('settings').update(m);
  }
}
