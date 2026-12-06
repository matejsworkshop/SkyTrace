#pragma once
#include <stddef.h>
#include "esp_err.h"
#include "esp_http_client.h"

#define HTTP_USER_AGENT "SkyTrace/1.0 (ESP32-S3 hobby flight tracker)"

typedef struct {
    char *data;     /* PSRAM, always NUL terminated */
    size_t len;
    size_t cap;
    size_t max;     /* hard limit */
} http_buf_t;

/* A reusable HTTPS session (keeps the TLS connection alive between requests to the same host). */
typedef struct {
    esp_http_client_handle_t client;
    http_buf_t *buf;
} http_session_t;

void http_buf_init(http_buf_t *b, size_t max);
void http_buf_free(http_buf_t *b);

/* GET url into buf (buf is reset first). Returns ESP_OK only on HTTP 200. */
esp_err_t http_get(http_session_t *s, const char *url, http_buf_t *buf, int *status);
void http_session_close(http_session_t *s);

/* URL-encode src into dst */
void url_encode(const char *src, char *dst, size_t dst_len);
