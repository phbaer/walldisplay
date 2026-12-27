#include "walldisplay/setup_access.h"

#include "walldisplay/app_config.h"
#include "esp_random.h"
#include "esp_timer.h"

#include <assert.h>
#include <ctype.h>
#include <string.h>

static char stored[32];
static bool storage_fails;
static wifi_networks_t networks;
static int64_t now_us = 1;
static unsigned random_bytes;

int64_t esp_timer_get_time(void) { return now_us; }
void esp_fill_random(void *buffer, size_t length) {
    /* Start in the rejected tail, then walk the whole accepted range. */
    static uint8_t next = 248;
    for (size_t i = 0; i < length; ++i, ++random_bytes) {
        ((uint8_t *)buffer)[i] = next;
        next = (uint8_t)(next + 37);
    }
}
const wifi_networks_t *app_config_get_networks(void) { return &networks; }
esp_err_t app_config_get_setup_code(char *code, size_t size) {
    if (stored[0] == '\0') return ESP_ERR_NVS_NOT_FOUND;
    assert(strlen(stored) < size);
    strcpy(code, stored);
    return ESP_OK;
}
esp_err_t app_config_set_setup_code(const char *code) {
    if (storage_fails) return ESP_FAIL;
    strcpy(stored, code);
    return ESP_OK;
}

int main(void) {
    char session[SETUP_SESSION_LEN + 1] = "", first[SETUP_CODE_LEN + 1];

    /* Nothing works, not even an empty code, while no code could be stored. */
    storage_fails = true;
    assert(setup_access_init() != ESP_OK && setup_access_unlock("", session) == SETUP_WRONG_CODE);
    assert(!setup_access_session_valid(session));
    storage_fails = false;

    assert(setup_access_init() == ESP_OK && random_bytes > 12);
    strcpy(first, setup_access_code());
    assert(strlen(first) == SETUP_CODE_LEN);
    for (size_t i = 0; i < SETUP_CODE_LEN; ++i) {
        if (i == 4 || i == 9) assert(first[i] == '-');
        else assert(strchr("abcdefghjkmnpqrstuvwxyz23456789", first[i]) != NULL);
    }
    assert(setup_access_init() == ESP_OK && strcmp(first, setup_access_code()) == 0);

    assert(!setup_access_code_required());
    networks.count = 1;
    assert(setup_access_code_required());

    now_us += 61000000;
    char typed[SETUP_CODE_LEN + 3];
    size_t out = 0;
    for (size_t i = 0; i < SETUP_CODE_LEN; ++i) if (first[i] != '-') typed[out++] = (char)toupper((unsigned char)first[i]);
    typed[out] = '\0';
    assert(setup_access_unlock(typed, session) == SETUP_UNLOCKED && setup_access_session_valid(session));
    typed[out++] = 'a';
    typed[out] = '\0';
    assert(setup_access_unlock(typed, session) == SETUP_WRONG_CODE);
    assert(setup_access_unlock("", session) == SETUP_WRONG_CODE);
    assert(!setup_access_session_valid("") && !setup_access_session_valid(first));

    /* After five wrong codes even the right one has to wait. */
    for (int i = 0; i < 3; ++i) assert(setup_access_unlock("aaaa-aaaa-aaaa", session) == SETUP_WRONG_CODE);
    assert(setup_access_unlock(first, session) == SETUP_TRY_LATER);
    now_us += 61000000;
    char second[SETUP_SESSION_LEN + 1];
    assert(setup_access_unlock(first, second) == SETUP_UNLOCKED && strcmp(session, second) != 0);
    assert(!setup_access_session_valid(session) && setup_access_session_valid(second));
    setup_access_end_session();
    assert(!setup_access_session_valid(second));
    return 0;
}
