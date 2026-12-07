/*
 * Radar page: slippy OpenStreetMap map with live aircraft from adsb.fi.
 *  - drag to pan, +/- to zoom, home button to recenter
 *  - tap an aircraft for details (route lookup, follow mode)
 *  - aircraft positions are dead-reckoned between API updates
 */
#include "ui.h"
#include "board.h"
#include "services.h"
#include "settings.h"
#include "tiles.h"
#include "units.h"
#include "ui_theme.h"
#include "watch.h"

#include <math.h>
#include <string.h>
#include <stdio.h>
#include "esp_timer.h"
#include "esp_heap_caps.h"

#define MAP_W       (UI_W - UI_TABBAR_W)
#define MAP_H       UI_H
#define ZOOM_MIN    3
#define ZOOM_MAX    14
#define TILE_OBJS   12
#define RINGS       4
#define PANEL_W     196
#define MASK_SZ     24
#define ICON_ANGLES 36                 /* pre-rotated headings, 10 degrees apart */
#define ALT_BANDS   10
#define DRAG_SLOP   8
#define TRAIL_N     90         /* positions kept per aircraft (15 min at a 10 s update interval) */
#define TRAIL_SLOTS 256        /* aircraft with a trail */
#define WATCH_SEEN  32         /* recently announced watchlist aircraft */
#define WATCH_AGAIN_US (60LL * 60 * 1000000)   /* announce the same aircraft again after an hour */

/* ------------------------------------------------------------------ state */
static lv_obj_t *s_map;
static lv_obj_t *s_tile_img[TILE_OBJS];
static lv_obj_t *s_rings, *s_ring_lbl[RINGS];   /* rings are drawn as visible line segments */
static int32_t s_ring_cx, s_ring_cy, s_ring_r[RINGS];
static lv_obj_t *s_home, *s_sel_ring;
static lv_obj_t *s_plane[AIRCRAFT_MAX], *s_plane_lbl[AIRCRAFT_MAX];
static lv_obj_t *s_info, *s_attr;

static lv_obj_t *s_panel, *s_p_call, *s_p_sub, *s_p_desc, *s_p_route, *s_p_route2, *s_p_follow, *s_p_follow_lbl;
static lv_obj_t *s_p_val[6], *s_p_key_dist;
static lv_obj_t *s_p_photo, *s_p_photo_img, *s_p_credit;
static lv_image_dsc_t s_photo_dsc;
static uint16_t *s_photo_px;           /* pixels of the photo shown (owned here) */
static lv_obj_t *s_trail;              /* path of the selected aircraft */
static lv_point_precise_t s_trail_pts[TRAIL_N + 1];

static aircraft_snapshot_t s_snap;
static settings_t s_cfg;
static uint32_t s_cfg_ver, s_tiles_ver, s_route_ver;

static double s_cx, s_cy;   /* map center in world pixels at s_zoom */
static int s_zoom;
static int32_t s_drag;      /* accumulated drag distance of the current press */
static char s_sel_hex[8];
static char s_sel_flight[10];
static bool s_follow;
static int s_sel_miss;      /* consecutive snapshots without the selected aircraft */
static bool s_watched[AIRCRAFT_MAX];   /* matches the watchlist (amber label) */
static uint8_t s_lbl_look[AIRCRAFT_MAX];   /* label colours set: 0 normal, 1 selected, 2 watched */

/* recent positions per aircraft, recorded from every update so a trail exists as soon as one is selected */
typedef struct {
    char hex[8];
    uint32_t used;             /* update counter when last seen (oldest slot is reused) */
    uint8_t n, head;
    float lat[TRAIL_N], lon[TRAIL_N];
} trail_t;
static trail_t *s_trails;      /* TRAIL_SLOTS, PSRAM */
static uint32_t s_trail_clock;

static struct {
    char hex[8];
    int64_t at;
} s_watch_seen[WATCH_SEEN];

/* pre-coloured plane icons: altitude bands, then ground, emergency, selected */
enum { ICON_GROUND = ALT_BANDS, ICON_EMERG, ICON_SEL, ICON_N };
static lv_image_dsc_t s_icon[ICON_N][ICON_ANGLES];

/* ------------------------------------------------------------------ plane icon */

static const char s_plane_mask[MASK_SZ][MASK_SZ + 1] = {
    "...........##...........",
    "..........####..........",
    "..........####..........",
    "..........####..........",
    "..........####..........",
    ".........######.........",
    "........########........",
    "......############......",
    "....################....",
    "..####################..",
    ".######################.",
    "########..####..########",
    "#####.....####.....#####",
    "..........####..........",
    "..........####..........",
    "..........####..........",
    "..........####..........",
    ".........######.........",
    "........########........",
    ".......##########.......",
    "......############......",
    "......#####..#####......",
    "......###......###......",
    "........................",
};

/* Icons are drawn once at start-up for every heading step and size, so the radar only blits them:
 * rotating and scaling images while rendering was the main cost with many aircraft on screen. */
#define HR      4                                   /* hi-res samples per mask cell */
#define HR_PAD  2                                   /* mask cells of margin (room for the outline) */
#define HR_N    ((MASK_SZ + 2 * HR_PAD) * HR)
#define SS      4                                   /* supersamples per output pixel and axis */

enum { SZ_AIR, SZ_GROUND, SZ_SEL, SZ_N };
static const float s_size_k[SZ_N] = { 0.86f, 0.66f, 1.17f };   /* output px per mask cell */

typedef struct {
    int n;                      /* canvas width and height */
    uint8_t *body, *near;       /* coverage 0..SS*SS per pixel, ICON_ANGLES * n * n */
} icon_geom_t;

static bool mask_cell(int x, int y)
{
    return x >= 0 && y >= 0 && x < MASK_SZ && y < MASK_SZ && s_plane_mask[y][x] == '#';
}

static void make_geom(icon_geom_t *g, float k, const uint8_t *hb, uint8_t *hn)
{
    /* outline: body grown by one output pixel */
    int r = (int)lroundf(HR / k);
    for (int y = 0; y < HR_N; y++) {
        for (int x = 0; x < HR_N; x++) {
            bool on = false;
            for (int dy = -r; dy <= r && !on; dy++) {
                int yy = y + dy;
                if (yy < 0 || yy >= HR_N) continue;
                for (int dx = -r; dx <= r; dx++) {
                    int xx = x + dx;
                    if (xx < 0 || xx >= HR_N || dx * dx + dy * dy > r * r) continue;
                    if (hb[yy * HR_N + xx]) {
                        on = true;
                        break;
                    }
                }
            }
            hn[y * HR_N + x] = on;
        }
    }

    int n = (int)ceilf(MASK_SZ * k) + 3;
    g->n = n;
    g->body = heap_caps_malloc(ICON_ANGLES * n * n, MALLOC_CAP_SPIRAM);
    g->near = heap_caps_malloc(ICON_ANGLES * n * n, MALLOC_CAP_SPIRAM);
    float c0 = n / 2.0f;
    for (int a = 0; a < ICON_ANGLES; a++) {
        float th = a * (2.0f * (float)M_PI / ICON_ANGLES), cs = cosf(th), sn = sinf(th);
        uint8_t *ob = g->body + a * n * n, *on = g->near + a * n * n;
        for (int py = 0; py < n; py++) {
            for (int px = 0; px < n; px++) {
                int cb = 0, cn = 0;
                for (int sy = 0; sy < SS; sy++) {
                    for (int sx = 0; sx < SS; sx++) {
                        float ox = px + (sx + 0.5f) / SS - c0, oy = py + (sy + 0.5f) / SS - c0;
                        /* undo the clockwise rotation, then scale into mask cells */
                        float u = (ox * cs + oy * sn) / k + MASK_SZ / 2.0f;
                        float v = (-ox * sn + oy * cs) / k + MASK_SZ / 2.0f;
                        int hx = (int)floorf((u + HR_PAD) * HR), hy = (int)floorf((v + HR_PAD) * HR);
                        if (hx < 0 || hy < 0 || hx >= HR_N || hy >= HR_N) continue;
                        cb += hb[hy * HR_N + hx];
                        cn += hn[hy * HR_N + hx];
                    }
                }
                ob[py * n + px] = (uint8_t)cb;
                on[py * n + px] = (uint8_t)cn;
            }
        }
    }
}

