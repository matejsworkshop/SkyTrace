#pragma once
/*
 * Daily statistics of the aircraft inside the search radius: how many different aircraft were seen,
 * the records of the day, the most common airlines and types, and aircraft per hour. Starts over at
 * local midnight and is saved to NVS (every few minutes), so a restart keeps the day's numbers.
 */
#include <stdbool.h>
#include <stdint.h>
#include "services.h"

#define STATS_TOP 5

typedef struct {
    bool set;
    char name[10];       /* callsign or registration */
    char type[8];
    int32_t value;       /* feet / knots / distance in nm x 100 */
} stats_rec_t;

typedef struct {
    char code[8];        /* airline: callsign prefix, type: ICAO type code */
    char name[24];       /* airline: operator name, type: description */
    uint16_t n;
} stats_count_t;

typedef struct {
    bool valid;          /* false until the clock is set */
    int32_t day;         /* YYYYMMDD (local) */
    uint16_t unique;     /* different aircraft today */
    uint16_t military;
    uint16_t hours[24];  /* aircraft first seen in each hour */
    stats_rec_t highest, fastest, closest;
    stats_count_t airlines[STATS_TOP], types[STATS_TOP];   /* most common first */
    int n_airlines, n_types;                              /* how many different */
    uint32_t version;
} stats_t;

void daystats_init(void);
/* aircraft from one radar update (services task) */
void daystats_add(const aircraft_t *list, int n);
void daystats_get(stats_t *out);
uint32_t daystats_version(void);
