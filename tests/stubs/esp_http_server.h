#pragma once
/* The part of ESP-IDF's HTTP server that the setup page uses. */
#include "esp_err.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>
#define HTTPD_RESP_USE_STRLEN -1
#define HTTPD_DEFAULT_CONFIG() {0}
typedef void *httpd_handle_t;
typedef enum { HTTP_GET, HTTP_POST } httpd_method_t;
typedef enum { HTTPD_400_BAD_REQUEST = 400, HTTPD_413_CONTENT_TOO_LARGE = 413, HTTPD_500_INTERNAL_SERVER_ERROR = 500 } httpd_err_code_t;
typedef struct { size_t content_len; } httpd_req_t;
typedef struct { unsigned ctrl_port, stack_size, max_uri_handlers; } httpd_config_t;
typedef struct { const char *uri; httpd_method_t method; esp_err_t (*handler)(httpd_req_t *); } httpd_uri_t;
esp_err_t httpd_start(httpd_handle_t *server, const httpd_config_t *config);
esp_err_t httpd_stop(httpd_handle_t server);
esp_err_t httpd_register_uri_handler(httpd_handle_t server, const httpd_uri_t *uri);
int httpd_req_to_sockfd(httpd_req_t *req);
int httpd_req_recv(httpd_req_t *req, char *buffer, size_t size);
size_t httpd_req_get_hdr_value_len(httpd_req_t *req, const char *name);
esp_err_t httpd_req_get_hdr_value_str(httpd_req_t *req, const char *name, char *value, size_t size);
esp_err_t httpd_req_get_cookie_val(httpd_req_t *req, const char *name, char *value, size_t *size);
esp_err_t httpd_query_key_value(const char *query, const char *key, char *value, size_t size);
esp_err_t httpd_resp_set_status(httpd_req_t *req, const char *status);
esp_err_t httpd_resp_set_type(httpd_req_t *req, const char *type);
esp_err_t httpd_resp_set_hdr(httpd_req_t *req, const char *name, const char *value);
esp_err_t httpd_resp_send(httpd_req_t *req, const char *body, ssize_t length);
esp_err_t httpd_resp_send_err(httpd_req_t *req, httpd_err_code_t code, const char *message);
esp_err_t httpd_resp_sendstr_chunk(httpd_req_t *req, const char *text);
