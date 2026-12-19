/* Fixed V5 RF wire contract, independent byte expectations.
 * cc -std=c11 -Wall -Wextra -Werror -I firmware/components/adsb_link_codec \
 *    -o /tmp/test_rf_v5_protocol firmware/test/test_rf_v5_protocol.c
 */
#include <assert.h>
#include <limits.h>
#include <string.h>
#include "rf_v5_protocol.h"

int main(void)
{
    assert(ADSB_LINK_MSG_RF_V5_CAP==0x28 && ADSB_LINK_MSG_RF_V5_REQ==0x29 && ADSB_LINK_MSG_RF_V5_STATE==0x2a);
    const uint8_t cap[]={1,5,0x44,0x33,0x22,0x11};
    uint32_t boot=0;
    assert(rf_v5_cap_decode(&boot,cap,sizeof cap) && boot==0x11223344u);
    assert(!rf_v5_cap_decode(&boot,cap,sizeof cap-1));
    uint8_t bad_cap[6];memcpy(bad_cap,cap,6);bad_cap[1]=2;
    assert(!rf_v5_cap_decode(&boot,bad_cap,6));
    memset(bad_cap+2,0,4);assert(!rf_v5_cap_decode(&boot,bad_cap,6));
    rf_v5_request_t r={.boot=0x11223344,.session=0x55667788,.operation=0x12345678,
        .config={.source_bits=3,.gain_bits=5,.bias_gnss=RF_V5_BIAS_AUTO,.bias1090=RF_V5_BIAS_EXTERNAL},.recover_mask=2};
    const uint8_t golden[]={0x44,0x33,0x22,0x11,0x88,0x77,0x66,0x55,0x78,0x56,0x34,0x12,3,5,1,3,2};
    uint8_t p[RF_V5_STATE_LEN];memset(p,0xa5,sizeof p);
    assert(rf_v5_request_encode(p,RF_V5_REQ_LEN,&r));
    assert(memcmp(p,golden,sizeof golden)==0 && p[RF_V5_REQ_LEN]==0xa5);
    rf_v5_request_t decoded={0};
    assert(rf_v5_request_decode(&decoded,golden,sizeof golden));
    assert(decoded.boot==r.boot && decoded.session==r.session && decoded.operation==r.operation);
    assert(rf_v5_config_equal(&decoded.config,&r.config) && decoded.recover_mask==2);
    for(unsigned i=12;i<=16;i++) {
        memcpy(p,golden,sizeof golden);p[i]=0xff;
        rf_v5_request_t before=decoded;
        assert(!rf_v5_request_decode(&decoded,p,sizeof golden));
        assert(memcmp(&before,&decoded,sizeof before)==0);
    }
    for(unsigned i=0;i<12;i+=4) {
        memcpy(p,golden,sizeof golden);memset(p+i,0,4);
        assert(!rf_v5_request_decode(&decoded,p,sizeof golden));
    }
    assert(!rf_v5_request_encode(p,RF_V5_REQ_LEN-1,&r));
    rf_v5_state_t s={.boot=0x11223344,.session=0x55667788,.operation=0x12345678,.generation=0x87654321,
        .source_bits=3,.gain_bits=5,.bias_en_bits=1,.latched_fault_bits=2,.raw_fault_bits=2,
        .sample_valid_bits=3,.full_scale_bits=1,.ready=1,.status_gnss=RF_V5_STATUS_POWERED,.status1090=RF_V5_STATUS_HW_FAULT,
        .sample_age_gnss_ms=0x1234,.sample_age1090_ms=0x5678,
        .current_gnss_ua=-1234,.bus_gnss_mv=-8,.current1090_ua=123456,.bus1090_mv=3300};
    assert(rf_v5_state_encode(p,sizeof p,&s));
    assert(p[12]==0x21 && p[15]==0x87 && p[16]==3 && p[23]==1);
    assert(p[26]==0x34 && p[27]==0x12 && p[28]==0x78 && p[29]==0x56);
    const uint8_t negative_ua[]={0x2e,0xfb,0xff,0xff};
    assert(memcmp(p+30,negative_ua,4)==0 && p[34]==0xf8 && p[37]==0xff);
    rf_v5_state_t state={0};assert(rf_v5_state_decode(&state,p,sizeof p));
    assert(state.current_gnss_ua==-1234 && state.bus_gnss_mv==-8 && state.current1090_ua==123456 && state.bus1090_mv==3300);
    assert(state.sample_age_gnss_ms==0x1234 && state.sample_age1090_ms==0x5678);
    for(unsigned i=16;i<=23;i++) {
        uint8_t bad[RF_V5_STATE_LEN];memcpy(bad,p,sizeof bad);bad[i]=0xff;
        assert(!rf_v5_state_decode(&state,bad,sizeof bad));
    }
    s.session=0;s.operation=0;s.bias_en_bits=0;
    assert(rf_v5_state_encode(p,sizeof p,&s));
    s.operation=1;assert(!rf_v5_state_encode(p,sizeof p,&s));
    s.operation=0;s.boot=0;assert(!rf_v5_state_encode(p,sizeof p,&s));
    s.boot=1;s.generation=0;assert(!rf_v5_state_encode(p,sizeof p,&s));
    return 0;
}
