/* Five-column ASCII manifest, real parser and independent expected values.
 * cc -std=c11 -Wall -Wextra -Werror -I firmware/main -I firmware/components/adsb_link_codec \
 *    -o /tmp/test_fw_manifest firmware/test/test_fw_manifest.c firmware/main/pk_fw_manifest.c
 */
#include "pk_fw_manifest.h"
#include <assert.h>
#include <string.h>
#define HASH "00112233445566778899aAbBcCdDeEfF00112233445566778899aabbccddeeff"
static const char valid[]=" \t# image versions\r\n\nfirmware.bin v5.0.0 1 5.0.0 " HASH "\r\n"
    "adsb1090.bin 0.1.0 2 v5.0.0 " HASH "\n"
    "adsb978_cc13.bin 0.2.0 3 5.0.0 " HASH;
int main(void){
 pk_fw_manifest_entry_t e={0};
 assert(pk_fw_manifest_find(valid,strlen(valid),0,&e)==PK_FW_MANIFEST_ENTRY);
 assert(e.component==0&&e.version.major==5&&e.version.build==1&&e.sha256[0]==0&&e.sha256[1]==0x11&&e.sha256[15]==0xff);
 assert(pk_fw_manifest_find(valid,strlen(valid),1,&e)==PK_FW_MANIFEST_ENTRY&&e.version.build==2);
 assert(pk_fw_manifest_find(valid,strlen(valid),2,&e)==PK_FW_MANIFEST_ENTRY&&e.version.minor==2);
 assert(pk_fw_manifest_find("# only comments",15,0,&e)==PK_FW_MANIFEST_NOT_FOUND);
 const char *bad[]={
 "../firmware.bin 5.0.0 1 5.0.0 " HASH,
 "unknown.bin 5.0.0 1 5.0.0 " HASH,
 "firmware.bin 5.0 1 5.0.0 " HASH,
 "firmware.bin 5.00.0 1 5.0.0 " HASH,
 "firmware.bin 5.0.0-beta 1 5.0.0 " HASH,
 "firmware.bin 5.0.0 0 5.0.0 " HASH,
 "firmware.bin 5.0.0 01 5.0.0 " HASH,
 "firmware.bin 5.0.0 4294967296 5.0.0 " HASH,
 "firmware.bin 5.0.0 1 5.0.0",
 "firmware.bin 5.0.0 1 5.0.0 " HASH " # inline",
 "firmware.bin 5.0.0 1 5.0.0 001122",
 "firmware.bin 5.0.0 1 5.0.0 00112233445566778899aabbccddeeff00112233445566778899aabbccddeefg"
 };
 for(unsigned i=0;i<sizeof bad/sizeof *bad;i++){
  pk_fw_manifest_entry_t before=e;
  assert(pk_fw_manifest_parse_line(bad[i],strlen(bad[i]),&e)==PK_FW_MANIFEST_INVALID);
  assert(memcmp(&e,&before,sizeof e)==0);
 }
 char duplicate[1024];strcpy(duplicate,valid);strcat(duplicate,"\nfirmware.bin 5.0.0 2 5.0.0 " HASH);
 assert(pk_fw_manifest_find(duplicate,strlen(duplicate),0,&e)==PK_FW_MANIFEST_INVALID);
 strcpy(duplicate,valid);strcat(duplicate,"\nunknown.bin 5.0.0 2 5.0.0 " HASH);
 assert(pk_fw_manifest_find(duplicate,strlen(duplicate),0,&e)==PK_FW_MANIFEST_INVALID);
 assert(pk_fw_manifest_parse_line(" \t# comment\r",12,&e)==PK_FW_MANIFEST_SKIP);
 const char nul[]={0};assert(pk_fw_manifest_parse_line(nul,1,&e)==PK_FW_MANIFEST_INVALID);
 const char nonascii[]={(char)0x80};assert(pk_fw_manifest_parse_line(nonascii,1,&e)==PK_FW_MANIFEST_INVALID);
 return 0;
}
