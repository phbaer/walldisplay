#pragma once
#include "lwip/ip_addr.h"
void esp_sntp_setservername(unsigned char slot, const char *server);
const char *esp_sntp_getservername(unsigned char slot);
const ip_addr_t *esp_sntp_getserver(unsigned char slot);
uint8_t esp_sntp_getreachability(uint8_t slot);
