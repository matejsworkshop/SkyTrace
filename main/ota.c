#include "ota.h"

#include <string.h>
#include <strings.h>
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_ota_ops.h"
#include "esp_app_desc.h"
#include "esp_event.h"
#include "esp_netif_types.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_https_ota.h"
#include "esp_crt_bundle.h"
#include "cJSON.h"
#include "http_util.h"

static const char *TAG = "ota";

#define GH_FIRST_CHECK_US (3LL * 1000000)             /* after Wi-Fi first connects (power-on check) */
#define GH_PERIOD_US      (24LL * 3600 * 1000000)     /* then daily */

static SemaphoreHandle_t s_mtx;
static ota_status_t s_st;
static TaskHandle_t s_gh_task;
static esp_timer_handle_t s_gh_timer;
static char s_gh_url[256];         /* download URL of the newer release asset */

static void lock(void) { xSemaphoreTake(s_mtx, portMAX_DELAY); }
static void unlock(void) { xSemaphoreGive(s_mtx); }

static void set_error(const char *msg)
{
    lock();
    strlcpy(s_st.error, msg, sizeof(s_st.error));
    s_st.error_seq++;
    s_st.state = OTA_IDLE;
    s_st.percent = 0;
    unlock();
    ESP_LOGW(TAG, "update failed: %s", msg);
}

/* ------------------------------------------------------------------ GitHub releases */

const char *ota_github_repo(void)
{
    return CONFIG_SKYTRACE_GITHUB_REPO;
}

/* "v1.2.3" / "1.2.3-beta" -> 1, 2, 3; false if it doesn't start with a number */
static bool parse_version(const char *v, int out[3])
{
    if (*v == 'v' || *v == 'V') v++;
    out[0] = out[1] = out[2] = 0;
    return sscanf(v, "%d.%d.%d", &out[0], &out[1], &out[2]) >= 1;
}

static bool is_newer(const char *latest, const char *current)
{
    int a[3], b[3];
    if (!parse_version(latest, a)) return false;
    if (!parse_version(current, b)) return true;    /* unversioned local build */
    for (int i = 0; i < 3; i++) {
        if (a[i] != b[i]) return a[i] > b[i];
    }
    return false;
}

static void gh_result(ota_gh_state_t st, const char *msg)
{
    lock();
    s_st.gh_state = st;
    strlcpy(s_st.gh_msg, msg ? msg : "", sizeof(s_st.gh_msg));
    s_st.gh_seq++;
    unlock();
    if (st == OTA_GH_ERROR) ESP_LOGW(TAG, "GitHub: %s", msg);
}

/* release notes (Markdown) -> short plain text: bullets as "•", headings and boilerplate dropped */
static void notes_plain(const char *md, char *out, size_t len)
{
    size_t n = 0;
    out[0] = 0;
    while (*md && n + 4 < len) {
        const char *end = strchr(md, '\n');
        size_t ll = end ? (size_t)(end - md) : strlen(md);
        char line[200];
        size_t k = ll < sizeof(line) - 1 ? ll : sizeof(line) - 1;
        memcpy(line, md, k);
        line[k] = 0;
        md += ll + (end ? 1 : 0);
        while (k && (line[k - 1] == '\r' || line[k - 1] == ' ')) line[--k] = 0;
        const char *t = line;
        int indent = 0;
        while (*t == ' ') { t++; indent++; }
        if (!*t || strncmp(t, "**Full Changelog**", 18) == 0 || strncasecmp(t, "Co-Authored-By", 14) == 0 ||
            strncmp(t, "## What's Changed", 17) == 0) continue;
        while (*t == '#') t++;
        while (*t == ' ') t++;
        char item[220];
        if ((t[0] == '-' || t[0] == '*') && t[1] == ' ') snprintf(item, sizeof(item), "%s%s", indent ? "    - " : "• ", t + 2);
        else snprintf(item, sizeof(item), "%s", t);
        size_t il = strlen(item);
        if (n + il + 2 >= len) {
            strlcat(out, "…", len);
            return;
        }
        if (n) out[n++] = '\n';
        memcpy(out + n, item, il + 1);
        n += il;
    }
}

