// ESP32 Smart Hidden Camera Detection System - entry point.
// All logic lives in SystemManager; see README.md and docs/.
#include <Arduino.h>

#include "SystemManager.h"

// TLS (mbedTLS handshake) and FirebaseClient run in the Arduino loop task.
SET_LOOP_TASK_STACK_SIZE(16 * 1024);

static SystemManager systemManager;

void setup() { systemManager.begin(); }

void loop() { systemManager.loop(); }
