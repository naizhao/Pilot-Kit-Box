/* Exact wire offsets, refusal before output mutation, and version limits.
 * cc -std=c11 -Wall -Wextra -Werror -I firmware/components/adsb_link_codec \
 *    -o /tmp/test_fw_update_protocol firmware/test/test_fw_update_protocol.c
 */
#include <assert.h>
#include <string.h>
#include "fw_update_protocol.h"
int main(void) {
    pk_fw_semver_t sem;
    assert(pk_fw_semver_parse("v5.0.0",6,&sem) && sem.major==5);
    assert(!pk_fw_semver_parse("5.00.0",6,&sem));
    assert(!pk_fw_semver_parse("65536.0.0",9,&sem));
    assert(!pk_fw_semver_parse("5.0.0-beta",10,&sem));
    assert(!pk_fw_semver_parse("5.0",3,&sem));
    uint32_t build;
    assert(pk_fw_build_parse("4294967295",10,&build) && build==UINT32_MAX);
    assert(!pk_fw_build_parse("4294967296",10,&build));
    assert(!pk_fw_build_parse("01",2,&build) && !pk_fw_build_parse("0",1,&build));
    pk_fw_version_t v={5,0,0,1},newer={5,0,0,2};
    assert(pk_fw_version_compare(&newer,&v)>0);
    pk_fw_cap_t cap={.boot=0x11223344,.rp={0,1,0,1},.cc13={0,2,0,1},
        .known_bits=3,.rp_max_logical=100000,.chunk_max=128,.caps=15};
    uint8_t p[160];memset(p,0xa5,sizeof p);
    assert(pk_fw_cap_encode(p,sizeof p,&cap)==34);
    assert(p[0]==1 && p[1]==5 && p[2]==0x44 && p[5]==0x11 && p[26]==3 && p[31]==128 && p[33]==15 && p[34]==0xa5);
    pk_fw_cap_t cd={0};assert(pk_fw_cap_decode(&cd,p,34) && cd.rp.build==1 && cd.cc13.minor==2);
    p[26]=0;assert(!pk_fw_cap_decode(&cd,p,34));
    assert(cd.known_bits==3); /* failed parse does not partially replace state */
    pk_fw_begin_t begin={.boot=7,.transfer=9,.p4=v,.target=PK_FW_TARGET_RP,
        .logical=87052,.physical=87296,.physical_crc=0x12345678,.firmware={0,1,0,1},.min_p4={5,0,0}};
    assert(pk_fw_begin_encode(p,sizeof p,&begin)==59 && p[18]==1);
    pk_fw_begin_t decoded={0};assert(pk_fw_begin_decode(&decoded,p,59));
    assert(decoded.logical==87052 && decoded.physical_crc==0x12345678);
    begin.physical--;assert(!pk_fw_begin_encode(p,sizeof p,&begin));begin.physical++;
    begin.expected_bl=1;assert(!pk_fw_begin_encode(p,sizeof p,&begin));
    begin=(pk_fw_begin_t){.boot=7,.transfer=9,.p4=v,.target=PK_FW_TARGET_CC13,.logical=0x58000,
        .physical=0x58000,.firmware={0,2,0,1},.min_p4={5,0,0},.expected_bl=0xc5ff0dc5};
    assert(pk_fw_begin_encode(p,sizeof p,&begin)==59);
    const uint32_t mutations[]={0x01000000,1,0x100,0x10000};
    for(unsigned i=0;i<4;i++) {begin.expected_bl^=mutations[i];assert(!pk_fw_begin_encode(p,sizeof p,&begin));begin.expected_bl^=mutations[i];}
    begin.expected_image=1;assert(!pk_fw_begin_encode(p,sizeof p,&begin));
    uint8_t bytes[128];memset(bytes,0x5a,sizeof bytes);
    pk_fw_chunk_t chunk={.boot=7,.transfer=9,.offset=128,.data=bytes,.size=128};
    assert(pk_fw_chunk_encode(p,sizeof p,&chunk)==140);
    pk_fw_chunk_t ch={0};assert(pk_fw_chunk_decode(&ch,p,140) && ch.offset==128 && ch.size==128 && ch.data[127]==0x5a);
    assert(!pk_fw_chunk_decode(&ch,p,141) && !pk_fw_chunk_decode(&ch,p,12));
    pk_fw_status_t status={.boot=7,.transfer=9,.target=1,.stage=PK_FW_STAGE_READY,.result=PK_FW_OK,.received=87052};
    assert(pk_fw_status_encode(p,sizeof p,&status)==20 && !p[11]);
    pk_fw_status_t st;assert(pk_fw_status_decode(&st,p,20));p[11]=1;assert(!pk_fw_status_decode(&st,p,20));
    pk_fw_command_t command={7,9};assert(pk_fw_command_encode(p,sizeof p,&command)==8);
    pk_fw_command_t co;assert(pk_fw_command_decode(&co,p,8) && !pk_fw_command_decode(&co,p,9));
    pk_fw_service_request_t service={7,9,PK_FW_SERVICE_ENTER_BOOTROM};
    assert(pk_fw_service_request_encode(p,sizeof p,&service)==10 && p[9]==0);
    pk_fw_service_request_t sr;assert(pk_fw_service_request_decode(&sr,p,10));p[9]=1;assert(!pk_fw_service_request_decode(&sr,p,10));
    pk_fw_service_state_t service_state={7,9,PK_FW_SERVICE_ENTER_BOOTROM,PK_FW_OK,PK_FW_SERVICE_ACCEPTED};
    assert(pk_fw_service_state_encode(p,sizeof p,&service_state)==12 && !p[11]);
    pk_fw_service_state_t ss;assert(pk_fw_service_state_decode(&ss,p,12));
    return 0;
}
