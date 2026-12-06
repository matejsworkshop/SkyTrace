#include "http_util.h"

#include <string.h>
#include <ctype.h>
#include "esp_heap_caps.h"
#include "esp_crt_bundle.h"
#include "esp_log.h"

static const char *TAG = "http";

void http_buf_init(http_buf_t *b, size_t max)
{
    memset(b, 0, sizeof(*b));
    b->max = max;
}

void http_buf_free(http_buf_t *b)
{
    heap_caps_free(b->data);
    b->data = NULL;
    b->len = b->cap = 0;
}

static bool buf_append(http_buf_t *b, const void *d, size_t n)
{
    if (b->len + n + 1 > b->max) return false;
    if (b->len + n + 1 > b->cap) {
        size_t nc = b->cap ? b->cap : 16 * 1024;
        while (nc < b->len + n + 1) nc *= 2;
        if (nc > b->max) nc = b->max;
        char *p = heap_caps_realloc(b->data, nc, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!p) return false;
        b->data = p;
        b->cap = nc;
    }
    memcpy(b->data + b->len, d, n);
    b->len += n;
    b->data[b->len] = 0;
    return true;
}

static esp_err_t on_http_event(esp_http_client_event_t *evt)
{
    http_session_t *s = evt->user_data;
    if (evt->event_id == HTTP_EVENT_ON_DATA && s && s->buf) {
        if (!buf_append(s->buf, evt->data, evt->data_len)) {
            ESP_LOGW(TAG, "response too large / out of memory");
            return ESP_FAIL;
        }
    }
    return ESP_OK;
}

void http_session_close(http_session_t *s)
{
    if (s->client) {
        esp_http_client_cleanup(s->client);
        s->client = NULL;
    }
}

static esp_err_t http_get_once(http_session_t *s, const char *url, http_buf_t *buf, int *status);

esp_err_t http_get(http_session_t *s, const char *url, http_buf_t *buf, int *status)
{
    bool reused = s->client != NULL;
    esp_err_t err = http_get_once(s, url, buf, status);
    /* a kept-alive connection may have been closed by the server: retry once on a fresh one */
    if (err != ESP_OK && reused && (!status || *status == 0)) {
        err = http_get_once(s, url, buf, status);
    }
    return err;
}

static esp_err_t http_get_once(http_session_t *s, const char *url, http_buf_t *buf, int *status)
{
    if (status) *status = 0;
    buf->len = 0;
    if (buf->data) buf->data[0] = 0;
    s->buf = buf;

    if (!s->client) {
        esp_http_client_config_t cfg = {
            .url = url,
            .event_handler = on_http_event,
            .user_data = s,
            .user_agent = HTTP_USER_AGENT,
            .timeout_ms = 12000,
            .buffer_size = 4096,
            .buffer_size_tx = 1024,
            .crt_bundle_attach = esp_crt_bundle_attach,
            .keep_alive_enable = true,
        };
        s->client = esp_http_client_init(&cfg);
        if (!s->client) return ESP_ERR_NO_MEM;
    } else {
        esp_http_client_set_url(s->client, url);
    }

    esp_err_t err = esp_http_client_perform(s->client);
    int code = esp_http_client_get_status_code(s->client);
    if (status) *status = code;
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "GET %s failed: %s", url, esp_err_to_name(err));
        http_session_close(s);   /* start with a fresh connection next time */
        return err;
    }
    if (code != 200) {
        ESP_LOGW(TAG, "GET %s -> HTTP %d", url, code);
        return ESP_FAIL;
    }
    if (!buf->data) buf_append(buf, "", 0);
    return ESP_OK;
}

void url_encode(const char *src, char *dst, size_t dst_len)
{
    static const char hex[] = "0123456789ABCDEF";
    size_t o = 0;
    for (; *src && o + 4 < dst_len; src++) {
        unsigned char c = (unsigned char)*src;
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            dst[o++] = c;
        } else {
            dst[o++] = '%';
            dst[o++] = hex[c >> 4];
            dst[o++] = hex[c & 15];
        }
    }
    dst[o] = 0;
}
