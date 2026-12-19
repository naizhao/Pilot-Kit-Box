/* GPTXT is auxiliary when V4.13 current sensing controls antenna state.
 * cc -std=c11 -Wall -Wextra -Werror -O2 -I firmware/test/host_stubs \
 *   -I firmware/main -o /tmp/test_gnss_front_gps firmware/test/test_gnss_front_gps.c \
 *   firmware/main/gps_task.c firmware/main/gps_nmea.c firmware/main/pk_clock.c -lm \
 *   && /tmp/test_gnss_front_gps
 */
#define main original_gps_tests
#include "test_gps_fix_freshness.c"
#undef main
#include <assert.h>
int main(void) {
    pk_gps_state_init();
    pk_gps_antenna_source_confirmed(PK_GPS_SOURCE_EXTERNAL);
    pk_gps_frontend_status(true,PK_GPS_ANT_OPEN);
    feed("GPTXT,01,01,01,ANTENNA OK");
    pk_gps_state_t s;pk_gps_get(&s);
    assert(s.ant_status==PK_GPS_ANT_OPEN && s.module_ant_status==PK_GPS_ANT_OK);
    pk_gps_frontend_status(true,PK_GPS_ANT_SHORT);
    feed("GPTXT,01,01,01,ANTENNA OK");pk_gps_get(&s);
    assert(s.ant_status==PK_GPS_ANT_SHORT);
    pk_gps_frontend_status(false,PK_GPS_ANT_UNKNOWN);
    feed("GPTXT,01,01,01,ANTENNA OK");pk_gps_get(&s);
    assert(s.ant_status==PK_GPS_ANT_OK);
    puts("GNSS front GPS evidence: PASS");
}
