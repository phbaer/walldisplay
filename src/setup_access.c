/* The setup code protects a configured panel: whoever stands in front of it can
 * read the setup network's password, but not this code. */
#include "walldisplay/setup_access.h"

#include "walldisplay/app_config.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"

#include <ctype.h>
#include <stdint.h>
#include <string.h>

#define WRONG_CODES_PER_MINUTE 5
#define MINUTE_US (60LL * 1000LL * 1000LL)

static const char *TAG = "setup_access";
static char s_code[SETUP_CODE_LEN + 1];
static char s_session[SETUP_SESSION_LEN + 1];
static int s_wrong_codes;
static int64_t s_window_us;

/* Twelve symbols from a 31-character alphabet without look-alikes give about 59 bits. */
void setup_access_random_code(char code[SETUP_CODE_LEN + 1]) {
    static const char alphabet[] = "abcdefghjkmnpqrstuvwxyz23456789";
    const unsigned symbols = sizeof(alphabet) - 1;
    size_t out = 0;
    while (out < SETUP_CODE_LEN) {
        if (out == 4 || out == 9) { code[out++] = '-'; continue; }
        uint8_t value;
        esp_fill_random(&value, sizeof(value));
        /* Reject the tail of the byte range so every symbol is equally likely. */
        if (value >= 256U - 256U % symbols) continue;
        code[out++] = alphabet[value % symbols];
    }
    code[out] = '\0';
}

esp_err_t setup_access_init(void) {
    if (app_config_get_setup_code(s_code, sizeof(s_code)) == ESP_OK && strlen(s_code) == SETUP_CODE_LEN) return ESP_OK;
    setup_access_random_code(s_code);
    const esp_err_t err = app_config_set_setup_code(s_code);
    if (err != ESP_OK) {
        /* Without a stored code the setup page offers only to erase the panel. */
        ESP_LOGE(TAG, "Could not store the setup code: %s", esp_err_to_name(err));
        s_code[0] = '\0';
    }
    return err;
}

bool setup_access_code_required(void) { return app_config_get_networks()->count > 0; }

const char *setup_access_code(void) { return s_code; }

static bool equal(const char *a, const char *b, size_t length) {
    unsigned char difference = 0;
    for (size_t i = 0; i < length; ++i) difference |= (unsigned char)(a[i] ^ b[i]);
    return difference == 0;
}

/* Accept the code in capitals and without its dashes. */
static bool code_matches(const char *typed) {
    char normalized[SETUP_CODE_LEN + 1] = {0};
    size_t out = 0;
    for (; *typed != '\0'; ++typed) {
        if (*typed == '-' || *typed == ' ') continue;
        if (out == 4 || out == 9) normalized[out++] = '-';
        if (out >= SETUP_CODE_LEN) return false;
        normalized[out++] = (char)tolower((unsigned char)*typed);
    }
    return s_code[0] != '\0' && equal(normalized, s_code, SETUP_CODE_LEN);
}

setup_unlock_t setup_access_unlock(const char *typed, char session[SETUP_SESSION_LEN + 1]) {
    const int64_t now = esp_timer_get_time();
    if (now - s_window_us > MINUTE_US) {
        s_window_us = now;
        s_wrong_codes = 0;
    }
    if (s_wrong_codes >= WRONG_CODES_PER_MINUTE) return SETUP_TRY_LATER;
    if (!code_matches(typed)) {
        ++s_wrong_codes;
        return SETUP_WRONG_CODE;
    }
    uint8_t random[SETUP_SESSION_LEN / 2];
    esp_fill_random(random, sizeof(random));
    for (size_t i = 0; i < sizeof(random); ++i) {
        s_session[2 * i] = "0123456789abcdef"[random[i] >> 4];
        s_session[2 * i + 1] = "0123456789abcdef"[random[i] & 15];
    }
    s_session[SETUP_SESSION_LEN] = '\0';
    memcpy(session, s_session, sizeof(s_session));
    return SETUP_UNLOCKED;
}

bool setup_access_session_valid(const char *session) {
    return s_session[0] != '\0' && strlen(session) == SETUP_SESSION_LEN && equal(session, s_session, SETUP_SESSION_LEN);
}

void setup_access_end_session(void) { memset(s_session, 0, sizeof(s_session)); }
