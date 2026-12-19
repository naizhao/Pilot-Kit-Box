/* Shared identity parser and chunk-boundary/duplicate rejection.
 * cc -std=c11 -Wall -Wextra -Werror -I firmware/components/adsb_link_codec -o /tmp/test_fw_identity firmware/test/test_fw_identity.c
 */
#include "fw_identity.h"
#include <assert.h>
int main(void) {
    const char text[]="noise\0PK_FW_IDENTITY_V1|rp2040|v5|0.1.0|1|5.0.0\0tail";
    pk_fw_version_t version={0,1,0,1};pk_fw_semver_t min={5,0,0};
    assert(pk_fw_identity_find(text,sizeof text,1,&version,&min));
    const char prefix_then_record[]="PK_FW_IDENTITY_V1|\0PK_FW_IDENTITY_V1|rp2040|v5|0.1.0|1|5.0.0";
    assert(pk_fw_identity_find(prefix_then_record,sizeof prefix_then_record,1,&version,&min));
    const char v_prefix[]="PK_FW_IDENTITY_V1|rp2040|v5|v0.1.0|1|v5.0.0";
    assert(pk_fw_identity_find(v_prefix,sizeof v_prefix,1,&version,&min));
    const char format_then_record[]="PK_FW_IDENTITY_V1|%s|v5|%u.%u.%u|%u|%u.%u.%u\0PK_FW_IDENTITY_V1|rp2040|v5|0.1.0|1|5.0.0";
    assert(pk_fw_identity_find(format_then_record,sizeof format_then_record,1,&version,&min));
    for(size_t split=0;split<sizeof text;split++) {
        pk_fw_identity_scan_t s;pk_fw_identity_scan_init(&s);
        pk_fw_identity_scan_update(&s,text,split);pk_fw_identity_scan_update(&s,text+split,sizeof text-split);
        assert(pk_fw_identity_scan_finish(&s,1,&version,&min));
    }
    assert(!pk_fw_identity_find(text,sizeof text,2,&version,&min));
    const char record[]="PK_FW_IDENTITY_V1|rp2040|v5|0.1.0|1|5.0.0";
    assert(!pk_fw_identity_find(record,sizeof record-1,1,&version,&min));
    char duplicate[256];memcpy(duplicate,record,sizeof record);memcpy(duplicate+sizeof record,record,sizeof record);
    assert(!pk_fw_identity_find(duplicate,2*sizeof record,1,&version,&min));
    const char *bad[]={"PK_FW_IDENTITY_V1|rp2040|v5|0.1.0|0|5.0.0",
        "PK_FW_IDENTITY_V1|rp2040|v4|0.1.0|1|5.0.0",
        "PK_FW_IDENTITY_V1|rp2040|v5|0.1.0|01|5.0.0","PK_FW_IDENTITY_V1|rp2040|v5|0.1.0|1|5.0.0|extra"};
    for(unsigned i=0;i<sizeof bad/sizeof *bad;i++)assert(!pk_fw_identity_find(bad[i],strlen(bad[i])+1,1,&version,&min));
    return 0;
}
