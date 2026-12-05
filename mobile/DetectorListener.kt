// Minimal Android (Kotlin) listener for the detector data (illustrative
// example, not built as part of this repository).
// Dependencies: com.google.firebase:firebase-database, firebase-auth (via the Firebase BoM).
package com.example.cameradetector

import android.util.Log
import com.google.firebase.auth.FirebaseAuth
import com.google.firebase.database.DataSnapshot
import com.google.firebase.database.DatabaseError
import com.google.firebase.database.FirebaseDatabase
import com.google.firebase.database.ValueEventListener

class DetectorListener(private val deviceId: String) {
    private val base = FirebaseDatabase.getInstance()
        .getReference("users/${FirebaseAuth.getInstance().currentUser!!.uid}/devices/$deviceId")

    fun listenStatus(onChange: (online: Boolean, state: String?) -> Unit): ValueEventListener =
        base.child("status").addValueEventListener(object : ValueEventListener {
            override fun onDataChange(s: DataSnapshot) {
                onChange(s.child("online").getValue(Boolean::class.java) == true,
                         s.child("state").getValue(String::class.java))
            }
            override fun onCancelled(e: DatabaseError) = Log.w("Detector", "status: ${e.message}")
        })

    fun listenDetections(onEvent: (id: String, classification: String?, summary: String) -> Unit): ValueEventListener =
        base.child("detections").orderByChild("receivedAt").limitToLast(50)
            .addValueEventListener(object : ValueEventListener {
                override fun onDataChange(s: DataSnapshot) {
                    for (e in s.children.reversed()) {
                        val type = e.child("eventType").getValue(String::class.java)
                        // Never present results as a confirmed camera.
                        val summary = if (type == "wifi_activity_anomaly")
                            "Sustained wireless activity - source unverified"
                        else "IR / thermal anomaly - verify manually"
                        onEvent(e.key!!, e.child("classification").getValue(String::class.java), summary)
                    }
                }
                override fun onCancelled(e: DatabaseError) = Log.w("Detector", "detections: ${e.message}")
            })
}