static void make_icon(lv_image_dsc_t *dsc, const icon_geom_t *g, lv_color_t body, lv_color_t edge)
{
    int n = g->n, np = n * n;
    uint8_t *px = heap_caps_malloc(ICON_ANGLES * np * 4, MALLOC_CAP_SPIRAM);
    for (int a = 0; a < ICON_ANGLES; a++) {
        const uint8_t *cb = g->body + a * np, *cn = g->near + a * np;
        uint8_t *out = px + a * np * 4;
        for (int i = 0; i < np; i++) {
            /* body opaque, outline at 0xD0, weighted by coverage */
            int ab = cb[i] * 255, ae = (cn[i] - cb[i]) * 0xD0;
            int al = ab + ae;
            uint8_t *p = &out[i * 4];   /* B G R A */
            if (al == 0) {
                p[0] = p[1] = p[2] = p[3] = 0;
                continue;
            }
            p[0] = (uint8_t)((body.blue * ab + edge.blue * ae) / al);
            p[1] = (uint8_t)((body.green * ab + edge.green * ae) / al);
            p[2] = (uint8_t)((body.red * ab + edge.red * ae) / al);
            p[3] = (uint8_t)(al / (SS * SS));
        }
        lv_image_dsc_t *d = &dsc[a];
        d->header.magic = LV_IMAGE_HEADER_MAGIC;
        d->header.cf = LV_COLOR_FORMAT_ARGB8888;
        d->header.w = n;
        d->header.h = n;
        d->header.stride = n * 4;
        d->data_size = np * 4;
        d->data = out;
    }
}

static void make_plane_icons(void)
{
    uint8_t *hb = malloc(HR_N * HR_N), *hn = malloc(HR_N * HR_N);
    for (int y = 0; y < HR_N; y++)
        for (int x = 0; x < HR_N; x++) hb[y * HR_N + x] = mask_cell(x / HR - HR_PAD, y / HR - HR_PAD);
    icon_geom_t g[SZ_N];
    for (int s = 0; s < SZ_N; s++) make_geom(&g[s], s_size_k[s], hb, hn);
    free(hb);
    free(hn);

    lv_color_t dark = HEX(0x0A0F15);
    for (int i = 0; i < ALT_BANDS; i++) {
        uint16_t hue = (uint16_t)(25 + i * 275 / (ALT_BANDS - 1));   /* orange (low) -> magenta (high) */
        make_icon(s_icon[i], &g[SZ_AIR], lv_color_hsv_to_rgb(hue, 85, 100), dark);
    }
    make_icon(s_icon[ICON_GROUND], &g[SZ_GROUND], HEX(0xB0BEC5), dark);
    make_icon(s_icon[ICON_EMERG], &g[SZ_AIR], HEX(0xFF1744), lv_color_white());
    make_icon(s_icon[ICON_SEL], &g[SZ_SEL], lv_color_white(), HEX(C_ACCENT_D));
    for (int s = 0; s < SZ_N; s++) {
        free(g[s].body);
        free(g[s].near);
    }
}

/* ------------------------------------------------------------------ projection */

static double world_size(int z) { return 256.0 * (double)(1u << z); }

static void ll_to_world(double lat, double lon, int z, double *x, double *y)
{
    if (lat > 85.0511) lat = 85.0511;
    if (lat < -85.0511) lat = -85.0511;
    double n = world_size(z);
    double s = sin(lat * M_PI / 180.0);
    *x = (lon + 180.0) / 360.0 * n;
    *y = (0.5 - log((1 + s) / (1 - s)) / (4 * M_PI)) * n;
}

static void world_to_ll(double x, double y, int z, double *lat, double *lon)
{
    double n = world_size(z);
    *lon = x / n * 360.0 - 180.0;
    double m = M_PI - 2.0 * M_PI * y / n;
    *lat = 180.0 / M_PI * atan(sinh(m));
}

/* world -> screen, choosing the copy of the world (x wrap) closest to the view */
static void world_to_screen(double wx, double wy, double *sx, double *sy)
{
    double n = world_size(s_zoom);
    double dx = wx - s_cx;
    if (dx > n / 2) dx -= n;
    if (dx < -n / 2) dx += n;
    *sx = dx + MAP_W / 2.0;
    *sy = wy - s_cy + MAP_H / 2.0;
}

void ui_radar_get_center(double *lat, double *lon)
{
    world_to_ll(s_cx, s_cy, s_zoom, lat, lon);
}

static void clamp_center(void)
{
    double n = world_size(s_zoom);
    s_cx = fmod(s_cx, n);
    if (s_cx < 0) s_cx += n;
    if (s_cy < 0) s_cy = 0;
    if (s_cy > n) s_cy = n;
}

static void center_on(double lat, double lon)
{
    ll_to_world(lat, lon, s_zoom, &s_cx, &s_cy);
}

/* centre a followed aircraft in the part of the map the detail panel doesn't cover */
static void center_on_followed(double lat, double lon)
{
    center_on(lat, lon);
    if (s_panel && !lv_obj_is_hidden(s_panel)) s_cx += PANEL_W / 2.0;
}

/* ------------------------------------------------------------------ tiles */

static void tiles_refresh(void)
{
    tile_key_t keys[TILE_OBJS];
    int32_t pos[TILE_OBJS][2];
    int n = 0;
    int tiles_per_axis = 1 << s_zoom;
    int x0 = (int)floor((s_cx - MAP_W / 2.0) / TILE_SIZE);
    int x1 = (int)floor((s_cx + MAP_W / 2.0 - 1) / TILE_SIZE);
    int y0 = (int)floor((s_cy - MAP_H / 2.0) / TILE_SIZE);
    int y1 = (int)floor((s_cy + MAP_H / 2.0 - 1) / TILE_SIZE);
    for (int ty = y0; ty <= y1; ty++) {
        if (ty < 0 || ty >= tiles_per_axis) continue;
        for (int tx = x0; tx <= x1 && n < TILE_OBJS; tx++) {
            keys[n].x = (uint32_t)(((tx % tiles_per_axis) + tiles_per_axis) % tiles_per_axis);
            keys[n].y = (uint32_t)ty;
            keys[n].z = (uint8_t)s_zoom;
            pos[n][0] = (int32_t)lround(tx * (double)TILE_SIZE - s_cx + MAP_W / 2.0);
            pos[n][1] = (int32_t)lround(ty * (double)TILE_SIZE - s_cy + MAP_H / 2.0);
            n++;
        }
    }
    const lv_image_dsc_t *img[TILE_OBJS];
    tiles_update(keys, n, img);
    for (int i = 0; i < TILE_OBJS; i++) {
        if (i < n && img[i]) {
            if (lv_image_get_src(s_tile_img[i]) != img[i]) lv_image_set_src(s_tile_img[i], img[i]);
            lv_obj_set_pos(s_tile_img[i], pos[i][0], pos[i][1]);
            lv_obj_set_hidden(s_tile_img[i], false);
        } else {
            lv_obj_set_hidden(s_tile_img[i], true);
        }
    }
}

