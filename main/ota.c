#include "ota.h"

#include <string.h>
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_http_server.h"
#include "esp_ota_ops.h"
#include "esp_app_format.h"
#include "esp_app_desc.h"
#include "esp_event.h"
#include "esp_netif_types.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_https_ota.h"
#include "esp_crt_bundle.h"
#include "cJSON.h"
#include "http_util.h"

static const char *TAG = "ota";

#define MAX_BAD_CODES 5          /* wrong codes before update mode closes */
#define CHUNK         4096
#define GH_FIRST_CHECK_US (20LL * 1000000)            /* after Wi-Fi connects */
#define GH_PERIOD_US      (24LL * 3600 * 1000000)     /* then daily */

static SemaphoreHandle_t s_mtx;
static httpd_handle_t s_srv;
static ota_status_t s_st;
static int64_t s_until_us;
static int s_bad_codes;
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
    s_st.state = s_srv ? OTA_WAITING : OTA_OFF;   /* back to how it was before the update */
    s_st.percent = 0;
    unlock();
    ESP_LOGW(TAG, "update failed: %s", msg);
}

/* ------------------------------------------------------------------ web page */

static const char PAGE_HEAD[] =
    "<!DOCTYPE html><html><head><meta charset='utf-8'>"
    "<meta name='viewport' content='width=device-width,initial-scale=1'><title>SkyTrace update</title>"
    "<style>body{background:#0a0f15;color:#e6edf3;font-family:system-ui,sans-serif;display:flex;"
    "justify-content:center;padding:40px 16px}main{background:#141c25;border:1px solid #263240;"
    "border-radius:14px;padding:24px;max-width:420px;width:100%}h1{font-size:22px;margin:0 0 4px}"
    "p{color:#8b9bac;margin:4px 0 18px}label{display:block;margin:14px 0 6px;color:#8b9bac}"
    "input{width:100%;box-sizing:border-box;background:#0d1319;color:#e6edf3;border:1px solid #263240;"
    "border-radius:10px;padding:10px;font-size:16px}button{margin-top:20px;width:100%;padding:12px;"
    "border:0;border-radius:10px;background:#0284c7;color:#fff;font-size:16px;cursor:pointer}"
    "button:disabled{opacity:.5}progress{width:100%;height:10px;margin-top:18px}"
    "#msg{margin-top:12px;min-height:1.2em}</style></head><body><main>"
    "<h1>SkyTrace firmware update</h1><p>Running version ";

static const char PAGE_TAIL[] =
    "</p><label>Firmware file (build/SkyTrace.bin)</label><input type='file' id='f' accept='.bin'>"
    "<label>Code shown on the device</label><input id='c' inputmode='numeric' maxlength='6' "
    "autocomplete='off'><button id='b' onclick='go()'>Upload and install</button>"
    "<progress id='p' max='100' value='0' hidden></progress><div id='msg'></div></main><script>"
    "function go(){const f=document.getElementById('f').files[0],c=document.getElementById('c').value.trim(),"
    "m=document.getElementById('msg'),p=document.getElementById('p'),b=document.getElementById('b');"
    "if(!f){m.textContent='Choose the .bin file first.';return}"
    "if(!/^\\d{6}$/.test(c)){m.textContent='Enter the 6-digit code from the device.';return}"
    "const x=new XMLHttpRequest();x.open('POST','/update');x.setRequestHeader('X-OTA-Code',c);"
    "x.upload.onprogress=e=>{if(e.lengthComputable)p.value=e.loaded*100/e.total};"
    "x.onload=()=>{m.textContent=x.responseText;b.disabled=x.status==200;p.hidden=x.status!=200&&!p.value;"
    "m.style.color=x.status==200?'#22c55e':'#ef4444'};"
    "x.onerror=()=>{m.textContent='Connection lost. Check the device screen.';b.disabled=false};"
    "b.disabled=true;p.hidden=false;p.value=0;m.style.color='';m.textContent='Uploading...';x.send(f)}"
    "</script></body></html>";