/* latest release -> version, notes and asset URL; returns an error text or NULL */
static const char *gh_fetch_latest(char *version, size_t vlen, char *url, size_t ulen, char *notes, size_t nlen)
{
    char api[160];
    snprintf(api, sizeof(api), "https://api.github.com/repos/%s/releases/latest", CONFIG_SKYTRACE_GITHUB_REPO);
    http_session_t sess = { 0 };
    http_buf_t buf;
    http_buf_init(&buf, 1024 * 1024);      /* release info: notes + asset list, freed right after */
    int status = 0;
    esp_err_t err = http_get(&sess, api, &buf, &status);
    http_session_close(&sess);
    const char *res = NULL;
    if (err != ESP_OK) {
        if (status == 404) res = "No release found (or the repository is private)";
        else if (status == 403 || status == 429) res = "GitHub rate limit, try again later";
        else res = status ? "GitHub request failed" : "GitHub unreachable";
        http_buf_free(&buf);
        return res;
    }
    cJSON *root = cJSON_ParseWithLength(buf.data, buf.len);
    http_buf_free(&buf);
    if (!root) return "Unexpected reply from GitHub";

    const cJSON *tag = cJSON_GetObjectItemCaseSensitive(root, "tag_name");
    if (!cJSON_IsString(tag)) res = "Release has no version tag";
    else strlcpy(version, tag->valuestring[0] == 'v' ? tag->valuestring + 1 : tag->valuestring, vlen);

    const cJSON *body = cJSON_GetObjectItemCaseSensitive(root, "body");
    notes[0] = 0;
    if (cJSON_IsString(body) && body->valuestring) notes_plain(body->valuestring, notes, nlen);

    url[0] = 0;
    const cJSON *a;
    cJSON_ArrayForEach(a, cJSON_GetObjectItemCaseSensitive(root, "assets")) {
        const cJSON *name = cJSON_GetObjectItemCaseSensitive(a, "name");
        const cJSON *dl = cJSON_GetObjectItemCaseSensitive(a, "browser_download_url");
        if (cJSON_IsString(name) && cJSON_IsString(dl) && strcmp(name->valuestring, CONFIG_SKYTRACE_GITHUB_ASSET) == 0) {
            strlcpy(url, dl->valuestring, ulen);
            break;
        }
    }
    if (!res && !url[0]) res = "Release has no " CONFIG_SKYTRACE_GITHUB_ASSET;
    cJSON_Delete(root);
    return res;
}

/* download and install; only returns on failure (restarts on success) */
static const char *gh_install(const char *url)
{
    esp_http_client_config_t http = {
        .url = url,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .user_agent = HTTP_USER_AGENT,
        .timeout_ms = 15000,
        .buffer_size = 4096,       /* GitHub redirects to a long download URL */
        .buffer_size_tx = 2048,
        .keep_alive_enable = true,
    };
    esp_https_ota_config_t cfg = { .http_config = &http };
    esp_https_ota_handle_t h = NULL;
    if (esp_https_ota_begin(&cfg, &h) != ESP_OK) return "Download failed";

    const char *res = NULL;
    esp_app_desc_t desc;
    if (esp_https_ota_get_img_desc(h, &desc) != ESP_OK) res = "Not a firmware image";
    else if (strncmp(desc.project_name, esp_app_get_description()->project_name, sizeof(desc.project_name)) != 0)
        res = "Firmware is not a SkyTrace build";
    if (!res) {
        lock();
        strlcpy(s_st.new_version, desc.version, sizeof(s_st.new_version));
        unlock();
        int total = esp_https_ota_get_image_size(h);
        esp_err_t e;
        while ((e = esp_https_ota_perform(h)) == ESP_ERR_HTTPS_OTA_IN_PROGRESS) {
            int got = esp_https_ota_get_image_len_read(h);
            lock();
            s_st.percent = total > 0 ? got * 100 / total : 0;
            unlock();
        }
        if (e != ESP_OK || !esp_https_ota_is_complete_data_received(h)) res = "Download interrupted";
    }
    if (res) {
        esp_https_ota_abort(h);
        return res;
    }
    esp_err_t e = esp_https_ota_finish(h);   /* verifies the image and selects it for the next boot */
    if (e == ESP_ERR_OTA_VALIDATE_FAILED) return "Image is corrupted (validation failed)";
    if (e != ESP_OK) return "Finishing the update failed";

    lock();
    s_st.state = OTA_DONE;
    s_st.percent = 100;
    unlock();
    ESP_LOGI(TAG, "GitHub update installed, restarting");
    vTaskDelay(pdMS_TO_TICKS(1500));
    esp_restart();
    return NULL;
}

