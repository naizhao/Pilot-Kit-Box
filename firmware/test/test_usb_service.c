/* Real service handshake and recovery state machine; no fabricated USB enumeration.
 * cc -std=c11 -Wall -Wextra -Werror -I firmware/main -I firmware/components/adsb_link_codec -o /tmp/test_usb_service firmware/test/test_usb_service.c
 */
#define PK_USB_SERVICE_HOST_TEST 1
#include <assert.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include "pk_firmware_update_internal.h"
#include "pk_boot_health.h"
static uint32_t ms;
static bool supported=true,scan,owner,hold,hold_ok=true,safe=true,have_cap=true,send_ok=true,reply=true,gpio_ok=true;
static int mux_rp,mux_p4,resets,pullup_off,pullup_on;
static char seq[32];static int seq_len;
/* Call-order recorder: d=pull-up drop, s=settle, R/P=mux to RP/P4, r=reset,
 * c=pull-up attach. Lets asserts pin the edge sequence the host depends on. */
static void seq_mark(char c){if(seq_len<(int)sizeof(seq)-1){seq[seq_len++]=c;seq[seq_len]='\0';}}
static pk_fw_cap_t cap={.boot=42,.caps=PK_FW_CAP_BOOTROM};
static bool usb_platform_supported(void){return supported;}
static bool usb_platform_scan(void){return scan;}
static uint32_t usb_platform_ms(void){return ms;}
static void usb_platform_wait(void){ms+=10;}
static bool usb_platform_spawn(void){return true;}
static bool usb_platform_hold(bool enabled){hold=enabled;return hold_ok;}
static bool usb_platform_safe(void){return safe;}
static bool usb_platform_mux(bool rp){if(rp){mux_rp++;seq_mark('R');}else{mux_p4++;seq_mark('P');}return gpio_ok;}
static bool usb_platform_reset(void){resets++;seq_mark('r');return gpio_ok;}
static bool usb_platform_pullup(bool attach){if(attach){pullup_on++;seq_mark('c');}else{pullup_off++;seq_mark('d');}return gpio_ok;}
static void usb_platform_settle(void){ms+=300;seq_mark('s');}
bool pk_firmware_update_claim(uint8_t who){(void)who;if(owner)return false;owner=true;return true;}
void pk_firmware_update_release(uint8_t who){(void)who;owner=false;}
bool pk_firmware_update_capability(pk_fw_cap_t *out){if(have_cap&&out)*out=cap;return have_cap;}
bool pk_firmware_update_service_send(uint8_t action,uint32_t request){(void)action;(void)request;return send_ok;}
bool pk_firmware_update_service_result(uint32_t request,pk_fw_service_state_t *out){
    if(!reply)return false;*out=(pk_fw_service_state_t){cap.boot,request,PK_FW_SERVICE_ENTER_BOOTROM,PK_FW_OK,PK_FW_SERVICE_ACCEPTED};return true;
}
pk_boot_health_state_t pk_boot_health_status(void){return PK_BOOT_HEALTH_VALID;}
#include "../main/pk_usb_service.c"
static void reset(void){
    ms=0;supported=true;scan=owner=hold=false;hold_ok=safe=have_cap=send_ok=reply=gpio_ok=true;
    mux_rp=mux_p4=resets=pullup_off=pullup_on=0;seq_len=0;seq[0]='\0';cap.boot=42;cap.caps=PK_FW_CAP_BOOTROM;
    s_usb_status=(pk_usb_service_status_t){0};s_usb_owned=false;s_usb_queued=false;
}
int main(void){
    reset();assert(pk_usb_service_enter_rp_bootrom());usb_tick();assert(mux_rp==1&&owner&&hold&&s_usb_status.state==PK_USB_SERVICE_RP_BOOTROM);
    assert(pullup_off==1&&pullup_on==0&&strstr(seq,"dsR")); /* P4 pull-up drop + settle precede the mux edge */
    cap.boot=43;usb_tick();assert(mux_p4==1&&!owner&&!hold&&s_usb_status.state==PK_USB_SERVICE_P4);
    assert(resets==1&&pullup_on==1&&strstr(seq,"dPsrc")); /* Keep P4 detached for the full settle interval after the mux switches. */
    reset();safe=false;assert(pk_usb_service_enter_rp_bootrom());usb_tick();assert(!mux_rp&&s_usb_status.state==PK_USB_SERVICE_ERROR);
    assert(pk_usb_service_return_p4());usb_tick();assert(resets==1&&!owner&&!hold);
    assert(pullup_on==1&&strstr(seq,"dPsrc"));
    reset();reply=false;assert(pk_usb_service_enter_rp_bootrom());usb_tick();assert(!mux_rp&&ms>=5000);
    reset();have_cap=false;assert(!pk_usb_service_enter_rp_bootrom());assert(pk_usb_service_reset_rp());usb_tick();assert(resets==1);
    reset();scan=true;assert(!pk_usb_service_reset_rp()&&!pk_usb_service_enter_rp_bootrom());
    reset();supported=false;assert(!pk_usb_service_reset_rp());
    /* Blank-flash rescue: no HELLO, blind switch without handshake. */
    reset();have_cap=false;assert(pk_usb_service_enter_rp_blank());usb_tick();
    assert(mux_rp==1&&owner&&hold&&s_usb_status.state==PK_USB_SERVICE_RP_BOOTROM&&s_usb_blank);
    assert(pullup_off==1&&strstr(seq,"dsR"));
    /* RP comes alive after UF2 flash: first fresh HELLO auto-returns, even if
     * the random boot cookie collides with any sentinel value. */
    have_cap=true;cap.boot=UINT32_MAX;usb_tick();assert(mux_p4==1&&!owner&&!hold&&!s_usb_blank&&s_usb_status.state==PK_USB_SERVICE_P4);
    assert(resets==1&&pullup_on==1&&strstr(seq,"dPsrc"));
    /* Blind switch still requires RF silence before switching. */
    reset();have_cap=false;safe=false;assert(pk_usb_service_enter_rp_blank());usb_tick();
    assert(!mux_rp&&s_usb_status.state==PK_USB_SERVICE_ERROR);
    /* RF hold request failing refuses the blind switch outright. */
    reset();have_cap=false;hold_ok=false;assert(pk_usb_service_enter_rp_blank());usb_tick();
    assert(!mux_rp&&s_usb_status.state==PK_USB_SERVICE_ERROR);
    /* Sweep running refuses the blind switch. */
    reset();have_cap=false;scan=true;assert(!pk_usb_service_enter_rp_blank());
    /* Manual return works from the blind state and clears the flag. */
    reset();have_cap=false;assert(pk_usb_service_enter_rp_blank());usb_tick();
    assert(pk_usb_service_return_p4());usb_tick();assert(mux_p4==1&&!owner&&!hold&&!s_usb_blank&&s_usb_status.state==PK_USB_SERVICE_P4);
    assert(resets==1&&pullup_on==1&&strstr(seq,"dPsrc"));
    /* USB 留在 RP 侧（RP CDC 调试口）：RF 静默后盲切 mux，不发 BOOTROM
     * 命令，也不需要 bootrom capability；RP 发新 HELLO 不得自动归还。 */
    reset();have_cap=false;assert(pk_usb_service_enter_rp_console());usb_tick();
    assert(mux_rp==1&&owner&&hold&&s_usb_status.state==PK_USB_SERVICE_RP_CONSOLE&&!s_usb_blank);
    assert(pullup_off==1&&pullup_on==0&&strstr(seq,"dsR"));
    cap.boot=43;usb_tick();assert(mux_p4==0&&owner&&s_usb_status.state==PK_USB_SERVICE_RP_CONSOLE);
    /* RF silence still gates the console switch. */
    reset();have_cap=false;safe=false;assert(pk_usb_service_enter_rp_console());usb_tick();
    assert(!mux_rp&&s_usb_status.state==PK_USB_SERVICE_ERROR);
    /* RF hold request failing refuses the console switch outright. */
    reset();have_cap=false;hold_ok=false;assert(pk_usb_service_enter_rp_console());usb_tick();
    assert(!mux_rp&&s_usb_status.state==PK_USB_SERVICE_ERROR);
    /* Manual return hands the port back to P4 exactly like the other paths. */
    reset();have_cap=false;assert(pk_usb_service_enter_rp_console());usb_tick();
    assert(pk_usb_service_return_p4());usb_tick();
    assert(mux_p4==1&&!owner&&!hold&&s_usb_status.state==PK_USB_SERVICE_P4);
    assert(resets==1&&pullup_on==1&&strstr(seq,"dPsrc"));
    return 0;
}
