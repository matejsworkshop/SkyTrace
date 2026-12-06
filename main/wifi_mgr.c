#include "wifi_mgr.h"

#include <string.h>
#include <time.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/timers.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_log.h"

static const char *TAG = "wifi";

static SemaphoreHandle_t s_mtx;
static esp_netif_t *s_netif;
static volatile wifi_state_t s_state = WIFI_STATE_NO_CONFIG;
static volatile bool s_scanning;
static volatile bool s_has_config;
static int s_fail_count;
static char s_ip[16];
static wifi_ap_t s_scan[WIFI_SCAN_MAX];
static int s_scan_count;
static uint32_t s_scan_version;
static TimerHandle_t s_retry_timer;
static bool s_sntp_started;

static void retry_cb(TimerHandle_t t)
{
    if (s_has_config && !s_scanning && s_state != WIFI_STATE_CONNECTED) {
        s_state = WIFI_STATE_CONNECTING;
        esp_wifi_connect();
    }
}

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT) {
        switch (id) {
        case WIFI_EVENT_STA_START:
            if (s_has_config) {
                s_state = WIFI_STATE_CONNECTING;
                esp_wifi_connect();
            }
            break;
        case WIFI_EVENT_STA_DISCONNECTED: {
            wifi_event_sta_disconnected_t *d = data;
            ESP_LOGW(TAG, "disconnected (reason %d)", d ? d->reason : -1);
            s_ip[0] = 0;
            if (!s_has_config) {
                s_state = WIFI_STATE_NO_CONFIG;
                break;
            }
            s_fail_count++;
            s_state = s_fail_count >= 3 ? WIFI_STATE_FAILED : WIFI_STATE_CONNECTING;
            /* back off: quick retries first, then every 15 s */
            xTimerChangePeriod(s_retry_timer, pdMS_TO_TICKS(s_fail_count < 3 ? 1000 : 15000), 0);
            xTimerStart(s_retry_timer, 0);
            break;
        }
        case WIFI_EVENT_SCAN_DONE: {
            uint16_t n = WIFI_SCAN_MAX;
            wifi_ap_record_t *recs = calloc(WIFI_SCAN_MAX, sizeof(wifi_ap_record_t));
            if (recs && esp_wifi_scan_get_ap_records(&n, recs) == ESP_OK) {
                xSemaphoreTake(s_mtx, portMAX_DELAY);
                s_scan_count = 0;
                for (int i = 0; i < n; i++) {
                    if (!recs[i].ssid[0]) continue;
                    bool dup = false;
                    for (int j = 0; j < s_scan_count; j++) {
                        if (strcmp(s_scan[j].ssid, (const char *)recs[i].ssid) == 0) { dup = true; break; }
                    }
                    if (dup) continue;
                    wifi_ap_t *ap = &s_scan[s_scan_count++];
                    strlcpy(ap->ssid, (const char *)recs[i].ssid, sizeof(ap->ssid));
                    ap->rssi = recs[i].rssi;
                    ap->secure = recs[i].authmode != WIFI_AUTH_OPEN;
                }
                s_scan_version++;
                xSemaphoreGive(s_mtx);
            } else {
                esp_wifi_clear_ap_list();
            }
            free(recs);
            s_scanning = false;
            if (s_has_config && s_state != WIFI_STATE_CONNECTED) {
                xTimerChangePeriod(s_retry_timer, pdMS_TO_TICKS(500), 0);
                xTimerStart(s_retry_timer, 0);
            }
            break;
        }
        default:
            break;
        }
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *e = data;
        snprintf(s_ip, sizeof(s_ip), IPSTR, IP2STR(&e->ip_info.ip));
        ESP_LOGI(TAG, "connected, IP %s", s_ip);
        s_fail_count = 0;
        s_state = WIFI_STATE_CONNECTED;
        if (!s_sntp_started) {
            esp_sntp_config_t cfg = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
            esp_netif_sntp_init(&cfg);
            s_sntp_started = true;
        }
    }
}

void wifi_mgr_init(void)
{
    s_mtx = xSemaphoreCreateMutex();
    s_retry_timer = xTimerCreate("wifi_retry", pdMS_TO_TICKS(1000), pdFALSE, NULL, retry_cb);

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    s_netif = esp_netif_create_default_wifi_sta();
    esp_netif_set_hostname(s_netif, "skytrace");

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event, NULL));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_start());
    esp_wifi_set_ps(WIFI_PS_MIN_MODEM);
}

void wifi_mgr_connect(const char *ssid, const char *pass)
{
    xTimerStop(s_retry_timer, 0);
    esp_wifi_disconnect();

    s_has_config = ssid && ssid[0];
    s_fail_count = 0;
    if (!s_has_config) {
        s_state = WIFI_STATE_NO_CONFIG;
        return;
    }
    wifi_config_t wc = { 0 };
    strlcpy((char *)wc.sta.ssid, ssid, sizeof(wc.sta.ssid));
    strlcpy((char *)wc.sta.password, pass ? pass : "", sizeof(wc.sta.password));
    wc.sta.threshold.authmode = (pass && pass[0]) ? WIFI_AUTH_WPA_PSK : WIFI_AUTH_OPEN;
    wc.sta.pmf_cfg.capable = true;
    wc.sta.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;
    esp_wifi_set_config(WIFI_IF_STA, &wc);

    s_state = WIFI_STATE_CONNECTING;
    ESP_LOGI(TAG, "connecting to '%s'", ssid);
    esp_wifi_connect();
}

wifi_state_t wifi_mgr_state(void) { return s_state; }
bool wifi_mgr_connected(void) { return s_state == WIFI_STATE_CONNECTED; }

void wifi_mgr_info(char *ip, int ip_len, int *rssi, char *ssid, int ssid_len)
{
    if (ip) strlcpy(ip, s_ip, ip_len);
    if (rssi) *rssi = 0;
    if (ssid && ssid_len) ssid[0] = 0;
    wifi_ap_record_t ap;
    if (s_state == WIFI_STATE_CONNECTED && esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
        if (rssi) *rssi = ap.rssi;
        if (ssid) strlcpy(ssid, (const char *)ap.ssid, ssid_len);
    }
}

bool wifi_mgr_scan_start(void)
{
    if (s_scanning) return true;
    xTimerStop(s_retry_timer, 0);
    if (s_state != WIFI_STATE_CONNECTED) {
        /* a pending connect attempt blocks scanning */
        esp_wifi_disconnect();
    }
    s_scanning = true;
    wifi_scan_config_t sc = { .show_hidden = false };
    esp_err_t err = esp_wifi_scan_start(&sc, false);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "scan start failed: %s", esp_err_to_name(err));
        s_scanning = false;
        if (s_has_config && s_state != WIFI_STATE_CONNECTED) xTimerStart(s_retry_timer, 0);
        return false;
    }
    return true;
}

bool wifi_mgr_scanning(void) { return s_scanning; }

int wifi_mgr_scan_results(wifi_ap_t *out, int max, uint32_t *version)
{
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    int n = s_scan_count < max ? s_scan_count : max;
    memcpy(out, s_scan, n * sizeof(wifi_ap_t));
    if (version) *version = s_scan_version;
    xSemaphoreGive(s_mtx);
    return n;
}

bool wifi_mgr_time_valid(void)
{
    return time(NULL) > 1700000000;
}