/* ------------------------------------------------------------------ rings + home */

/* A circle object up to 3000 px wide made LVGL mask its whole area on every frame; drawing
 * line segments, and only those in the area being redrawn, is far cheaper. */
static void rings_draw_cb(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_target_obj(e);
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t area, map;
    lv_obj_get_coords(o, &map);
    const lv_area_t *clip = &layer->_clip_area;
    area.x1 = LV_MAX(map.x1, clip->x1);
    area.y1 = LV_MAX(map.y1, clip->y1);
    area.x2 = LV_MIN(map.x2, clip->x2);
    area.y2 = LV_MIN(map.y2, clip->y2);
    if (area.x1 > area.x2 || area.y1 > area.y2) return;
    lv_draw_line_dsc_t d;
    lv_draw_line_dsc_init(&d);
    d.color = HEX(0x0EA5E9);
    d.opa = LV_OPA_70;
    d.width = 1;
    float cx = map.x1 + s_ring_cx, cy = map.y1 + s_ring_cy;
    for (int i = 0; i < RINGS; i++) {
        int32_t r = s_ring_r[i];
        if (r <= 0) continue;
        /* segment count that keeps each chord within 1/4 px of the circle */
        int n = (int)(4.45f * sqrtf((float)r));
        if (n < 48) n = 48;
        if (n > 1440) n = 1440;
        float px = cx + r, py = cy;
        for (int k = 1; k <= n; k++) {
            float t = k * (2.0f * (float)M_PI / n);
            float x = cx + r * cosf(t), y = cy + r * sinf(t);
            if (!((px < area.x1 - 1 && x < area.x1 - 1) || (px > area.x2 + 1 && x > area.x2 + 1) ||
                  (py < area.y1 - 1 && y < area.y1 - 1) || (py > area.y2 + 1 && y > area.y2 + 1))) {
                d.p1.x = (lv_value_precise_t)px;
                d.p1.y = (lv_value_precise_t)py;
                d.p2.x = (lv_value_precise_t)x;
                d.p2.y = (lv_value_precise_t)y;
                lv_draw_line(layer, &d);
            }
            px = x;
            py = y;
        }
    }
}

static void set_text_if(lv_obj_t *l, const char *t)
{
    if (strcmp(lv_label_get_text(l), t) != 0) lv_label_set_text(l, t);
}

static void rings_refresh(void)
{
    double hx, hy, sx, sy;
    ll_to_world(s_cfg.lat, s_cfg.lon, s_zoom, &hx, &hy);
    world_to_screen(hx, hy, &sx, &sy);
    lv_obj_set_pos(s_home, (int32_t)sx - 6, (int32_t)sy - 6);

    /* metres per pixel at the home latitude */
    double mpp = 156543.03392 * cos(s_cfg.lat * M_PI / 180.0) / (double)(1u << s_zoom);
    double unit_m = 1852.0 / nm_to_unit(s_cfg.units);          /* metres per display unit */
    double px_per_unit = unit_m / mpp;
    static const double steps[] = { 0.5, 1, 2, 5, 10, 20, 25, 50, 100, 200, 500, 1000 };
    double step = steps[0];
    for (size_t i = 0; i < sizeof(steps) / sizeof(steps[0]); i++) {
        step = steps[i];
        if (step * px_per_unit >= 60) break;
    }
    bool changed = (int32_t)sx != s_ring_cx || (int32_t)sy != s_ring_cy;
    s_ring_cx = (int32_t)sx;
    s_ring_cy = (int32_t)sy;
    for (int i = 0; i < RINGS; i++) {
        double r = (i + 1) * step * px_per_unit;
        int32_t ri = r > 1500 ? 0 : (int32_t)r;
        changed |= ri != s_ring_r[i];
        s_ring_r[i] = ri;
        if (!ri) {
            lv_obj_set_hidden(s_ring_lbl[i], true);
            continue;
        }
        double v = (i + 1) * step;
        char txt[24];
        if (v < 1) snprintf(txt, sizeof(txt), "%.1f %s", v, dist_unit(s_cfg.units));
        else snprintf(txt, sizeof(txt), "%.0f %s", v, dist_unit(s_cfg.units));
        set_text_if(s_ring_lbl[i], txt);
        lv_obj_set_pos(s_ring_lbl[i], (int32_t)sx + 4, (int32_t)sy - ri - 8);
        lv_obj_set_hidden(s_ring_lbl[i], false);
    }
    if (changed) lv_obj_invalidate(s_rings);
}

/* ------------------------------------------------------------------ aircraft */

static bool is_emergency(const aircraft_t *a)
{
    return aircraft_emergency(a) != EMERG_NONE;
}

static int icon_index(const aircraft_t *a)
{
    if (is_emergency(a)) return ICON_EMERG;
    if (a->on_ground || !a->has_alt) return ICON_GROUND;
    int band = (int)lroundf(a->alt_ft / 40000.0f * (ALT_BANDS - 1));
    if (band < 0) band = 0;
    if (band > ALT_BANDS - 1) band = ALT_BANDS - 1;
    return band;
}

static const char *ac_name(const aircraft_t *a)
{
    if (a->flight[0]) return a->flight;
    if (a->reg[0]) return a->reg;
    return a->hex;
}

/* predicted position: dead reckoning from the last report */
static void ac_position(const aircraft_t *a, int64_t now_us, double *lat, double *lon)
{
    *lat = a->lat;
    *lon = a->lon;
    if (a->on_ground || !a->has_gs || !a->has_track || a->gs_kt < 30) return;
    double dt = (now_us - s_snap.fetched_us) / 1e6 + a->seen_pos;
    if (dt <= 0) return;
    if (dt > 60) dt = 60;
    double d_nm = a->gs_kt * dt / 3600.0;
    double tr = a->track * M_PI / 180.0;
    *lat += d_nm / 60.0 * cos(tr);
    double c = cos(*lat * M_PI / 180.0);
    if (c > 0.01) *lon += d_nm / 60.0 * sin(tr) / c;
}

static int find_selected(void)
{
    if (!s_sel_hex[0]) return -1;
    for (int i = 0; i < s_snap.count; i++) {
        if (strcmp(s_snap.list[i].hex, s_sel_hex) == 0) return i;
    }
    return -1;
}

/* ------------------------------------------------------------------ trails */

static trail_t *trail_find(const char *hex, bool create)
{
    trail_t *oldest = &s_trails[0];
    for (int i = 0; i < TRAIL_SLOTS; i++) {
        if (strcmp(s_trails[i].hex, hex) == 0) return &s_trails[i];
        if (s_trails[i].used < oldest->used) oldest = &s_trails[i];
    }
    if (!create) return NULL;
    memset(oldest, 0, sizeof(*oldest));
    strlcpy(oldest->hex, hex, sizeof(oldest->hex));
    return oldest;
}

static void trails_record(void)
{
    s_trail_clock++;
    for (int i = 0; i < s_snap.count; i++) {
        const aircraft_t *a = &s_snap.list[i];
        if (a->seen_pos > 30) continue;   /* stale position */
        trail_t *t = trail_find(a->hex, true);
        t->used = s_trail_clock;
        if (t->n) {
            int last = (t->head + TRAIL_N - 1) % TRAIL_N;
            if (fabsf(t->lat[last] - (float)a->lat) < 0.0003f && fabsf(t->lon[last] - (float)a->lon) < 0.0003f) continue;
        }
        t->lat[t->head] = (float)a->lat;
        t->lon[t->head] = (float)a->lon;
        t->head = (t->head + 1) % TRAIL_N;
        if (t->n < TRAIL_N) t->n++;
    }
}

