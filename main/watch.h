#pragma once
/*
 * Watchlist matching. The list is free text, entries separated by commas (or spaces/semicolons):
 *   A388, B748     aircraft type (ICAO type code)
 *   BAW, RYR       airline (first three letters of the callsign)
 *   DLH4AB         exact callsign
 *   OE-LAA         registration (the dash is optional)
 *   3C6444         ICAO hex address
 *   MIL            any military aircraft
 * Case doesn't matter.
 */
#include <stdbool.h>
#include <stddef.h>
#include "services.h"

/* true if the aircraft matches an entry; why gets a short reason, e.g. "Type A388" */
bool watch_match(const char *list, const aircraft_t *a, char *why, size_t why_len);
