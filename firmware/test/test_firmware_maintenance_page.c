/* Real page rendering/touch actions with controlled backend snapshots.
 * cc -std=c11 -Wall -Wextra -Werror -DCONFIG_PK_BOARD_PROFILE_V5=1 \
 *   -I firmware/test/host_stubs -I firmware/main -I firmware/components/adsb_link_codec \
 *   -o /tmp/test_firmware_maintenance_page firmware/test/test_firmware_maintenance_page.c \
 *   firmware/main/firmware_maintenance_page.c firmware/main/i18n_catalog.c -lm
 */
#include "firmware_maintenance_page.h"
#include "pk_p4_update.h"
#include "adsb_link_task.h"
#include "pk_firmware_update.h"
#include "pk_usb_service.h"
#include "pk_boot_health.h"
#include "pk_board.h"
#include "ui_state.h"
#include "i18n.h"
#include "pfd_aa_text.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
static pk_p4_update_status_t p4;
static uint8_t guard_bits;
static pk_firmware_update_status_t sub;
static pk_usb_service_status_t usb;
static pk_fw_manifest_entry_t candidate[3],bound_candidate;
static bool have_candidate[3],sweep;
static pk_boot_health_state_t health;
static pk_board_profile_t board;
static unsigned p4_starts,sub_starts,usb_calls,usb_blank_calls,usb_console_calls,cancels;
static bool last_confirmed;
static uint8_t last_target;
static pk_ui_mode_t mode;
static char drawn[16384];
static uint16_t framebuffer[800*480];
pk_board_profile_t pk_board_profile(void){return board;}
pk_boot_health_state_t pk_boot_health_status(void){return health;}
pk_fw_version_t pk_fw_current_version(void){return (pk_fw_version_t){5,0,0,1};}
void pk_p4_update_status(pk_p4_update_status_t *out){*out=p4;}
void pk_firmware_update_status(pk_firmware_update_status_t *out){*out=sub;}
void pk_usb_service_status(pk_usb_service_status_t *out){*out=usb;}
bool pk_firmware_update_candidate(uint8_t component,pk_fw_manifest_entry_t *out){if(component>2||!have_candidate[component])return false;*out=candidate[component];return true;}
bool pk_p4_update_start(bool confirmed){p4_starts++;last_confirmed=confirmed;return true;}
bool pk_firmware_update_start(uint8_t target,bool confirmed){sub_starts++;last_target=target;last_confirmed=confirmed;return true;}
bool pk_p4_update_start_candidate(const pk_fw_manifest_entry_t *expected,bool confirmed){assert(expected);bound_candidate=*expected;return pk_p4_update_start(confirmed);}
bool pk_firmware_update_start_candidate(uint8_t target,const pk_fw_manifest_entry_t *expected,bool confirmed){assert(expected);bound_candidate=*expected;return pk_firmware_update_start(target,confirmed);}
void pk_p4_update_cancel(void){cancels++;}
void pk_firmware_update_cancel(void){cancels++;}
bool pk_usb_service_enter_rp_bootrom(void){usb_calls++;return true;}
bool pk_usb_service_enter_rp_blank(void){usb_blank_calls++;return true;}
bool pk_usb_service_enter_rp_console(void){usb_console_calls++;return true;}
bool pk_usb_service_reset_rp(void){usb_calls++;return true;}
bool pk_usb_service_return_p4(void){usb_calls++;return true;}
bool pk_sweep_running(void){return sweep;}
void pk_adsb_rf_v5_status_get(pk_rf_v5_status_t *out){memset(out,0,sizeof *out);out->bias_guard_bits=guard_bits;}
void pk_ui_set_mode(pk_ui_mode_t value){mode=value;}
const char *pk_i18n_text(pk_tr_id_t id){return pk_i18n_catalog_text(PK_LANG_ZH,id);}
int pk_aa_cell_h(pk_aa_size_t size){(void)size;return 18;}
int pk_aa_text_width(const char *text,pk_aa_size_t size){(void)size;int n=0;for(;*text;text++)if(((unsigned char)*text&0xc0)!=0x80)n+=9;return n;}
int pk_aa_puts(uint16_t *fb,int w,int h,int x,int y,const char *text,uint16_t color,pk_aa_size_t size){
 (void)fb;(void)w;(void)h;(void)x;(void)y;(void)color;(void)size;
 if(strlen(drawn)+strlen(text)+2<sizeof drawn){strcat(drawn,text);strcat(drawn,"\n");}return pk_aa_text_width(text,size);
}
static void render(void){drawn[0]=0;pk_firmware_maintenance_page_render(framebuffer);}
static void start(void){assert(pk_firmware_maintenance_page_touch(80,390));}
static void select_rp(void){assert(pk_firmware_maintenance_page_touch(300,78));render();}
static void reset(void){
 memset(&bound_candidate,0,sizeof bound_candidate);
 memset(&p4,0,sizeof p4);memset(&sub,0,sizeof sub);memset(&usb,0,sizeof usb);
 sub.capability_valid=true;sub.known_bits=3;sub.rp_version=(pk_fw_version_t){0,1,0,1};sub.cc_version=(pk_fw_version_t){0,2,0,1};
 guard_bits=0;board=PK_BOARD_PROFILE_V5;health=PK_BOOT_HEALTH_VALID;
 usb.bootrom_supported=true;p4_starts=sub_starts=usb_calls=usb_blank_calls=usb_console_calls=cancels=0;sweep=false;
 for(unsigned i=0;i<3;i++){have_candidate[i]=true;candidate[i]=(pk_fw_manifest_entry_t){.component=i,.version=i==0?(pk_fw_version_t){5,0,1,1}:i==1?(pk_fw_version_t){0,1,1,1}:(pk_fw_version_t){0,2,1,1},.min_p4={5,0,0}};candidate[i].sha256[0]=(uint8_t)i;}
 pk_firmware_maintenance_page_open();render();
}
int main(void){
 reset();start();assert(!p4_starts);start();assert(!p4_starts); /* No confirmation before it was rendered. */
 render();assert(strstr(drawn,"5.0.0")&&strstr(drawn,"5.0.1"));start();assert(p4_starts==1&&last_confirmed);assert(bound_candidate.component==0&&bound_candidate.version.patch==1&&bound_candidate.sha256[0]==0);
 reset();select_rp();start();assert(sub_starts==1&&last_target==PK_FW_TARGET_RP&&!last_confirmed);assert(bound_candidate.component==1&&bound_candidate.sha256[0]==1);
 reset();candidate[1].version=(pk_fw_version_t){0,0,9,1};select_rp();start();assert(!sub_starts);render();start();assert(sub_starts==1&&last_confirmed);assert(bound_candidate.version.patch==9&&bound_candidate.component==1);
 reset();start();render();candidate[0].sha256[0]++;start();assert(!p4_starts);
 reset();select_rp();sub.capability_valid=false;render();start();assert(!sub_starts);
 reset();sweep=true;render();start();assert(!p4_starts);assert(pk_firmware_maintenance_page_touch(70,439));assert(!usb_calls);
 reset();sub.state=PK_FIRMWARE_COMMITTING;render();assert(pk_firmware_maintenance_page_touch(70,439));assert(!usb_calls);start();assert(!p4_starts);
 reset();sub.state=PK_FIRMWARE_RECEIVING;sub.target=PK_FW_TARGET_RP;sub.total=1000;sub.received=700;sub.programmed=200;render();assert(strstr(drawn,"700")&&strstr(drawn,"200"));
 assert(pk_firmware_maintenance_page_touch(270,390));assert(cancels==1);
 reset();sub.state=PK_FIRMWARE_CONFIRM_REQUIRED;sub.target=PK_FW_TARGET_RP;strcpy(sub.error,"same failed image");select_rp();start();assert(!sub_starts);render();assert(strstr(drawn,"same failed image"));start();assert(sub_starts==1&&last_confirmed);
 reset();sub.state=PK_FIRMWARE_ERROR;sub.target=PK_FW_TARGET_RP;strcpy(sub.error,"transfer failed after programming");select_rp();start();assert(!sub_starts);render();assert(strstr(drawn,"transfer failed after programming"));start();assert(sub_starts==1&&last_confirmed);
 reset();p4.state=PK_P4_UPDATE_ERROR;strcpy(p4.error,"OTA write failed");render();start();assert(!p4_starts);render();assert(strstr(drawn,"需要明确重试")&&strstr(drawn,"OTA write failed"));start();assert(p4_starts==1&&last_confirmed);
 reset();sub.state=PK_FIRMWARE_COMMITTING;render();assert(pk_firmware_maintenance_page_touch(270,390));assert(!cancels);
 reset();sub.state=PK_FIRMWARE_WAIT_REBOOT;render();assert(pk_firmware_maintenance_page_touch(270,390));assert(!cancels);
 reset();sub.state=PK_FIRMWARE_RECEIVING;sub.target=PK_FW_TARGET_CC13;render();assert(strstr(drawn,"不能假定旧应用可用"));
 reset();p4.state=PK_P4_UPDATE_READY;render();assert(pk_firmware_maintenance_page_touch(270,390));assert(!cancels);
 reset();health=PK_BOOT_HEALTH_WAITING;render();start();assert(!p4_starts);
 reset();usb.state=PK_USB_SERVICE_WAITING;render();start();assert(!p4_starts);assert(pk_firmware_maintenance_page_touch(70,439));assert(!usb_calls);
 reset();usb.state=PK_USB_SERVICE_RP_BOOTROM;render();start();assert(!p4_starts);assert(pk_firmware_maintenance_page_touch(500,439));assert(usb_calls==1);
 reset();usb.state=PK_USB_SERVICE_ERROR;strcpy(usb.error,"RP acknowledgement timeout");render();assert(strstr(drawn,"RP acknowledgement timeout"));start();assert(!p4_starts);
 reset();assert(pk_firmware_maintenance_page_touch(70,439));assert(usb_calls==1);
 /* USB 留 RP 调试口：P4 状态可点；RP_CONSOLE 状态显示标签且手动返回仍可用。 */
 reset();render();assert(pk_firmware_maintenance_page_touch(725,440));assert(usb_console_calls==1);
 reset();usb.state=PK_USB_SERVICE_RP_CONSOLE;render();assert(strstr(drawn,"RP调试口"));
 assert(pk_firmware_maintenance_page_touch(500,439));assert(usb_calls==1);
 /* 忙碌（sweep）时调试口按钮不可点：触摸被消费但不触发。 */
 reset();sweep=true;render();assert(pk_firmware_maintenance_page_touch(725,440));assert(usb_console_calls==0);
 /* Blank rescue: no BOOTROM capability and no RP HELLO -> blind switch entry. */
 reset();usb.bootrom_supported=false;usb.rp_hello_seen=false;render();
 assert(pk_firmware_maintenance_page_touch(70,439));assert(usb_calls==0&&usb_blank_calls==1);
 /* RP HELLO seen but no BOOTROM capability -> button stays disabled. */
 reset();usb.bootrom_supported=false;usb.rp_hello_seen=true;render();
 assert(pk_firmware_maintenance_page_touch(70,439));assert(usb_calls==0&&usb_blank_calls==0);
 reset();board=PK_BOARD_PROFILE_V4;render();assert(!pk_firmware_maintenance_page_touch(80,390));assert(!p4_starts&&!sub_starts&&!usb_calls);
 reset();guard_bits=RF_V5_GNSS_BIT|RF_V5_1090_BIT;render();assert(strstr(drawn,"GNSS + 1090")&&strstr(drawn,"重启后待手动恢复")&&!strstr(drawn,"FAULT"));
 reset();assert(pk_firmware_maintenance_page_touch(740,20));assert(mode==PK_UI_MODE_SETTINGS);
 puts("firmware maintenance page: PASS");return 0;
}