static esp_err_t page_get(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html");
    httpd_resp_send_chunk(req, PAGE_HEAD, HTTPD_RESP_USE_STRLEN);
    httpd_resp_send_chunk(req, esp_app_get_description()->version, HTTPD_RESP_USE_STRLEN);
    httpd_resp_send_chunk(req, PAGE_TAIL, HTTPD_RESP_USE_STRLEN);
    return httpd_resp_send_chunk(req, NULL, 0);
}

/* ------------------------------------------------------------------ upload */

static esp_err_t reply(httpd_req_t *req, const char *status, const char *msg)
{
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "text/plain");
    return httpd_resp_sendstr(req, msg);
}

/* the image must be an app for this chip built from this project */
static const char *check_image(const uint8_t *d, size_t n, char *version, size_t vlen)
{
    const size_t desc_off = sizeof(esp_image_header_t) + sizeof(esp_image_segment_header_t);
    if (n < desc_off + sizeof(esp_app_desc_t)) return "File too small";
    const esp_image_header_t *h = (const esp_image_header_t *)d;
    if (h->magic != ESP_IMAGE_HEADER_MAGIC) return "Not an ESP32 firmware image (use build/SkyTrace.bin)";
    if (h->chip_id != CONFIG_IDF_FIRMWARE_CHIP_ID) return "Firmware is for a different chip";
    esp_app_desc_t desc;
    memcpy(&desc, d + desc_off, sizeof(desc));
    if (desc.magic_word != ESP_APP_DESC_MAGIC_WORD) return "Not an application image";
    if (strncmp(desc.project_name, esp_app_get_description()->project_name, sizeof(desc.project_name)) != 0)
        return "Firmware is not a SkyTrace build";
    strlcpy(version, desc.version, vlen);
    return NULL;
}