/* draw the selected aircraft's trail, ending at its current (predicted) position */
static void trail_draw(const aircraft_t *a, double cur_sx, double cur_sy)
{
    trail_t *t = a ? trail_find(a->hex, false) : NULL;
    if (!t || !t->n) {
        lv_obj_set_hidden(s_trail, true);
        return;
    }
    int n = 0;
    for (int k = 0; k < t->n; k++) {
        int idx = (t->head + TRAIL_N - t->n + k) % TRAIL_N;
        double wx, wy, sx, sy;
        ll_to_world(t->lat[idx], t->lon[idx], s_zoom, &wx, &wy);
        world_to_screen(wx, wy, &sx, &sy);
        s_trail_pts[n].x = (lv_value_precise_t)sx;
        s_trail_pts[n].y = (lv_value_precise_t)sy;
        n++;
    }
    s_trail_pts[n].x = (lv_value_precise_t)cur_sx;
    s_trail_pts[n].y = (lv_value_precise_t)cur_sy;
    n++;
    lv_line_set_points(s_trail, s_trail_pts, n);
    lv_obj_set_hidden(s_trail, n < 2);
}

/* ------------------------------------------------------------------ watchlist */

static bool watch_recent(const char *hex)
{
    int64_t now = esp_timer_get_time();
    int free_i = 0;
    for (int i = 0; i < WATCH_SEEN; i++) {
        if (strcmp(s_watch_seen[i].hex, hex) == 0) {
            if (now - s_watch_seen[i].at < WATCH_AGAIN_US) return true;
            free_i = i;
            break;
        }
        if (s_watch_seen[i].at < s_watch_seen[free_i].at) free_i = i;
    }
    strlcpy(s_watch_seen[free_i].hex, hex, sizeof(s_watch_seen[free_i].hex));
    s_watch_seen[free_i].at = now;
    return false;
}

/* mark watchlist aircraft and announce the ones that just came into range */
static void watch_check(void)
{
    memset(s_watched, 0, sizeof(s_watched));
    if (!s_cfg.watch[0]) return;
    for (int i = 0; i < s_snap.count; i++) {
        const aircraft_t *a = &s_snap.list[i];
        char why[40];
        if (!watch_match(s_cfg.watch, a, why, sizeof(why))) continue;
        s_watched[i] = true;
        if (a->dist_nm <= s_cfg.radius_nm + 1 && !watch_recent(a->hex)) ui_watch_alert(a, s_snap.fetched_us, why);
    }
}

/* Each moved object marks two areas for redraw. LVGL keeps 32; past that it redraws the whole
 * screen, sidebar included. Once several objects change, mark the map instead: later areas fall
 * inside it and aren't added. */
static int s_changes;

static void note_change(void)
{
    if (++s_changes == 12) lv_obj_invalidate(s_map);
}

static void obj_show(lv_obj_t *o, bool show)
{
    if (lv_obj_is_hidden(o) == show) note_change();
    lv_obj_set_hidden(o, !show);
}

static void obj_pos(lv_obj_t *o, int32_t x, int32_t y)
{
    if (lv_obj_get_x(o) != x || lv_obj_get_y(o) != y) note_change();
    lv_obj_set_pos(o, x, y);
}

static void planes_refresh(void)
{
    int64_t now = esp_timer_get_time();
    int sel = find_selected();
    s_changes = 0;
    bool ring = false;
    if (sel < 0) lv_obj_set_hidden(s_trail, true);
    for (int i = 0; i < AIRCRAFT_MAX; i++) {
        lv_obj_t *img = s_plane[i], *lbl = s_plane_lbl[i];
        if (i >= s_snap.count || (s_cfg.hide_ground && s_snap.list[i].on_ground && i != sel)) {
            obj_show(img, false);
            obj_show(lbl, false);
            continue;
        }
        const aircraft_t *a = &s_snap.list[i];
        double lat, lon, wx, wy, sx, sy;
        ac_position(a, now, &lat, &lon);
        ll_to_world(lat, lon, s_zoom, &wx, &wy);
        world_to_screen(wx, wy, &sx, &sy);
        if (sx < -20 || sy < -20 || sx > MAP_W + 20 || sy > MAP_H + 20) {
            obj_show(img, false);
            obj_show(lbl, false);
            continue;
        }
        int32_t x = (int32_t)sx, y = (int32_t)sy;
        bool selected = i == sel;
        int ang = 0;
        if (a->has_track) {
            ang = (int)lroundf(a->track * ICON_ANGLES / 360.0f) % ICON_ANGLES;
            if (ang < 0) ang += ICON_ANGLES;
        }
        const lv_image_dsc_t *src = &s_icon[selected ? ICON_SEL : icon_index(a)][ang];
        if (lv_image_get_src(img) != src) {
            note_change();
            lv_image_set_src(img, src);
        }
        obj_pos(img, x - src->header.w / 2, y - src->header.h / 2);
        obj_show(img, true);
        if (selected) {
            lv_obj_set_pos(s_sel_ring, x - 20, y - 20);
            ring = true;
            trail_draw(a, sx, sy);
        }

        bool watched = s_watched[i];
        if (s_cfg.labels || selected || watched) {
            const char *name = ac_name(a);
            if (strcmp(lv_label_get_text(lbl), name) != 0) {
                note_change();
                lv_label_set_text(lbl, name);
            }
            obj_pos(lbl, x + 11, y + 5);
            /* style setters redraw the label even when nothing changes, so only call them on a change */
            uint8_t look = selected ? 1 : watched ? 2 : 0;
            if (s_lbl_look[i] != look) {
                s_lbl_look[i] = look;
                note_change();
                lv_obj_set_style_bg_color(lbl, selected ? HEX(C_ACCENT_D) : watched ? HEX(0xB45309) : HEX(C_BG), 0);
                lv_obj_set_style_bg_opa(lbl, selected || watched ? LV_OPA_COVER : LV_OPA_70, 0);
            }
            obj_show(lbl, true);
        } else {
            obj_show(lbl, false);
        }
    }
    lv_obj_set_hidden(s_sel_ring, !ring);
    /* keep the selection on top */
    int top = (int)lv_obj_get_child_count(s_map) - 1;
    if (sel >= 0 && !(lv_obj_get_index(s_plane[sel]) == top && lv_obj_get_index(s_plane_lbl[sel]) == top - 1 &&
                      lv_obj_get_index(s_sel_ring) == top - 2)) {
        lv_obj_move_foreground(s_sel_ring);
        lv_obj_move_foreground(s_plane_lbl[sel]);
        lv_obj_move_foreground(s_plane[sel]);
    }
}

/* ------------------------------------------------------------------ detail panel */

enum { PV_ALT, PV_SPEED, PV_TRACK, PV_VS, PV_DIST, PV_SQUAWK };

/* route line: airport codes big and amber, status messages small and muted */
static void route_msg(const char *msg)
{
    lv_obj_set_style_text_font(s_p_route, &ui_font_14, 0);
    lv_obj_set_style_text_color(s_p_route, HEX(C_MUTED), 0);
    lv_label_set_text(s_p_route, msg);
    lv_obj_set_hidden(s_p_route2, true);
}

