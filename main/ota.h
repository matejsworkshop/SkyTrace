#pragma once
/*
 * Firmware update over Wi-Fi.
 * Turn update mode on (Settings > System): a small web server runs for OTA_WINDOW_S seconds and the
 * screen shows the device address and a 6-digit code. Open the address in a browser on the same
 * network, pick build/SkyTrace.bin, enter the code and upload. The image is written to the other OTA
 * slot, checked, and the device restarts into it. If the new firmware fails before it connects to
 * Wi-Fi, the bootloader rolls back to the previous one.
 *
 * Updates can also come from GitHub: the latest release of CONFIG_SKYTRACE_GITHUB_REPO, file
 * CONFIG_SKYTRACE_GITHUB_ASSET (built and attached by .github/workflows/release.yml).
 */
#include <stdbool.h>

#define OTA_WINDOW_S 600

typedef enum {
    OTA_OFF = 0,      /* update mode off */
    OTA_WAITING,      /* server running, waiting for an upload */
    OTA_RECEIVING,    /* writing the new image */
    OTA_DONE,         /* installed, restarting */
} ota_state_t;

typedef enum {
    OTA_GH_DISABLED = 0,  /* no repository configured */
    OTA_GH_IDLE,          /* not checked yet */
    OTA_GH_CHECKING,
    OTA_GH_UP_TO_DATE,
    OTA_GH_AVAILABLE,     /* gh_version is newer than the running firmware */
    OTA_GH_ERROR,         /* gh_msg says why */
} ota_gh_state_t;

typedef struct {
    ota_state_t state;
    int percent;           /* while receiving */
    char code[8];          /* the code the browser must send */
    int secs_left;         /* until update mode closes (while waiting) */
    char new_version[32];  /* version of the image being installed */
    char error[64];        /* last failed upload */
    int error_seq;         /* increments with every failure */

    /* GitHub releases (CONFIG_SKYTRACE_GITHUB_REPO) */
    ota_gh_state_t gh_state;
    char gh_version[32];   /* latest release version (when known) */
    char gh_msg[64];       /* error text for OTA_GH_ERROR */
    int gh_seq;            /* increments when a check finishes */
    bool gh_auto;          /* the last check was the automatic one */
} ota_status_t;

/* Call once at startup: confirms a freshly updated firmware once it reaches Wi-Fi (cancels rollback) */
void ota_init(void);
bool ota_start(void);
void ota_stop(void);
/* Also closes update mode when its time is up */
void ota_get_status(ota_status_t *out);

/* Check the latest GitHub release in the background; with install, also download and install it
 * if it is newer. Checks also run by themselves after connecting to Wi-Fi and then once a day. */
void ota_github_check(bool install);
/* "owner/name", or "" when GitHub updates are off */
const char *ota_github_repo(void);
