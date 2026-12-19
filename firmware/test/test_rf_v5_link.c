/* V5 uses real dispatcher but must never advertise V4.13 current/bias controls.
 * cc -std=c11 -Wall -Wextra -Werror -DPK_RF_FRONTEND_V5=1 \
 *   -I firmware/test/host_stubs -I firmware/rp2040 \
 *   -I firmware/components/adsb_link_codec -I firmware/components/rp_cc13xx_codec \
 *   -o /tmp/test_rf_v5_link firmware/test/test_rf_v5_link.c \
 *   firmware/rp2040/p4_link.c firmware/rp2040/gnss_front.c firmware/rp2040/rf_safety.c firmware/rp2040/rf_v5.c \
 *   firmware/components/adsb_link_codec/adsb_link_codec.c && /tmp/test_rf_v5_link
 */
#include "test_gnss_front_link.c"
