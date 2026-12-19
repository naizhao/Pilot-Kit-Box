/*
 * pk_aviation_icons.h — Procedural Country Flags & Airline Livery Badges.
 *
 * Crisp RGB565 mini-icons rendered directly into the 800x480 framebuffer:
 *   - Country Flag:   21x14 px (3:2 standard aspect) with 1 px hairline border.
 *   - Airline Badge:  32x16 px rounded tail-livery pill with slanted brand stripe
 *                     and centered IATA/ICAO code.
 *
 * Zero heap allocation, zero external assets, Day & Night theme safe.
 */
#pragma once

#include <stdint.h>

#include "airline_codes.h"
#include "pk_ui_theme.h"

#define PK_FLAG_W          21
#define PK_FLAG_H          14
#define PK_AIRLINE_BADGE_W 34
#define PK_AIRLINE_BADGE_H 16

/* Draw a 21x14 country flag for ISO-3166-1 alpha-2 code (e.g. "CN", "US", "HK").
 * Falls back to a clean 2-letter ISO code pill for uncommon territories.
 * Returns PK_FLAG_W (21) if drawn, 0 if iso2 is NULL/empty. */
int pk_draw_country_flag(uint16_t *fb, int x, int y,
                         const char *iso2, uint16_t border_col);

/* Draw a 34x16 airline tail-livery badge (authentic livery colors for 70+
 * major global & Asian carriers, deterministic high-contrast palette for all
 * other airlines in airline_codes.c).
 * Returns PK_AIRLINE_BADGE_W (34) if drawn, 0 if al is NULL. */
int pk_draw_airline_badge(uint16_t *fb, int x, int y,
                          const pk_airline_t *al, const pk_theme_t *th);