static void route_refresh(void)
{
    route_t r;
    services_route_get(&r);
    if (!s_sel_flight[0]) {
        route_msg("No callsign");
    } else if (strcmp(r.callsign, s_sel_flight) != 0 || !r.done) {
        route_msg(LV_SYMBOL_REFRESH "  Finding route...");
    } else if (r.found) {
        lv_obj_set_style_text_font(s_p_route, &ui_font_20, 0);
        lv_obj_set_style_text_color(s_p_route, HEX(C_AMBER), 0);
        lv_label_set_text_fmt(s_p_route, "%s  " LV_SYMBOL_RIGHT "  %s", r.from_code, r.to_code);
        lv_label_set_text_fmt(s_p_route2, "%s - %s", r.from_city, r.to_city);
        lv_obj_set_hidden(s_p_route2, false);
    } else {
        route_msg("Route unknown");
    }
}

static void panel_refresh(void)
{
    int i = find_selected();
    if (i < 0) return;
    const aircraft_t *a = &s_snap.list[i];
    char b[48];

    lv_label_set_text(s_p_call, ac_name(a));
    char sub[96];
    snprintf(sub, sizeof(sub), "%s%s%s  #5B6878 |#  %s%s", a->reg[0] ? a->reg : "", (a->reg[0] && a->type[0]) ? "  #5B6878 |#  " : "",
             a->type, a->hex, a->military ? "  #FBBF24 MIL#" : "");
    lv_label_set_text(s_p_sub, sub);
    if (a->desc[0] || a->owner[0]) {
        lv_label_set_text_fmt(s_p_desc, "%s%s%s", a->desc, (a->desc[0] && a->owner[0]) ? "\n" : "", a->owner);
        lv_obj_set_hidden(s_p_desc, false);
    } else {
        lv_obj_set_hidden(s_p_desc, true);
    }

    if (a->has_alt) fmt_altitude(b, sizeof(b), s_cfg.units, a->alt_ft, a->on_ground);
    else strcpy(b, "-");
    lv_label_set_text(s_p_val[PV_ALT], b);
    if (a->has_gs) fmt_speed(b, sizeof(b), s_cfg.units, a->gs_kt);
    else strcpy(b, "-");
    lv_label_set_text(s_p_val[PV_SPEED], b);
    if (a->has_track) lv_label_set_text_fmt(s_p_val[PV_TRACK], "%03d\xC2\xB0 %s", (int)lroundf(a->track) % 360, compass16(a->track));
    else lv_label_set_text(s_p_val[PV_TRACK], "-");
    if (a->has_vrate) fmt_vrate(b, sizeof(b), s_cfg.units, a->vrate_fpm);
    else strcpy(b, "-");
    lv_label_set_text(s_p_val[PV_VS], b);
    lv_label_set_text(s_p_val[PV_SQUAWK], a->squawk[0] ? a->squawk : "-");
    lv_obj_set_style_text_color(s_p_val[PV_SQUAWK], is_emergency(a) ? HEX(0xFF5252) : HEX(C_TEXT), 0);
    fmt_distance(b, sizeof(b), s_cfg.units, a->dist_nm);
    lv_label_set_text(s_p_val[PV_DIST], b);
    lv_label_set_text_fmt(s_p_key_dist, "Dist.  %s", compass16(a->bearing));

    lv_obj_set_style_bg_color(s_p_follow, s_follow ? HEX(C_ACCENT_D) : HEX(C_RAISED), 0);
    lv_label_set_text(s_p_follow_lbl, s_follow ? LV_SYMBOL_GPS "  Following" : LV_SYMBOL_GPS "  Follow");
}

static void attr_place(void)
{
    bool open = !lv_obj_is_hidden(s_panel);
    lv_obj_align(s_attr, LV_ALIGN_BOTTOM_RIGHT, open ? -PANEL_W : 0, 0);
}

/* ------------------------------------------------------------------ photo */

static void photo_clear(void)
{
    lv_obj_set_hidden(s_p_photo, true);
    lv_image_set_src(s_p_photo_img, NULL);
    heap_caps_free(s_photo_px);
    s_photo_px = NULL;
}

static void photo_refresh(void)
{
    photo_t p;
    services_photo_take(&p);
    if (!p.done || strcmp(p.hex, s_sel_hex) != 0) {
        heap_caps_free(p.px);
        return;
    }
    photo_clear();
    if (!p.found || !p.px) return;
    s_photo_px = p.px;
    memset(&s_photo_dsc, 0, sizeof(s_photo_dsc));
    s_photo_dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    s_photo_dsc.header.cf = LV_COLOR_FORMAT_RGB565;
    s_photo_dsc.header.w = p.w;
    s_photo_dsc.header.h = p.h;
    s_photo_dsc.header.stride = p.w * 2;
    s_photo_dsc.data_size = p.w * p.h * 2;
    s_photo_dsc.data = (const uint8_t *)s_photo_px;
    lv_image_set_src(s_p_photo_img, &s_photo_dsc);
    lv_obj_set_size(s_p_photo_img, p.w, p.h);
    lv_label_set_text_fmt(s_p_credit, "Photo: %s", p.credit[0] ? p.credit : "airport-data.com");
    lv_obj_set_hidden(s_p_photo, false);
}

static void select_aircraft(int i)
{
    if (i < 0) {
        s_sel_hex[0] = 0;
        s_sel_flight[0] = 0;
        s_follow = false;
        services_track_set("");
        services_photo_request("");
        photo_clear();
        lv_obj_set_hidden(s_panel, true);
        attr_place();
        planes_refresh();
        return;
    }
    const aircraft_t *a = &s_snap.list[i];
    if (strcmp(s_sel_hex, a->hex) != 0) {
        s_follow = false;
        photo_clear();
        services_photo_request(a->hex);
        lv_obj_scroll_to_y(s_panel, 0, LV_ANIM_OFF);
    }
    strlcpy(s_sel_hex, a->hex, sizeof(s_sel_hex));
    services_track_set(s_sel_hex);   /* keep it in the data even if it leaves the radius */
    strlcpy(s_sel_flight, a->flight, sizeof(s_sel_flight));
    services_route_request(s_sel_flight);
    lv_obj_set_hidden(s_panel, false);
    attr_place();
    panel_refresh();
    route_refresh();
    planes_refresh();
}

static void follow_step(void);

void ui_radar_debug_select(bool nearest)
{
    if (!nearest) {
        select_aircraft(-1);
        return;
    }
    int best = -1;
    for (int i = 0; i < s_snap.count; i++) {
        if (s_snap.list[i].on_ground) continue;   /* airborne ones show a trail */
        if (best < 0 || s_snap.list[i].dist_nm < s_snap.list[best].dist_nm) best = i;
    }
    if (best < 0) return;
    select_aircraft(best);
    s_follow = true;   /* centred next to the panel, so the trail is visible */
    follow_step();
    panel_refresh();
}

static void view_refresh(void);

int ui_radar_debug_bench(int zoom_delta)
{
    if (zoom_delta) {
        int z = s_zoom + zoom_delta;
        if (z >= ZOOM_MIN && z <= ZOOM_MAX) {
            double f = ldexp(1.0, z - s_zoom);
            s_cx *= f;
            s_cy *= f;
            s_zoom = z;
        }
    }
    s_follow = false;
    int64_t t0 = esp_timer_get_time();
    for (int i = 0; i < 30; i++) {
        s_cx += (i < 15) ? 6 : -6;   /* like a slow drag, back and forth */
        view_refresh();
        lv_refr_now(NULL);
    }
    return (int)((esp_timer_get_time() - t0) / 30000);
}

