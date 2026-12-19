/* Legacy and GNSS-only hardware must not advertise or drive the 978 selector.
 * cc -std=c11 -Wall -Wextra -Werror -DPK_GNSS_FRONT_V413=0 -DPK_UAT_FRONT_V413=0 \
 * -I firmware/test/host_stubs -I firmware/rp2040 -I firmware/components/adsb_link_codec \
 * -I firmware/components/rp_cc13xx_codec -o /tmp/test_uat_front_legacy \
 * firmware/test/test_uat_front_legacy.c firmware/rp2040/p4_link.c \
 * firmware/rp2040/gnss_front.c firmware/rp2040/rf_safety.c \
 * firmware/components/adsb_link_codec/adsb_link_codec.c && /tmp/test_uat_front_legacy
 */
#include "test_uat_front_link.c"
