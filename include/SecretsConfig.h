// Selects include/secrets.h when present, otherwise the offline template.
#pragma once

#if __has_include("secrets.h")
#include "secrets.h"
#define HCD_SECRETS_PRESENT 1
#else
#include "secrets.example.h"
#define HCD_SECRETS_PRESENT 0
#endif
