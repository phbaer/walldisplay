#pragma once

#include "esp_err.h"
#include <stdbool.h>
#include <stddef.h>

/** Length of a code from setup_access_random_code(), without the terminator. */
#define SETUP_CODE_LEN 14
#define SETUP_SESSION_LEN 32

typedef enum { SETUP_UNLOCKED, SETUP_WRONG_CODE, SETUP_TRY_LATER } setup_unlock_t;

/** Fill code with three groups of four random symbols. Call after the radio has
 * started, because the hardware generator is only then truly random. */
void setup_access_random_code(char code[SETUP_CODE_LEN + 1]);
/** Load the setup code, or create one on a panel that has none. */
esp_err_t setup_access_init(void);
/** Whether changing the settings needs the setup code. Only a panel without any
 * Wi-Fi network is open: it has nothing to protect yet. */
bool setup_access_code_required(void);
/** Return the setup code, or "" if it is unavailable. */
const char *setup_access_code(void);
/** Check a typed code and start a session. Five wrong codes in a minute block
 * further attempts until the minute is over. */
setup_unlock_t setup_access_unlock(const char *typed, char session[SETUP_SESSION_LEN + 1]);
bool setup_access_session_valid(const char *session);
void setup_access_end_session(void);