bool ui_radar_nearest(aircraft_t *out, int *count)
{
    int best = -1, n = 0;
    for (int i = 0; i < s_snap.count; i++) {
        const aircraft_t *a = &s_snap.list[i];
        if (a->on_ground || a->dist_nm > s_cfg.radius_nm + 1) continue;
        n++;
        if (best < 0 || a->dist_nm < s_snap.list[best].dist_nm) best = i;
    }
    if (count) *count = n;
    if (best < 0) return false;
    *out = s_snap.list[best];
    return true;
}

static void view_refresh(void);

void ui_radar_track(const aircraft_t *a, int64_t fetched_us)
{
    int i = -1;
    for (int k = 0; k < s_snap.count && i < 0; k++) {
        if (strcmp(s_snap.list[k].hex, a->hex) == 0) i = k;
    }
    if (i < 0) {
        /* not in the radar data yet (outside the radius): show it until the next fetch adds it */
        i = s_snap.count < AIRCRAFT_MAX ? s_snap.count++ : AIRCRAFT_MAX - 1;
        s_snap.list[i] = *a;
        if (s_snap.fetched_us) s_snap.list[i].seen_pos += (float)((s_snap.fetched_us - fetched_us) / 1e6);
        else s_snap.fetched_us = fetched_us;
    }
    select_aircraft(i);
    s_follow = true;
    double lat, lon;
    ac_position(&s_snap.list[i], esp_timer_get_time(), &lat, &lon);
    center_on_followed(lat, lon);
    view_refresh();
    panel_refresh();
    ui_show_tab(TAB_RADAR);
}

/* ------------------------------------------------------------------ view */

static void view_refresh(void)
{
    clamp_center();
    tiles_refresh();
    rings_refresh();
    planes_refresh();
    lv_obj_invalidate(s_map);   /* everything on the map moves; see planes_refresh */
}

static void info_refresh(void)
{
    if (s_snap.fetched_us && s_snap.ok) {
        int age = (int)((esp_timer_get_time() - s_snap.fetched_us) / 1000000);
        int shown = 0;
        for (int i = 0; i < s_snap.count; i++) {
            if (!(s_cfg.hide_ground && s_snap.list[i].on_ground)) shown++;
        }
        lv_label_set_text_fmt(s_info, "#38BDF8 " LV_SYMBOL_GPS "#  %d aircraft   #5B6878 |#   %ds ago   #5B6878 |#   z%d",
                              shown, age, s_zoom);
    } else {
        lv_label_set_text_fmt(s_info, "#F59E0B " LV_SYMBOL_WARNING "#  %s", s_snap.status);
    }
}

/* ------------------------------------------------------------------ events */

static void map_event_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    lv_indev_t *indev = lv_indev_active();
    if (code == LV_EVENT_PRESSED) {
        s_drag = 0;
    } else if (code == LV_EVENT_PRESSING && indev) {
        lv_point_t v;
        lv_indev_get_vect(indev, &v);
        if (v.x || v.y) {
            s_drag += LV_ABS(v.x) + LV_ABS(v.y);
            if (s_drag > DRAG_SLOP) {
                s_cx -= v.x;
                s_cy -= v.y;
                s_follow = false;
                view_refresh();
            }
        }
    } else if (code == LV_EVENT_CLICKED) {
        if (lv_event_get_target_obj(e) == s_map && s_drag <= DRAG_SLOP) select_aircraft(-1);
    }
}

static void plane_click_cb(lv_event_t *e)
{
    if (s_drag > DRAG_SLOP) return;
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i < s_snap.count) select_aircraft(i);
}

static void zoom_to(int z)
{
    if (z < ZOOM_MIN) z = ZOOM_MIN;
    if (z > ZOOM_MAX) z = ZOOM_MAX;
    if (z == s_zoom) return;
    double f = ldexp(1.0, z - s_zoom);
    s_cx *= f;
    s_cy *= f;
    s_zoom = z;
    view_refresh();
    info_refresh();
}

static void btn_cb(lv_event_t *e)
{
    intptr_t id = (intptr_t)lv_event_get_user_data(e);
    switch (id) {
    case 0: zoom_to(s_zoom + 1); break;
    case 1: zoom_to(s_zoom - 1); break;
    case 2:
        s_follow = false;
        center_on(s_cfg.lat, s_cfg.lon);
        view_refresh();
        break;
    }
}

static void panel_btn_cb(lv_event_t *e)
{
    intptr_t id = (intptr_t)lv_event_get_user_data(e);
    if (id == 0) {
        select_aircraft(-1);
    } else {
        s_follow = !s_follow;
        int i = find_selected();
        if (s_follow && i >= 0) {
            double lat, lon;
            ac_position(&s_snap.list[i], esp_timer_get_time(), &lat, &lon);
            center_on_followed(lat, lon);
            view_refresh();
        }
        panel_refresh();
    }
}

static void follow_step(void)
{
    int i = find_selected();
    if (!s_follow || i < 0) return;
    double lat, lon;
    ac_position(&s_snap.list[i], esp_timer_get_time(), &lat, &lon);
    center_on_followed(lat, lon);
    view_refresh();
}

/* fast timer: new data / tiles / settings */
static void poll_timer_cb(lv_timer_t *t)
{
    if (settings_version() != s_cfg_ver) {
        settings_t old = s_cfg;
        settings_get(&s_cfg);
        s_cfg_ver = settings_version();
        if (strcmp(old.watch, s_cfg.watch) != 0) {
            memset(s_watch_seen, 0, sizeof(s_watch_seen));   /* announce matches of the new list */
            watch_check();
        }
        if (old.lat != s_cfg.lat || old.lon != s_cfg.lon) {
            s_follow = false;
            center_on(s_cfg.lat, s_cfg.lon);
        }
        view_refresh();
        if (!lv_obj_is_hidden(s_panel)) panel_refresh();
    }
    if (tiles_version() != s_tiles_ver) {
        s_tiles_ver = tiles_version();
        tiles_refresh();
    }
    if (services_aircraft_version() != s_snap.version) {
        services_aircraft_snapshot(&s_snap);
        trails_record();
        watch_check();
        /* the selected aircraft is tracked, so it stays in the data while it is still reported.
         * Allow one miss: a fetch already running when it was selected won't include it yet. */
        if (s_sel_hex[0] && find_selected() < 0 && s_snap.ok) s_sel_miss++;
        else s_sel_miss = 0;
        if (s_sel_miss >= 2) {
            s_sel_miss = 0;
            select_aircraft(-1);   /* no longer reported */
        } else {
            planes_refresh();
            if (s_sel_hex[0]) panel_refresh();
        }
        follow_step();
        info_refresh();
    }
    static uint32_t photo_ver;
    if (services_photo_version() != photo_ver) {
        photo_ver = services_photo_version();
        if (s_sel_hex[0]) photo_refresh();
    }
    if (services_route_version() != s_route_ver) {
        s_route_ver = services_route_version();
        if (s_sel_hex[0]) route_refresh();
    }
}

/* slow timer: smooth motion + "x s ago" */
static void tick_timer_cb(lv_timer_t *t)
{
    if (!lv_obj_is_visible(s_map)) return;
    if (s_follow) follow_step();
    else planes_refresh();
    info_refresh();
}

/* ------------------------------------------------------------------ build */

/* dark translucent "glass" look for overlays on the map */
static void glass(lv_obj_t *o, lv_opa_t opa)
{
    lv_obj_set_style_bg_color(o, HEX(C_BG), 0);
    lv_obj_set_style_bg_opa(o, opa, 0);
    lv_obj_set_style_border_color(o, lv_color_white(), 0);
    lv_obj_set_style_border_opa(o, LV_OPA_10, 0);
    lv_obj_set_style_border_width(o, 1, 0);
}