static esp_err_t update_post(httpd_req_t *req)
{
    char code[8] = "";
    httpd_req_get_hdr_value_str(req, "X-OTA-Code", code, sizeof(code));
    lock();
    bool busy = s_st.state != OTA_WAITING;
    bool ok_code = !busy && strcmp(code, s_st.code) == 0;
    if (!busy && !ok_code) s_bad_codes++;
    bool lockout = s_bad_codes >= MAX_BAD_CODES;
    unlock();
    if (busy) return reply(req, "409 Conflict", "Update mode is off or an update is already running.");
    if (!ok_code) {
        if (lockout) {
            /* can't stop the server from its own handler: expire the window, the UI closes it */
            lock();
            s_until_us = 0;
            unlock();
            return reply(req, "403 Forbidden", "Wrong code too many times. Update mode was turned off.");
        }
        return reply(req, "403 Forbidden", "Wrong code. Use the 6-digit code shown on the device.");
    }

    const esp_partition_t *part = esp_ota_get_next_update_partition(NULL);
    size_t total = req->content_len;
    if (!part) return reply(req, "500 Internal Server Error", "No OTA partition. Flash once over USB first.");
    if (total == 0 || total > part->size) return reply(req, "400 Bad Request", "Firmware size is not valid.");

    uint8_t *buf = heap_caps_malloc(CHUNK, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!buf) return reply(req, "500 Internal Server Error", "Out of memory.");

    lock();
    s_st.state = OTA_RECEIVING;
    s_st.percent = 0;
    s_st.new_version[0] = 0;
    unlock();
    ESP_LOGI(TAG, "receiving %u bytes into %s", (unsigned)total, part->label);

    esp_ota_handle_t h = 0;
    const char *err = NULL;
    size_t got = 0;
    bool begun = false;
    while (got < total && !err) {
        /* fill the whole chunk so the first one holds the image header for checking */
        size_t want = total - got < CHUNK ? total - got : CHUNK, fill = 0;
        while (fill < want) {
            int r = httpd_req_recv(req, (char *)buf + fill, want - fill);
            if (r == HTTPD_SOCK_ERR_TIMEOUT) continue;
            if (r <= 0) {
                err = "Upload interrupted";
                break;
            }
            fill += r;
        }
        if (err) break;
        if (!begun) {
            char ver[32];
            err = check_image(buf, fill, ver, sizeof(ver));
            if (err) break;
            lock();
            strlcpy(s_st.new_version, ver, sizeof(s_st.new_version));
            unlock();
            if (esp_ota_begin(part, OTA_WITH_SEQUENTIAL_WRITES, &h) != ESP_OK) {
                err = "Could not prepare the flash";
                break;
            }
            begun = true;
        }
        if (esp_ota_write(h, buf, fill) != ESP_OK) {
            err = "Writing to flash failed";
            break;
        }
        got += fill;
        lock();
        s_st.percent = (int)(got * 100 / total);
        unlock();
    }
    heap_caps_free(buf);

    if (!err) {
        esp_err_t e = esp_ota_end(h);   /* verifies the image checksum / hash */
        begun = false;
        if (e == ESP_ERR_OTA_VALIDATE_FAILED) err = "Image is corrupted (validation failed)";
        else if (e != ESP_OK) err = "Finishing the update failed";
        else if (esp_ota_set_boot_partition(part) != ESP_OK) err = "Could not select the new firmware";
    }
    if (begun) esp_ota_abort(h);
    if (err) {
        set_error(err);
        return reply(req, "400 Bad Request", err);
    }

    lock();
    s_st.state = OTA_DONE;
    s_st.percent = 100;
    unlock();
    ESP_LOGI(TAG, "update installed, restarting");
    reply(req, "200 OK", "Update installed. The device is restarting.");
    vTaskDelay(pdMS_TO_TICKS(1500));   /* let the reply and the on-screen message go out */
    esp_restart();
    return ESP_OK;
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

/* latest release -> version and asset URL; returns an error text or NULL */
static const char *gh_fetch_latest(char *version, size_t vlen, char *url, size_t ulen)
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
    const char *err = gh_fetch_latest(ver, sizeof(ver), url, sizeof(url));
    if (err) {
        gh_result(OTA_GH_ERROR, err);
    } else {
        bool newer = is_newer(ver, esp_app_get_description()->version);
        lock();
        strlcpy(s_st.gh_version, ver, sizeof(s_st.gh_version));
        strlcpy(s_gh_url, url, sizeof(s_gh_url));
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

void ota_github_check(bool install)
{
    gh_start(install, false);
}

static void gh_timer_cb(void *arg)
{
    gh_start(false, true);
    esp_timer_start_once(s_gh_timer, GH_PERIOD_US);
}

/* ------------------------------------------------------------------ control */

bool ota_start(void)
{
    if (s_srv) return true;
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.stack_size = 8192;
    cfg.recv_wait_timeout = 15;
    cfg.max_uri_handlers = 4;
    if (httpd_start(&s_srv, &cfg) != ESP_OK) {
        s_srv = NULL;
        return false;
    }
    static const httpd_uri_t get = { .uri = "/", .method = HTTP_GET, .handler = page_get };
    static const httpd_uri_t post = { .uri = "/update", .method = HTTP_POST, .handler = update_post };
    httpd_register_uri_handler(s_srv, &get);
    httpd_register_uri_handler(s_srv, &post);

    lock();
    snprintf(s_st.code, sizeof(s_st.code), "%06lu", (unsigned long)(esp_random() % 1000000));
    s_st.state = OTA_WAITING;
    s_st.percent = 0;
    s_bad_codes = 0;
    s_until_us = esp_timer_get_time() + (int64_t)OTA_WINDOW_S * 1000000;
    unlock();
    ESP_LOGI(TAG, "update mode on");
    return true;
}

void ota_stop(void)
{
    lock();
    bool receiving = s_st.state == OTA_RECEIVING || s_st.state == OTA_DONE;
    unlock();
    if (receiving || !s_srv) return;   /* never cut off a running update */
    httpd_stop(s_srv);
    s_srv = NULL;
    lock();
    s_st.state = OTA_OFF;
    s_st.code[0] = 0;
    unlock();
    ESP_LOGI(TAG, "update mode off");
}

void ota_get_status(ota_status_t *out)
{
    lock();
    bool expired = s_st.state == OTA_WAITING && esp_timer_get_time() >= s_until_us;
    unlock();
    if (expired) ota_stop();
    lock();
    *out = s_st;
    out->secs_left = s_st.state == OTA_WAITING ? (int)((s_until_us - esp_timer_get_time()) / 1000000) : 0;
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
    /* first automatic GitHub check shortly after connecting (later ones run daily) */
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
