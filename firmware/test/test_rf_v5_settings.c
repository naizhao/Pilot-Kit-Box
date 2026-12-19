/* V5 settings rows and independent intent fields, never infer gain from bias.
 * cc -std=c11 -Wall -Wextra -Werror -DCONFIG_PK_BOARD_PROFILE_V5=1 \
 *    -I firmware/main -I firmware/components/adsb_link_codec \
 *    -o /tmp/test_rf_v5_settings firmware/test/test_rf_v5_settings.c
 */
#include <assert.h>
#include "settings_page.h"
int main(void)
{
    assert(PK_SETTINGS_ROW_COUNT == 18 && PK_SETTINGS_ROW_WIFI == 14 &&
           PK_SETTINGS_ROW_WIFI_TARGETS == 15 && PK_SETTINGS_ROW_FORMAT == 17);
    assert(PK_SETTINGS_ROW_RECEIVERS == 13 && PK_SETTINGS_ROW_FW_MAINTENANCE == 16);
    assert(PK_SETTINGS_ROW_RAW_UAT >= PK_SETTINGS_ROW_COUNT &&
           PK_SETTINGS_ROW_ANT_ADV >= PK_SETTINGS_ROW_COUNT);
    for (int row = 0; row < PK_SETTINGS_ROW_COUNT; ++row)
        assert(!pk_settings_rf_v5_changes_rf(row));
    assert(pk_settings_rf_v5_changes_rf(PK_SETTINGS_RF_RECOVER));
    assert(pk_settings_rf_v5_changes_rf(PK_SETTINGS_RF_RECOVER + 1));
    assert(!pk_settings_rf_v5_changes_rf(PK_SETTINGS_ROW_RAW_UAT));
    assert(!pk_settings_rf_v5_changes_rf(PK_SETTINGS_ROW_ANT_ADV));
    rf_v5_config_t c={0,5,RF_V5_BIAS_AUTO,RF_V5_BIAS_EXTERNAL};
    const unsigned bits[]={RF_V5_GNSS_BIT,RF_V5_1090_BIT,RF_V5_978_BIT};
    for(int i=0;i<3;i++) {
        c.source_bits=0;assert(pk_settings_rf_v5_update(&c,PK_SETTINGS_RF_SOURCE+i,1));
        assert(c.source_bits==bits[i] && c.gain_bits==5 && c.bias_gnss==1 && c.bias1090==3);
        assert(pk_settings_rf_v5_update(&c,PK_SETTINGS_RF_SOURCE+i,0) && c.source_bits==0);
    }
    for(int i=0;i<3;i++) {
        c.gain_bits=0;assert(pk_settings_rf_v5_update(&c,PK_SETTINGS_RF_GAIN+i,1));
        assert(c.gain_bits==(1u<<i) && c.source_bits==0 && c.bias_gnss==1 && c.bias1090==3);
    }
    c.gain_bits=7;
    for(int value=0;value<=3;value++) {
        assert(pk_settings_rf_v5_update(&c,PK_SETTINGS_RF_BIAS,value) && c.bias_gnss==value && c.gain_bits==7);
        assert(pk_settings_rf_v5_update(&c,PK_SETTINGS_RF_BIAS+1,value) && c.bias1090==value && c.gain_bits==7);
    }
    for (int row = PK_SETTINGS_RF_SOURCE; row < PK_SETTINGS_RF_RECOVER; ++row)
        assert(!pk_settings_rf_v5_update(&c,row,9));
    for (int row = 0; row < PK_SETTINGS_ROW_COUNT; ++row)
        assert(!pk_settings_rf_v5_update(&c,row,1));
    assert(!pk_settings_rf_v5_update(&c,PK_SETTINGS_RF_RECOVER,1));
    assert(!pk_settings_rf_v5_update(&c,PK_SETTINGS_RF_RECOVER+1,1));
    assert(!pk_settings_rf_v5_update(&c,PK_SETTINGS_ROW_RAW_UAT,1));
    assert(!pk_settings_rf_v5_update(&c,PK_SETTINGS_ROW_ANT_ADV,1));
    return 0;
}
