#pragma once

#include <math.h>
#include "own_ship.h"

typedef struct {
    bool have_fix, continuous, have_track;
    double lat, lon;
    float track;
    int64_t fix_us;
    pk_own_src_t source;
    uint32_t icao;
} pk_map_ownship_t;

/* Use the position timestamp, independent of the most recent ADS-B frame. */
static inline void pk_map_ownship_observe(pk_map_ownship_t *m, bool valid,
                                          pk_own_src_t source, const aircraft_t *fix)
{
    if (!valid) {
        m->continuous = false;
        return;
    }
    int64_t stamp = source == PK_OWN_SRC_GPS ? fix->last_seen_us : fix->position_us;
    if (stamp <= 0 || !isfinite(fix->lat) || !isfinite(fix->lon)) {
        m->continuous = false;
        return;
    }
    bool same_source = m->source == source && m->icao == fix->icao24;
    if (same_source && stamp <= m->fix_us) {
        if (stamp < m->fix_us || !m->continuous) {
            m->have_track = false;
            m->continuous = false;
        }
        return;
    }

    /* App d9f91188: consecutive measured fixes, a 30 s gap limit,
     * and either 1 m/s observed speed or 3 m displacement. */
    m->have_track = false;
    if (m->continuous && same_source && stamp > m->fix_us &&
        stamp - m->fix_us <= 30000000 &&
        (m->lat != fix->lat || m->lon != fix->lon)) {
        const double radians = 3.141592653589793 / 180.0;
        double a = m->lat * radians, b = fix->lat * radians;
        double dl = (fix->lon - m->lon) * radians;
        double sin_lat = sin((b - a) / 2), sin_lon = sin(dl / 2);
        double hav = sin_lat * sin_lat + cos(a) * cos(b) * sin_lon * sin_lon;
        double distance = 2 * 6371000 * asin(sqrt(fmin(1, fmax(0, hav))));
        if ((fix->have_ground_speed && fix->ground_speed_kt * (1852.0 / 3600) >= 1) ||
            distance >= 3) {
            double east = sin(dl) * cos(b);
            double north = cos(a) * sin(b) - sin(a) * cos(b) * cos(dl);
            double bearing = atan2(east, north) / radians;
            m->track = (float)(bearing < 0 ? bearing + 360 : bearing);
            m->have_track = true;
        }
    }
    m->have_fix = m->continuous = true;
    m->lat = fix->lat;
    m->lon = fix->lon;
    m->source = source;
    m->fix_us = stamp;
    m->icao = fix->icao24;
}

static inline float pk_map_ownship_radius(unsigned zoom)
{
    if (zoom <= 8) return 10 + zoom * .25f;
    if (zoom <= 12) return 12 + (zoom - 8) * .75f;
    return 15 + (zoom < 18 ? zoom - 12 : 6) / 3.0f;
}
