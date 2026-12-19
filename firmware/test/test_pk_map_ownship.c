/* Run from the repository root:
 * cc -std=c11 -Wall -Wextra -Werror -Ifirmware/main firmware/test/test_pk_map_ownship.c -lm -o /tmp/test_pk_map_ownship
 */
#include "pk_map_ownship.h"
#include <assert.h>

int main(void)
{
    pk_map_ownship_t marker = {0};
    pk_map_ownship_observe(&marker, false, PK_OWN_SRC_NONE, NULL);
    assert(!marker.have_fix);

    aircraft_t own = {.lat = 23, .lon = 114, .last_seen_us = 1000000,
                      .have_heading = true, .heading_deg = 123};
    pk_map_ownship_observe(&marker, true, PK_OWN_SRC_GPS, &own);
    assert(marker.have_fix && !marker.have_track);

    own.last_seen_us += 1000000;
    own.lon += .0002;
    pk_map_ownship_observe(&marker, true, PK_OWN_SRC_GPS, &own);
    assert(marker.have_track && fabs(marker.track - 90) < .01);
    pk_map_ownship_observe(&marker, true, PK_OWN_SRC_GPS, &own);
    assert(marker.have_track);

    pk_map_ownship_observe(&marker, false, PK_OWN_SRC_NONE, NULL);
    assert(marker.have_fix && marker.have_track && marker.lon == own.lon);
    own.last_seen_us += 1000000;
    own.lon += .0002;
    pk_map_ownship_observe(&marker, true, PK_OWN_SRC_GPS, &own);
    assert(!marker.have_track);

    own.last_seen_us += 30000001;
    own.lon += .0002;
    pk_map_ownship_observe(&marker, true, PK_OWN_SRC_GPS, &own);
    assert(!marker.have_track);

    own.last_seen_us += 30000000;
    own.lon += .0002;
    pk_map_ownship_observe(&marker, true, PK_OWN_SRC_GPS, &own);
    assert(marker.have_track);
    own.last_seen_us -= 1;
    pk_map_ownship_observe(&marker, true, PK_OWN_SRC_GPS, &own);
    assert(!marker.have_track);

    own.position_us = own.last_seen_us + 1000000;
    own.icao24 = 123;
    pk_map_ownship_observe(&marker, true, PK_OWN_SRC_BOUND_ADSB, &own);
    assert(!marker.have_track && marker.fix_us == own.position_us);
    own.position_us += 1000000;
    own.lon += .0002;
    own.icao24 = 456;
    pk_map_ownship_observe(&marker, true, PK_OWN_SRC_BOUND_ADSB, &own);
    assert(!marker.have_track);

    pk_map_ownship_t stationary = {0};
    own = (aircraft_t){.lat = 23, .lon = 114, .last_seen_us = 1000000};
    pk_map_ownship_observe(&stationary, true, PK_OWN_SRC_GPS, &own);
    own.last_seen_us += 1000000;
    own.lon += .000001;
    pk_map_ownship_observe(&stationary, true, PK_OWN_SRC_GPS, &own);
    assert(!stationary.have_track);
    own.have_ground_speed = true;
    own.ground_speed_kt = 2;
    own.last_seen_us += 1000000;
    own.lon += .000001;
    pk_map_ownship_observe(&stationary, true, PK_OWN_SRC_GPS, &own);
    assert(stationary.have_track);
    own.last_seen_us += 1000000;
    pk_map_ownship_observe(&stationary, true, PK_OWN_SRC_GPS, &own);
    assert(!stationary.have_track);

    assert(pk_map_ownship_radius(4) == 11);
    assert(pk_map_ownship_radius(12) == 15);
    assert(pk_map_ownship_radius(18) == 17);
}
