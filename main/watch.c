#include "watch.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

static bool is_sep(char c)
{
    return c == ',' || c == ';' || c == ' ' || c == '\n' || c == '\t';
}

/* upper case, without dashes (registrations are matched with or without them) */
static void norm(const char *src, char *dst, size_t len)
{
    size_t n = 0;
    for (; *src && n + 1 < len; src++) {
        if (*src == '-') continue;
        dst[n++] = (char)toupper((unsigned char)*src);
    }
    dst[n] = 0;
}

static bool is_hex6(const char *t)
{
    if (strlen(t) != 6) return false;
    for (; *t; t++) {
        if (!isxdigit((unsigned char)*t)) return false;
    }
    return true;
}

static bool match_token(const char *tok, const aircraft_t *a, char *why, size_t why_len)
{
    char call[12], reg[16], type[10], hex[8];
    norm(a->flight, call, sizeof(call));
    norm(a->reg, reg, sizeof(reg));
    norm(a->type, type, sizeof(type));
    norm(a->hex, hex, sizeof(hex));

    if (strcmp(tok, "MIL") == 0 && a->military) {
        snprintf(why, why_len, "Military");
        return true;
    }
    if (type[0] && strcmp(tok, type) == 0) {
        snprintf(why, why_len, "Type %s", a->type);
        return true;
    }
    if (call[0] && strcmp(tok, call) == 0) {
        snprintf(why, why_len, "Flight %s", a->flight);
        return true;
    }
    /* airline: three letters, then the callsign continues with a digit */
    if (strlen(tok) == 3 && isalpha((unsigned char)tok[0]) && strncmp(call, tok, 3) == 0 &&
        isdigit((unsigned char)call[3])) {
        snprintf(why, why_len, "Airline %s", tok);
        return true;
    }
    if (reg[0] && strcmp(tok, reg) == 0) {
        snprintf(why, why_len, "Registration %s", a->reg);
        return true;
    }
    if (is_hex6(tok) && strcmp(tok, hex) == 0) {
        snprintf(why, why_len, "Address %s", a->hex);
        return true;
    }
    return false;
}

bool watch_match(const char *list, const aircraft_t *a, char *why, size_t why_len)
{
    const char *p = list;
    while (*p) {
        while (*p && is_sep(*p)) p++;
        const char *start = p;
        while (*p && !is_sep(*p)) p++;
        size_t n = (size_t)(p - start);
        if (!n || n >= 16) continue;
        char raw[16], tok[16];
        memcpy(raw, start, n);
        raw[n] = 0;
        norm(raw, tok, sizeof(tok));
        if (tok[0] && match_token(tok, a, why, why_len)) return true;
    }
    return false;
}