static void gh_task(void *arg)
{
    bool install = (intptr_t)arg & 1, autochk = (intptr_t)arg & 2;
    lock();
    s_st.gh_state = OTA_GH_CHECKING;
    s_st.gh_auto = autochk;
    unlock();

    char ver[32] = "", url[sizeof(s_gh_url)];
    char *notes = heap_caps_malloc(sizeof(s_st.gh_notes), MALLOC_CAP_SPIRAM);
    if (!notes) {
        gh_result(OTA_GH_ERROR, "Out of memory");
        lock();
        s_gh_task = NULL;
        unlock();
        vTaskDelete(NULL);
        return;
    }
    const char *err = gh_fetch_latest(ver, sizeof(ver), url, sizeof(url), notes, sizeof(s_st.gh_notes));
    if (err) {
        gh_result(OTA_GH_ERROR, err);
    } else {
        bool newer = is_newer(ver, esp_app_get_description()->version);
        lock();
        strlcpy(s_st.gh_version, ver, sizeof(s_st.gh_version));
        strlcpy(s_gh_url, url, sizeof(s_gh_url));
        strlcpy(s_st.gh_notes, notes, sizeof(s_st.gh_notes));
        unlock();
        ESP_LOGI(TAG, "GitHub latest %s (%s)", ver, newer ? "newer" : "not newer");
        gh_result(newer ? OTA_GH_AVAILABLE : OTA_GH_UP_TO_DATE, NULL);

        if (newer && install) {
            lock();
            bool busy = s_st.state == OTA_RECEIVING || s_st.state == OTA_DONE;
            if (!busy) {
                s_st.state = OTA_RECEIVING;
                s_st.percent = 0;
                s_st.new_version[0] = 0;
            }
            unlock();
            if (!busy) {
                const char *e = gh_install(url);
                if (e) {
                    set_error(e);
                    gh_result(OTA_GH_AVAILABLE, NULL);
                }
            }
        }
    }
    heap_caps_free(notes);
    lock();
    s_gh_task = NULL;
    unlock();
    vTaskDelete(NULL);
}

static void gh_start(bool install, bool autochk)
{
    if (!CONFIG_SKYTRACE_GITHUB_REPO[0]) return;
    lock();
    bool running = s_gh_task != NULL;
    if (!running) {
        /* placeholder so a second call can't start another task before this one exists */
        s_gh_task = (TaskHandle_t)1;
    }
    unlock();
    if (running) return;
    TaskHandle_t t;
    if (xTaskCreatePinnedToCore(gh_task, "gh_ota", 8192, (void *)(intptr_t)((install ? 1 : 0) | (autochk ? 2 : 0)),
                                2, &t, 0) != pdPASS) {
        lock();
        s_gh_task = NULL;
        unlock();
        gh_result(OTA_GH_ERROR, "Out of memory");
        return;
    }
    lock();
    if (s_gh_task == (TaskHandle_t)1) s_gh_task = t;
    unlock();
}

void ota_debug_fake_release(void)
{
    static const char md[] = "- Radar uses the adsb.fi v3 API\r\n- Watchlist alerts, aircraft photos and flight trails\r\n"
                             "  - Photos from airport-data.com\r\n- Idle clock screen\r\n\r\n"
                             "**Full Changelog**: https://example.invalid/compare/v1.2.0...v9.9.9";
    lock();
    s_st.gh_state = OTA_GH_AVAILABLE;
    strlcpy(s_st.gh_version, "9.9.9", sizeof(s_st.gh_version));
    notes_plain(md, s_st.gh_notes, sizeof(s_st.gh_notes));
    s_st.gh_auto = true;
    s_st.gh_seq++;
    unlock();
}

void ota_github_check(bool install)
{
    gh_start(install, false);
}

static void gh_timer_cb(void *arg)
{
    gh_start(false, true);
    esp_timer_start_once(s_gh_timer, GH_PERIOD_US);
}

void ota_get_status(ota_status_t *out)
{
    lock();
    *out = s_st;
    unlock();
}

/* a new firmware proves itself by reaching Wi-Fi; until then the bootloader may roll it back */
static void on_got_ip(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    esp_ota_img_states_t st;
    if (esp_ota_get_state_partition(esp_ota_get_running_partition(), &st) == ESP_OK &&
        st == ESP_OTA_IMG_PENDING_VERIFY) {
        esp_ota_mark_app_valid_cancel_rollback();
        ESP_LOGI(TAG, "new firmware confirmed");
    }
    /* power-on check right after the first connection; later ones run daily */
    if (s_gh_timer && !esp_timer_is_active(s_gh_timer)) esp_timer_start_once(s_gh_timer, GH_FIRST_CHECK_US);
}

void ota_init(void)
{
    s_mtx = xSemaphoreCreateMutex();
    const esp_partition_t *run = esp_ota_get_running_partition();
    ESP_LOGI(TAG, "running %s from %s", esp_app_get_description()->version, run ? run->label : "?");
    if (CONFIG_SKYTRACE_GITHUB_REPO[0]) {
        s_st.gh_state = OTA_GH_IDLE;
        const esp_timer_create_args_t ta = { .callback = gh_timer_cb, .name = "gh_ota" };
        esp_timer_create(&ta, &s_gh_timer);
    }
    esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_got_ip, NULL);
}
