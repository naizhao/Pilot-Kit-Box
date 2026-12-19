/* Compile once per explicit profile; expected values are P4-side GPIO numbers.
 * cc -std=c11 -D_DEFAULT_SOURCE -Wall -Wextra -Werror -DCONFIG_PK_BOARD_PROFILE_V5=1 \
 *    -I firmware/main -o /tmp/test_pk_board_pins firmware/test/test_pk_board_pins.c \
 *    firmware/main/pk_board.c -lm
 */
#include <assert.h>
#include <string.h>
#include "pk_board.h"

int main(void)
{
#if defined(CONFIG_PK_BOARD_PROFILE_V5)
    assert(strcmp(pk_board_build_identity,"PK_BOARD_PROFILE=v5")==0);
    assert(pk_board_profile() == PK_BOARD_PROFILE_V5);
    assert(strcmp(pk_board_profile_name(pk_board_profile()), "v5") == 0);
    assert(PK_BOARD_GPS_TX_PIN == 3);
    assert(PK_BOARD_GPS_RX_PIN == 2);
    assert(PK_BOARD_GPS_PPS_PIN == 21);
    assert(PK_BOARD_VHF_SDATA_PIN == 49);
    assert(PK_BOARD_VHF_LRCK_PIN == 4);
    assert(PK_BOARD_VHF_DOUT_PIN == 51);
    assert(PK_BOARD_SW3_SENSE_PIN == 52);
#else
#if defined(CONFIG_PK_BOARD_PROFILE_V3)
    assert(strcmp(pk_board_build_identity,"PK_BOARD_PROFILE=v3")==0);
    assert(pk_board_profile() == PK_BOARD_PROFILE_V3);
#else
    assert(strcmp(pk_board_build_identity,"PK_BOARD_PROFILE=v4")==0);
    assert(pk_board_profile() == PK_BOARD_PROFILE_V4);
#endif
    assert(PK_BOARD_GPS_TX_PIN == 49);
    assert(PK_BOARD_GPS_RX_PIN == 51);
    assert(PK_BOARD_GPS_PPS_PIN == 50);
    assert(PK_BOARD_VHF_SDATA_PIN == 47);
    assert(PK_BOARD_VHF_LRCK_PIN == 52);
    assert(PK_BOARD_VHF_DOUT_PIN == 48);
    assert(PK_BOARD_SW3_SENSE_PIN == 4);
#endif
    return 0;
}
