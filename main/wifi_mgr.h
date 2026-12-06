#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef enum {
    WIFI_STATE_NO_CONFIG = 0,
    WIFI_STATE_CONNECTING,
    WIFI_STATE_CONNECTED,
    WIFI_STATE_FAILED,
} wifi_state_t;

#define WIFI_SCAN_MAX 20

typedef struct {
    char ssid[33];
    int8_t rssi;
    bool secure;
} wifi_ap_t;

void wifi_mgr_init(void);
/* Connect with new credentials (also used to reconnect after settings change) */
void wifi_mgr_connect(const char *ssid, const char *pass);
wifi_state_t wifi_mgr_state(void);
bool wifi_mgr_connected(void);
/* IP as text and RSSI of the current AP (when connected) */
void wifi_mgr_info(char *ip, int ip_len, int *rssi, char *ssid, int ssid_len);

bool wifi_mgr_scan_start(void);
bool wifi_mgr_scanning(void);
/* Returns number of APs copied; *version changes after every completed scan */
int wifi_mgr_scan_results(wifi_ap_t *out, int max, uint32_t *version);

/* True once SNTP has set the clock */
bool wifi_mgr_time_valid(void);
