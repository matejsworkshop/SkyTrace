#pragma once
/*
 * OpenStreetMap raster tile cache.
 * A background task downloads PNG tiles over HTTPS, decodes them (LVGL's lodepng) to RGB565
 * and keeps them in a PSRAM LRU cache. The UI tells the cache which tiles are on screen;
 * those are pinned (never evicted while displayed) and fetched first.
 */
#include <stdint.h>
#include <stdbool.h>
#include "lvgl.h"

#define TILE_SIZE 256

typedef struct {
    uint32_t x, y;
    uint8_t z;
} tile_key_t;

void tiles_start(void);

/* Set the on-screen tile list (max 16). out[i] receives the image for keys[i] or NULL if not loaded yet. */
void tiles_update(const tile_key_t *keys, int n, const lv_image_dsc_t **out);

/* Changes whenever a new tile finishes loading */
uint32_t tiles_version(void);

/* Attribution text shown on the map */
const char *tiles_attribution(void);

/* debug: copy the pixels of the first ready cache slot (TILE_SIZE^2 RGB565); false if none */
bool tiles_debug_copy(uint16_t *dst);