static lv_obj_t *map_btn(lv_obj_t *parent, const char *sym, intptr_t id)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_size(b, 46, 42);
    lv_obj_set_style_radius(b, 12, 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_TRANSP, 0);
    lv_obj_set_style_bg_color(b, lv_color_white(), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(b, LV_OPA_20, LV_STATE_PRESSED);
    lv_obj_set_style_pad_all(b, 0, 0);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, sym);
    lv_obj_set_style_text_font(l, &ui_font_20, 0);
    lv_obj_center(l);
    lv_obj_add_event_cb(b, btn_cb, LV_EVENT_CLICKED, (void *)id);
    return b;
}

static lv_obj_t *plain_label(lv_obj_t *parent, const lv_font_t *font, uint32_t color)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    lv_label_set_text(l, "");
    return l;
}

static lv_obj_t *stat_tile(lv_obj_t *parent, const char *key, lv_obj_t **key_out)
{
    lv_obj_t *t = ui_card(parent);
    lv_obj_set_size(t, (PANEL_W - 2 * 10 - 1 - 6) / 2, LV_SIZE_CONTENT);
    lv_obj_set_style_radius(t, 8, 0);
    lv_obj_set_style_pad_hor(t, 7, 0);
    lv_obj_set_style_pad_ver(t, 3, 0);
    lv_obj_set_flex_flow(t, LV_FLEX_FLOW_COLUMN);
    lv_obj_t *k = plain_label(t, &ui_font_12, C_DIM);
    lv_label_set_text(k, key);
    if (key_out) *key_out = k;
    lv_obj_t *v = plain_label(t, &ui_font_14, C_TEXT);
    lv_obj_set_size(v, lv_pct(100), 17);   /* fixed height: one line, then "..." */
    lv_label_set_long_mode(v, LV_LABEL_LONG_MODE_DOTS);
    return v;
}

