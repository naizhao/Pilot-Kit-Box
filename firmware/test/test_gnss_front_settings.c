/* New front-end keeps the onboard segment first; external modes are explicit.
 * cc -std=c11 -Wall -Wextra -Werror -I firmware/main \
 *   -o /tmp/test_gnss_front_settings firmware/test/test_gnss_front_settings.c \
 *   && /tmp/test_gnss_front_settings
 */
#include "settings_page.h"
#include <assert.h>
int main(void) {
    assert(pk_settings_gnss_front_segment(true,0)==0);
    assert(pk_settings_gnss_front_segment(true,2)==0);
    assert(pk_settings_gnss_front_segment(false,0)==1);
    assert(pk_settings_gnss_front_segment(false,1)==2);
    assert(pk_settings_gnss_front_segment(false,2)==3);
    assert(pk_settings_gnss_front_mode(1)==0);
    assert(pk_settings_gnss_front_mode(2)==1);
    assert(pk_settings_gnss_front_mode(3)==2);
    assert(pk_settings_gnss_front_mode(4)==-1);
}
