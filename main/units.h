#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

/* All format helpers use the units selected in settings (units_t) */
void fmt_altitude(char *buf, size_t len, uint8_t units, int32_t ft, bool on_ground);
void fmt_speed(char *buf, size_t len, uint8_t units, float kt);
void fmt_distance(char *buf, size_t len, uint8_t units, float nm);
void fmt_vrate(char *buf, size_t len, uint8_t units, int32_t fpm);
/* Distance unit name and the factor that converts nautical miles to it */
const char *dist_unit(uint8_t units);
double nm_to_unit(uint8_t units);
/* "N", "NE", ... for a bearing in degrees */
const char *compass16(float deg);
