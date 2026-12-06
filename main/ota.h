#pragma once
/*
 * Firmware updates from GitHub: the latest release of CONFIG_SKYTRACE_GITHUB_REPO, file
 * CONFIG_SKYTRACE_GITHUB_ASSET (built and attached by .github/workflows/release.yml).
 *
 * The device checks right after it first connects to Wi-Fi (so at every power-on) and then once a
 * day. The new image goes into the other OTA slot; if it fails before it connects to Wi-Fi, the
 * bootloader rolls back to the previous one.
 */
#include <stdbool.h>

typedef enum {
    OTA_IDLE = 0,     /* no update running */
    OTA_RECEIVING,    /* downloading and writing the new image */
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
    char new_version[32];  /* version of the image being installed */
    char error[64];        /* last failed install */
    int error_seq;         /* increments with every failure */

    ota_gh_state_t gh_state;
    char gh_version[32];   /* latest release version (when known) */
    char gh_msg[64];       /* error text for OTA_GH_ERROR */
    char gh_notes[640];    /* "What's new" of the latest release (plain text, may be empty) */
    int gh_seq;            /* increments when a check finishes */
    bool gh_auto;          /* the last check was an automatic one (power-on or daily) */
} ota_status_t;

/* Call once at startup: confirms a freshly updated firmware once it reaches Wi-Fi (cancels rollback)
 * and schedules the automatic checks */
void ota_init(void);
void ota_get_status(ota_status_t *out);

/* Check the latest GitHub release in the background; with install, also download and install it
 * if it is newer. */
void ota_github_check(bool install);
/* debug console only: pretend a release 9.9.9 with sample notes was found (Install would fail) */
void ota_debug_fake_release(void);
/* "owner/name", or "" when GitHub updates are off */
const char *ota_github_repo(void);
