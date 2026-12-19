/*
 * pk_ui_theme.h — Unified UI v2 Garmin Avionics Day / Night Design Tokens.
 *
 * Single source of truth for colors shared across pk_shell and all legacy/modal
 * pages (Airband, Recordings, Settings, Diagnostics, Calibration, Firmware OTA,
 * Antenna Sweep, Search, Airport Detail, Keyboard).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "display.h"
#ifdef ESP_PLATFORM
#include "pk_shell.h"
#endif

typedef struct {
    uint16_t bg;
    uint16_t topbar;
    uint16_t surface;
    uint16_t surface2;
    uint16_t deep;
    uint16_t border;
    uint16_t text;
    uint16_t muted;
    uint16_t accent;
    uint16_t accent_bg;
    uint16_t green;
    uint16_t green_bg;
    uint16_t amber;
    uint16_t red;
    uint16_t red_bg;
} pk_theme_t;

static inline bool pk_ui_theme_is_day(void)
{
#ifdef ESP_PLATFORM
    return pk_shell_is_day_theme();
#else
    return false;
#endif
}

static inline pk_theme_t pk_ui_theme_get(bool day)
{
    if (day) {
        return (pk_theme_t){
            .bg        = pk_rgb565(0xE7, 0xED, 0xF4),
            .topbar    = pk_rgb565(0xD8, 0xE2, 0xEE),
            .surface   = pk_rgb565(0xFF, 0xFF, 0xFF),
            .surface2  = pk_rgb565(0xEE, 0xF3, 0xF8),
            .deep      = pk_rgb565(0xE2, 0xEA, 0xF2),
            .border    = pk_rgb565(0xB8, 0xC6, 0xD8),
            .text      = pk_rgb565(0x0F, 0x17, 0x2A),
            .muted     = pk_rgb565(0x47, 0x55, 0x69),
            .accent    = pk_rgb565(0x02, 0x84, 0xC7),
            .accent_bg = pk_rgb565(0xDB, 0xEE, 0xFB),
            .green     = pk_rgb565(0x16, 0xA3, 0x4A),
            .green_bg  = pk_rgb565(0xDC, 0xFC, 0xE7),
            .amber     = pk_rgb565(0xD9, 0x77, 0x06),
            .red       = pk_rgb565(0xDC, 0x26, 0x26),
            .red_bg    = pk_rgb565(0xFC, 0xE1, 0xE1),
        };
    }
    return (pk_theme_t){
        .bg        = pk_rgb565(0x0C, 0x11, 0x18),
        .topbar    = pk_rgb565(0x0F, 0x16, 0x21),
        .surface   = pk_rgb565(0x15, 0x1D, 0x28),
        .surface2  = pk_rgb565(0x1C, 0x27, 0x36),
        .deep      = pk_rgb565(0x0E, 0x15, 0x20),
        .border    = pk_rgb565(0x2C, 0x3C, 0x52),
        .text      = pk_rgb565(0xF0, 0xF4, 0xF8),
        .muted     = pk_rgb565(0x8F, 0xA3, 0xBC),
        .accent    = pk_rgb565(0x38, 0xBD, 0xF8),
        .accent_bg = pk_rgb565(0x13, 0x2F, 0x45),
        .green     = pk_rgb565(0x22, 0xC5, 0x5E),
        .green_bg  = pk_rgb565(0x11, 0x33, 0x24),
        .amber     = pk_rgb565(0xF5, 0x9E, 0x0B),
        .red       = pk_rgb565(0xEF, 0x44, 0x44),
        .red_bg    = pk_rgb565(0x3A, 0x18, 0x1D),
    };
}

static inline pk_theme_t pk_ui_theme_current(void)
{
    return pk_ui_theme_get(pk_ui_theme_is_day());
}