static void build_panel(lv_obj_t *page)
{
    s_panel = lv_obj_create(page);
    lv_obj_remove_style_all(s_panel);
    lv_obj_set_size(s_panel, PANEL_W, MAP_H);
    lv_obj_align(s_panel, LV_ALIGN_TOP_RIGHT, 0, 0);
    lv_obj_set_style_bg_color(s_panel, HEX(C_BG), 0);
    lv_obj_set_style_bg_opa(s_panel, LV_OPA_90, 0);
    lv_obj_set_style_border_side(s_panel, LV_BORDER_SIDE_LEFT, 0);
    lv_obj_set_style_border_color(s_panel, HEX(C_BORDER), 0);
    lv_obj_set_style_border_width(s_panel, 1, 0);
    lv_obj_set_style_pad_all(s_panel, 10, 0);
    lv_obj_set_style_pad_row(s_panel, 6, 0);
    lv_obj_set_flex_flow(s_panel, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scroll_dir(s_panel, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(s_panel, LV_SCROLLBAR_MODE_ACTIVE);
    lv_obj_set_clickable(s_panel, true);    /* don't let taps fall through to the map */
    lv_obj_set_hidden(s_panel, true);

    lv_obj_t *close = lv_button_create(s_panel);
    lv_obj_set_ignore_layout(close, true);
    lv_obj_set_size(close, 30, 30);
    lv_obj_set_style_radius(close, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_all(close, 0, 0);
    lv_obj_align(close, LV_ALIGN_TOP_RIGHT, 2, -2);
    lv_obj_set_ext_click_area(close, 8);
    lv_obj_t *cl = lv_label_create(close);
    lv_label_set_text(cl, LV_SYMBOL_CLOSE);
    lv_obj_set_style_text_font(cl, &ui_font_12, 0);
    lv_obj_center(cl);
    lv_obj_add_event_cb(close, panel_btn_cb, LV_EVENT_CLICKED, (void *)0);

    s_p_call = plain_label(s_panel, &ui_font_20, C_TEXT);
    s_p_sub = plain_label(s_panel, &ui_font_12, C_ACCENT);
    lv_label_set_recolor(s_p_sub, true);
    lv_obj_set_width(s_p_sub, lv_pct(100));
    lv_label_set_long_mode(s_p_sub, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_margin_top(s_p_sub, -4, 0);
    s_p_desc = plain_label(s_panel, &ui_font_12, C_MUTED);
    lv_label_set_long_mode(s_p_desc, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(s_p_desc, lv_pct(100));

    s_p_photo = lv_obj_create(s_panel);
    lv_obj_remove_style_all(s_p_photo);
    lv_obj_set_size(s_p_photo, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(s_p_photo, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(s_p_photo, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(s_p_photo, 2, 0);
    lv_obj_set_scrollable(s_p_photo, false);
    lv_obj_set_event_bubble(s_p_photo, true);
    s_p_photo_img = lv_image_create(s_p_photo);
    lv_obj_set_style_radius(s_p_photo_img, 8, 0);
    lv_obj_set_style_clip_corner(s_p_photo_img, true, 0);
    s_p_credit = plain_label(s_p_photo, &ui_font_12, C_DIM);
    lv_obj_set_width(s_p_credit, lv_pct(100));
    lv_label_set_long_mode(s_p_credit, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_hidden(s_p_photo, true);

    lv_obj_t *rc = ui_card(s_panel);
    lv_obj_set_size(rc, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_style_radius(rc, 8, 0);
    lv_obj_set_style_pad_hor(rc, 8, 0);
    lv_obj_set_style_pad_ver(rc, 5, 0);
    lv_obj_set_flex_flow(rc, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_border_color(rc, HEX(C_AMBER), 0);
    lv_obj_set_style_border_opa(rc, LV_OPA_30, 0);
    s_p_route = plain_label(rc, &ui_font_20, C_AMBER);
    lv_obj_set_width(s_p_route, lv_pct(100));
    lv_label_set_long_mode(s_p_route, LV_LABEL_LONG_MODE_DOTS);
    s_p_route2 = plain_label(rc, &ui_font_12, C_MUTED);
    lv_label_set_long_mode(s_p_route2, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_width(s_p_route2, lv_pct(100));

    lv_obj_t *grid = lv_obj_create(s_panel);
    lv_obj_remove_style_all(grid);
    lv_obj_set_size(grid, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_style_pad_column(grid, 6, 0);
    lv_obj_set_style_pad_row(grid, 6, 0);
    lv_obj_set_scrollable(grid, false);
    lv_obj_set_event_bubble(grid, true);
    static const char *const keys[] = { "Altitude", "Speed", "Track", "Vertical", "Distance", "Squawk" };
    for (int i = 0; i < 6; i++) s_p_val[i] = stat_tile(grid, keys[i], i == PV_DIST ? &s_p_key_dist : NULL);

    s_p_follow = lv_button_create(s_panel);
    lv_obj_set_size(s_p_follow, lv_pct(100), 34);
    s_p_follow_lbl = lv_label_create(s_p_follow);
    lv_label_set_text(s_p_follow_lbl, LV_SYMBOL_GPS "  Follow");
    lv_obj_center(s_p_follow_lbl);
    lv_obj_add_event_cb(s_p_follow, panel_btn_cb, LV_EVENT_CLICKED, (void *)1);
}

void ui_radar_create(lv_obj_t *page)
{
    settings_get(&s_cfg);
    s_cfg_ver = settings_version();
    s_zoom = s_cfg.zoom;
    center_on(s_cfg.lat, s_cfg.lon);
    s_snap.list = heap_caps_calloc(AIRCRAFT_MAX, sizeof(aircraft_t), MALLOC_CAP_SPIRAM);
    strcpy(s_snap.status, "Waiting for data...");
    s_trails = heap_caps_calloc(TRAIL_SLOTS, sizeof(trail_t), MALLOC_CAP_SPIRAM);
    make_plane_icons();

    lv_obj_set_scrollable(page, false);

    s_map = lv_obj_create(page);
    lv_obj_remove_style_all(s_map);
    lv_obj_set_size(s_map, MAP_W, MAP_H);
    lv_obj_set_style_bg_color(s_map, HEX(0x111922), 0);
    lv_obj_set_style_bg_opa(s_map, LV_OPA_COVER, 0);
    lv_obj_set_style_clip_corner(s_map, false, 0);
    lv_obj_set_scrollable(s_map, false);
    lv_obj_set_clickable(s_map, true);
    lv_obj_add_event_cb(s_map, map_event_cb, LV_EVENT_ALL, NULL);

    for (int i = 0; i < TILE_OBJS; i++) {
        s_tile_img[i] = lv_image_create(s_map);
        lv_obj_set_hidden(s_tile_img[i], true);
        lv_obj_set_clickable(s_tile_img[i], false);
    }
    s_rings = lv_obj_create(s_map);
    lv_obj_remove_style_all(s_rings);
    lv_obj_set_size(s_rings, MAP_W, MAP_H);
    lv_obj_set_clickable(s_rings, false);
    lv_obj_set_scrollable(s_rings, false);
    lv_obj_add_event_cb(s_rings, rings_draw_cb, LV_EVENT_DRAW_MAIN, NULL);
    for (int i = 0; i < RINGS; i++) {
        s_ring_lbl[i] = plain_label(s_map, &ui_font_12, C_ACCENT);
        lv_obj_set_style_bg_color(s_ring_lbl[i], HEX(C_BG), 0);
        lv_obj_set_style_bg_opa(s_ring_lbl[i], LV_OPA_60, 0);
        lv_obj_set_style_pad_hor(s_ring_lbl[i], 4, 0);
        lv_obj_set_style_radius(s_ring_lbl[i], 4, 0);
    }
    s_home = lv_obj_create(s_map);
    lv_obj_remove_style_all(s_home);
    lv_obj_set_size(s_home, 12, 12);
    lv_obj_set_style_radius(s_home, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(s_home, HEX(C_ERR), 0);
    lv_obj_set_style_bg_opa(s_home, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(s_home, lv_color_white(), 0);
    lv_obj_set_style_border_width(s_home, 2, 0);
    lv_obj_set_style_shadow_color(s_home, HEX(C_ERR), 0);
    lv_obj_set_style_shadow_width(s_home, 12, 0);
    lv_obj_set_style_shadow_opa(s_home, LV_OPA_70, 0);
    lv_obj_set_clickable(s_home, false);

    s_trail = lv_line_create(s_map);
    lv_obj_set_size(s_trail, MAP_W, MAP_H);
    lv_obj_set_style_line_width(s_trail, 3, 0);
    lv_obj_set_style_line_color(s_trail, HEX(C_ACCENT), 0);
    lv_obj_set_style_line_opa(s_trail, LV_OPA_80, 0);
    lv_obj_set_style_line_rounded(s_trail, true, 0);
    lv_obj_set_clickable(s_trail, false);
    lv_obj_set_hidden(s_trail, true);

    s_sel_ring = lv_obj_create(s_map);
    lv_obj_remove_style_all(s_sel_ring);
    lv_obj_set_size(s_sel_ring, 40, 40);
    lv_obj_set_style_radius(s_sel_ring, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(s_sel_ring, HEX(C_ACCENT), 0);
    lv_obj_set_style_bg_opa(s_sel_ring, LV_OPA_20, 0);
    lv_obj_set_style_border_color(s_sel_ring, HEX(C_ACCENT), 0);
    lv_obj_set_style_border_width(s_sel_ring, 2, 0);
    lv_obj_set_clickable(s_sel_ring, false);
    lv_obj_set_hidden(s_sel_ring, true);

    for (int i = 0; i < AIRCRAFT_MAX; i++) {
        lv_obj_t *l = lv_label_create(s_map);
        lv_label_set_text(l, "");
        lv_obj_set_style_text_font(l, &ui_font_12, 0);
        lv_obj_set_style_text_color(l, lv_color_white(), 0);
        lv_obj_set_style_bg_color(l, HEX(C_BG), 0);
        lv_obj_set_style_bg_opa(l, LV_OPA_70, 0);
        lv_obj_set_style_pad_hor(l, 4, 0);
        lv_obj_set_style_radius(l, 4, 0);
        lv_obj_set_clickable(l, false);
        lv_obj_set_hidden(l, true);
        s_plane_lbl[i] = l;
    }
    for (int i = 0; i < AIRCRAFT_MAX; i++) {
        lv_obj_t *img = lv_image_create(s_map);
        lv_image_set_src(img, &s_icon[0][0]);
        lv_obj_set_clickable(img, true);
        lv_obj_set_event_bubble(img, true);
        lv_obj_set_hidden(img, true);
        lv_obj_set_ext_click_area(img, 8);
        lv_obj_add_event_cb(img, plane_click_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        s_plane[i] = img;
    }

    /* overlays */
    s_info = plain_label(page, &ui_font_12, C_TEXT);
    lv_label_set_recolor(s_info, true);
    glass(s_info, LV_OPA_80);
    lv_obj_set_style_pad_hor(s_info, 12, 0);
    lv_obj_set_style_pad_ver(s_info, 5, 0);
    lv_obj_set_style_radius(s_info, LV_RADIUS_CIRCLE, 0);
    lv_obj_align(s_info, LV_ALIGN_TOP_LEFT, 8, 8);

    s_attr = plain_label(page, &ui_font_12, C_MUTED);
    lv_obj_set_style_bg_color(s_attr, HEX(C_BG), 0);
    lv_obj_set_style_bg_opa(s_attr, LV_OPA_70, 0);
    lv_obj_set_style_pad_hor(s_attr, 6, 0);
    lv_obj_set_style_pad_ver(s_attr, 1, 0);
    lv_label_set_text(s_attr, tiles_attribution());

    lv_obj_t *ctl = lv_obj_create(page);
    lv_obj_remove_style_all(ctl);
    lv_obj_set_size(ctl, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(ctl, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(ctl, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    glass(ctl, LV_OPA_80);
    lv_obj_set_style_radius(ctl, 14, 0);
    lv_obj_set_style_pad_all(ctl, 2, 0);
    lv_obj_set_style_pad_column(ctl, 0, 0);
    lv_obj_align(ctl, LV_ALIGN_BOTTOM_LEFT, 8, -8);
    map_btn(ctl, LV_SYMBOL_PLUS, 0);
    lv_obj_t *sep = lv_obj_create(ctl);
    lv_obj_remove_style_all(sep);
    lv_obj_set_size(sep, 1, 24);
    lv_obj_set_style_bg_color(sep, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(sep, LV_OPA_10, 0);
    map_btn(ctl, LV_SYMBOL_MINUS, 1);
    sep = lv_obj_create(ctl);
    lv_obj_remove_style_all(sep);
    lv_obj_set_size(sep, 1, 24);
    lv_obj_set_style_bg_color(sep, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(sep, LV_OPA_10, 0);
    map_btn(ctl, LV_SYMBOL_HOME, 2);

    build_panel(page);
    attr_place();

    view_refresh();
    info_refresh();
    lv_timer_create(poll_timer_cb, 200, NULL);
    lv_timer_create(tick_timer_cb, 1000, NULL);
}
