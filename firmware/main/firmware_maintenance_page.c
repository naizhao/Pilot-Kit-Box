#include "firmware_maintenance_page.h"
#include "adsb_link_task.h"
#include "display.h"
#include "i18n.h"
#include "pk_board.h"
#include "pk_boot_health.h"
#include "pk_firmware_update.h"
#include "pk_fw_identity.h"
#include "pk_p4_update.h"
#include "pk_usb_service.h"
#include "pfd_aa_text.h"
#include "pfd_layout.h"
#include "pk_ui_theme.h"
#include "ui_state.h"
#include <stdio.h>
#include <string.h>

typedef enum { HIT_BACK, HIT_P4, HIT_RP, HIT_CC, HIT_START, HIT_CANCEL,
               HIT_BOOTROM, HIT_RESET_RP, HIT_RETURN_USB, HIT_USB_CONSOLE,
               HIT_COUNT } hit_t;
typedef struct { int x,y,w,h; bool enabled; } hit_rect_t;
typedef struct {
    pk_p4_update_status_t p4;
    pk_firmware_update_status_t sub;
    pk_usb_service_status_t usb;
    pk_fw_version_t current;
    bool current_known, busy, sub_busy, p4_busy, scan;
} snapshot_t;
static hit_rect_t s_hit[HIT_COUNT];
static uint8_t s_component;
static bool s_have_candidate[3];
static pk_fw_manifest_entry_t s_candidate[3];
static bool s_armed, s_confirmation_visible, s_armed_current_known;
static pk_fw_manifest_entry_t s_armed_candidate;
static pk_fw_version_t s_armed_current;
static pk_tr_id_t s_reason, s_message=PK_TR_COUNT;

static void disarm(void) { s_armed=false; s_confirmation_visible=false; }
static bool p4_busy(pk_p4_update_state_t state) {
    return state==PK_P4_UPDATE_CHECKING || state==PK_P4_UPDATE_WRITING || state==PK_P4_UPDATE_READY;
}
static bool sub_busy(pk_firmware_update_state_t state) {
    return state==PK_FIRMWARE_CHECKING || state==PK_FIRMWARE_RECEIVING ||
        state==PK_FIRMWARE_COMMITTING || state==PK_FIRMWARE_WAIT_REBOOT;
}
static bool p4_cancellable(pk_p4_update_state_t state) {
    return state==PK_P4_UPDATE_CHECKING || state==PK_P4_UPDATE_WRITING;
}
static bool sub_cancellable(pk_firmware_update_state_t state) {
    return state==PK_FIRMWARE_CHECKING || state==PK_FIRMWARE_RECEIVING;
}
static snapshot_t snapshot(void) {
    snapshot_t s={0};
    pk_p4_update_status(&s.p4);pk_firmware_update_status(&s.sub);pk_usb_service_status(&s.usb);
    s.p4.error[sizeof s.p4.error-1]=0;s.sub.error[sizeof s.sub.error-1]=0;s.usb.error[sizeof s.usb.error-1]=0;
    s.p4_busy=p4_busy(s.p4.state);s.sub_busy=sub_busy(s.sub.state);
    s.busy=s.p4_busy || s.sub_busy || s.usb.state==PK_USB_SERVICE_WAITING;
    s.scan=pk_sweep_running();
    if(s_component==PK_FW_COMPONENT_P4) {
        s.current=pk_fw_current_version();
        s.current_known=s.current.major || s.current.minor || s.current.patch || s.current.build;
    } else {
        unsigned bit=s_component==PK_FW_COMPONENT_RP?1u:2u;
        s.current=s_component==PK_FW_COMPONENT_RP?s.sub.rp_version:s.sub.cc_version;
        s.current_known=s.sub.capability_valid && (s.sub.known_bits&bit);
    }
    return s;
}
static void refresh(uint8_t component) {
    s_have_candidate[component]=pk_firmware_update_candidate(component,&s_candidate[component]);
}
static bool same_version(const pk_fw_version_t *a,const pk_fw_version_t *b) {
    return pk_fw_version_compare(a,b)==0;
}
static bool same_candidate(const pk_fw_manifest_entry_t *a,const pk_fw_manifest_entry_t *b) {
    return a->component==b->component && same_version(&a->version,&b->version) &&
        pk_fw_semver_compare(&a->min_p4,&b->min_p4)==0 && !memcmp(a->sha256,b->sha256,32);
}
static bool start_allowed(const snapshot_t *s) {
    return !s->busy && !s->scan && s->usb.state==PK_USB_SERVICE_P4 &&
        pk_boot_health_status()==PK_BOOT_HEALTH_VALID && s_have_candidate[s_component] &&
        (s_component==PK_FW_COMPONENT_P4 || s->sub.capability_valid);
}
void pk_firmware_maintenance_page_open(void) {
    if(pk_board_profile()!=PK_BOARD_PROFILE_V5) return;
    s_component=PK_FW_COMPONENT_P4;disarm();s_message=PK_TR_COUNT;
    memset(s_hit,0,sizeof s_hit);
    for(uint8_t i=0;i<3;i++) refresh(i);
    pk_ui_set_mode(PK_UI_MODE_FIRMWARE_MAINTENANCE);
}
static void fill(uint16_t *fb,int x,int y,int w,int h,uint16_t color) {
    for(int row=y;row<y+h && row<PK_DISPLAY_H;row++)
        for(int col=x;col<x+w && col<PK_DISPLAY_W;col++)
            if(row>=0 && col>=0) fb[row*PK_DISPLAY_W+col]=color;
}
static void rect_border(uint16_t *fb,int x,int y,int w,int h,uint16_t color) {
    fill(fb,x,y,w,1,color);
    fill(fb,x,y+h-1,w,1,color);
    fill(fb,x,y,1,h,color);
    fill(fb,x+w-1,y,1,h,color);
}
static void text(uint16_t *fb,int y,const char *value,uint16_t color) {
    pk_aa_puts(fb,PK_DISPLAY_W,PK_DISPLAY_H,20,y,value,color,PK_AA_XS);
}
static void wrapped(uint16_t *fb,int y,const char *value,uint16_t color) {
    char line[192]={0};size_t used=0;unsigned rows=0;
    while(*value && rows<2) {
        size_t width=((unsigned char)*value<0x80)?1:((unsigned char)*value<0xe0)?2:((unsigned char)*value<0xf0)?3:4;
        if(used+width>=sizeof line) break;
        memcpy(line+used,value,width);line[used+width]=0;
        if(used && pk_aa_text_width(line,PK_AA_XS)>740) {
            line[used]=0;text(fb,y+(int)rows*20,line,color);rows++;used=0;line[0]=0;
        } else {used+=width;value+=width;}
    }
    if(used && rows<2) text(fb,y+(int)rows*20,line,color);
}
static void button(uint16_t *fb,const pk_theme_t *th,hit_t id,int x,int y,int w,const char *label,bool enabled,bool selected) {
    s_hit[id]=(hit_rect_t){x,y,w,36,enabled};
    uint16_t bg=selected?th->accent_bg:th->surface;
    uint16_t bd=selected?th->accent:th->border;
    uint16_t fg=enabled?(selected?th->accent:th->text):th->muted;
    fill(fb,x,y,w,36,bg);
    rect_border(fb,x,y,w,36,bd);
    int width=pk_aa_text_width(label,PK_AA_S);
    pk_aa_puts(fb,PK_DISPLAY_W,PK_DISPLAY_H,x+(w-width)/2,y+(36-pk_aa_cell_h(PK_AA_S))/2,
        label,fg,PK_AA_S);
}
static void version_label(char *out,size_t capacity,const pk_fw_version_t *v,bool known) {
    if(!known) snprintf(out,capacity,"%s",pk_i18n_text(PK_TR_FWM_UNKNOWN));
    else snprintf(out,capacity,"v%u.%u.%u #%lu",v->major,v->minor,v->patch,(unsigned long)v->build);
}
static pk_tr_id_t p4_state_text(pk_p4_update_state_t state) {
    switch(state) {
    case PK_P4_UPDATE_CHECKING:return PK_TR_FWM_CHECKING;
    case PK_P4_UPDATE_WRITING:return PK_TR_FWM_WRITING;
    case PK_P4_UPDATE_READY:return PK_TR_FWM_READY;
    case PK_P4_UPDATE_CANCELLED:return PK_TR_FWM_CANCELLED;
    case PK_P4_UPDATE_ERROR:return PK_TR_FWM_ERROR;
    case PK_P4_UPDATE_CONFIRM_REQUIRED:case PK_P4_UPDATE_PREVIOUS_FAILURE:return PK_TR_FWM_CONFIRM_REQUIRED;
    default:return PK_TR_FWM_IDLE;
    }
}
static pk_tr_id_t sub_state_text(pk_firmware_update_state_t state) {
    switch(state) {
    case PK_FIRMWARE_CHECKING:return PK_TR_FWM_CHECKING;
    case PK_FIRMWARE_RECEIVING:return PK_TR_FWM_RECEIVED;
    case PK_FIRMWARE_COMMITTING:return PK_TR_FWM_PROGRAMMED;
    case PK_FIRMWARE_WAIT_REBOOT:return PK_TR_FWM_WAIT_REBOOT;
    case PK_FIRMWARE_COMPLETE:return PK_TR_FWM_COMPLETE;
    case PK_FIRMWARE_CANCELLED:return PK_TR_FWM_CANCELLED;
    case PK_FIRMWARE_ERROR:return PK_TR_FWM_ERROR;
    case PK_FIRMWARE_CONFIRM_REQUIRED:return PK_TR_FWM_CONFIRM_REQUIRED;
    default:return PK_TR_FWM_IDLE;
    }
}
void pk_firmware_maintenance_page_render(uint16_t *fb) {
    if(!fb) return;
    const pk_theme_t th=pk_ui_theme_current();
    memset(s_hit,0,sizeof s_hit);
#ifdef ESP_PLATFORM
    /* Global 48 px Header owns y=0..48 (Home / Back / Title). */
    fill(fb,0,PFD_BAR_BOT,PK_DISPLAY_W,PK_DISPLAY_H-PFD_BAR_BOT,th.bg);
#else
    fill(fb,0,0,PK_DISPLAY_W,PK_DISPLAY_H,th.bg);
    pk_aa_puts(fb,PK_DISPLAY_W,PK_DISPLAY_H,20,PK_UI_TITLE_Y,
        pk_i18n_text(PK_TR_FWM_TITLE),th.text,PK_AA_L);
    button(fb,&th,HIT_BACK,690,7,90,pk_i18n_text(PK_TR_ANT_ADV_BACK),true,false);
#endif
    if(pk_board_profile()!=PK_BOARD_PROFILE_V5) {
        text(fb,90,pk_i18n_text(PK_TR_FWM_NO_CAP),th.amber);return;
    }
    snapshot_t s=snapshot();
    if(s.sub_busy && (s.sub.target==PK_FW_TARGET_RP || s.sub.target==PK_FW_TARGET_CC13)) {
        uint8_t component=s.sub.target==PK_FW_TARGET_RP?PK_FW_COMPONENT_RP:PK_FW_COMPONENT_CC13;
        if(component!=s_component) {s_component=component;disarm();s=snapshot();}
    }
    const char *names[]={"P4","RP2040","CC1312R"};
    for(unsigned i=0;i<3;i++) button(fb,&th,(hit_t)(HIT_P4+i),20+(int)i*220,60,200,names[i],!s.busy,s_component==i);
    /* Status info surface card */
    fill(fb,12,102,776,264,th.surface);
    rect_border(fb,12,102,776,264,th.border);
    char value[192],version[64];
    version_label(version,sizeof version,&s.current,s.current_known);
    snprintf(value,sizeof value,"%s: %s",pk_i18n_text(PK_TR_FWM_CURRENT),version);text(fb,108,value,th.text);
    const pk_fw_manifest_entry_t *candidate=&s_candidate[s_component];
    version_label(version,sizeof version,&candidate->version,s_have_candidate[s_component]);
    snprintf(value,sizeof value,"%s: %s",pk_i18n_text(PK_TR_FWM_CANDIDATE),version);text(fb,134,value,th.text);
    if(s_have_candidate[s_component]) {
        snprintf(value,sizeof value,"%s: v%u.%u.%u",pk_i18n_text(PK_TR_FWM_MINIMUM),
            candidate->min_p4.major,candidate->min_p4.minor,candidate->min_p4.patch);
        text(fb,160,value,th.muted);
    }
    pk_tr_id_t state=s_component==PK_FW_COMPONENT_P4?p4_state_text(s.p4.state):sub_state_text(s.sub.state);
    if(s.scan) state=PK_TR_FWM_SWEEP;
    else if(pk_boot_health_status()!=PK_BOOT_HEALTH_VALID) state=PK_TR_FWM_HEALTH_WAIT;
    else if(s_component!=PK_FW_COMPONENT_P4 && !s.sub.capability_valid) state=PK_TR_FWM_NO_CAP;
    else if(!s_have_candidate[s_component] && !s.busy) state=PK_TR_FWM_NO_CANDIDATE;
    text(fb,190,pk_i18n_text(state),th.amber);
    if(s_component==PK_FW_COMPONENT_P4) {
        snprintf(value,sizeof value,"%s: %lu / %lu B",pk_i18n_text(PK_TR_FWM_PROGRAMMED),
            (unsigned long)s.p4.written,(unsigned long)s.p4.total);text(fb,218,value,th.text);
    } else {
        snprintf(value,sizeof value,"%s: %lu / %lu B",pk_i18n_text(PK_TR_FWM_RECEIVED),
            (unsigned long)s.sub.received,(unsigned long)s.sub.total);text(fb,218,value,th.text);
        snprintf(value,sizeof value,"%s: %lu / %lu B",pk_i18n_text(PK_TR_FWM_PROGRAMMED),
            (unsigned long)s.sub.programmed,(unsigned long)s.sub.total);text(fb,240,value,th.text);
    }
    pk_rf_v5_status_t rf={0};
    pk_adsb_rf_v5_status_get(&rf);
    if(rf.bias_guard_bits & (RF_V5_GNSS_BIT | RF_V5_1090_BIT)) {
        const char *ports=(rf.bias_guard_bits & RF_V5_GNSS_BIT)?
            ((rf.bias_guard_bits & RF_V5_1090_BIT)?"GNSS + 1090":"GNSS"):"1090";
        snprintf(value,sizeof value,"%s: %s",ports,pk_i18n_text(PK_TR_RF_SESSION_GUARD));
        text(fb,262,value,th.amber);
    }
    wrapped(fb,284,pk_i18n_text(s.sub_busy && s.sub.target==PK_FW_TARGET_CC13?
        PK_TR_FWM_CC_CANCEL_RECOVERY:PK_TR_FWM_WARNING),th.muted);
    if(s_armed) {
        wrapped(fb,314,pk_i18n_text(s_reason),th.amber);
        s_confirmation_visible=true;
    } else if(s_message!=PK_TR_COUNT) text(fb,314,pk_i18n_text(s_message),th.amber);
    const char *error=s_component==PK_FW_COMPONENT_P4?s.p4.error:s.sub.error;
    if(*error) {snprintf(value,sizeof value,"%s: %s",pk_i18n_text(PK_TR_FWM_DIAGNOSTIC),error);text(fb,346,value,th.amber);}
    button(fb,&th,HIT_START,20,374,180,pk_i18n_text(s_armed?PK_TR_FWM_CONFIRM:PK_TR_FWM_START),start_allowed(&s),s_armed);
    button(fb,&th,HIT_CANCEL,220,374,140,pk_i18n_text(PK_TR_FWM_CANCEL),p4_cancellable(s.p4.state) || sub_cancellable(s.sub.state),false);
    const pk_tr_id_t usb_labels[]={PK_TR_FWM_USB_P4,PK_TR_FWM_USB_WAIT,PK_TR_FWM_USB_RP,
        PK_TR_FWM_USB_RP_CONSOLE,PK_TR_FWM_USB_ERROR};
    pk_tr_id_t usb_text=s.usb.state<=PK_USB_SERVICE_ERROR?usb_labels[s.usb.state]:PK_TR_FWM_USB_ERROR;
    text(fb,462,pk_i18n_text(usb_text),th.muted);
    bool service=!s.busy && !s.scan;
    button(fb,&th,HIT_BOOTROM,20,422,200,pk_i18n_text(PK_TR_FWM_BOOTROM),service && (s.usb.bootrom_supported || !s.usb.rp_hello_seen),false);
    button(fb,&th,HIT_RESET_RP,240,422,180,pk_i18n_text(PK_TR_FWM_RESET_RP),service,false);
    button(fb,&th,HIT_RETURN_USB,440,422,220,pk_i18n_text(PK_TR_FWM_RETURN_USB),service,false);
    button(fb,&th,HIT_USB_CONSOLE,668,422,126,pk_i18n_text(PK_TR_FWM_CONSOLE_BTN),service,false);
    if(s.usb.state==PK_USB_SERVICE_ERROR && *s.usb.error) {
        snprintf(value,sizeof value,"%s: %s",pk_i18n_text(PK_TR_FWM_DIAGNOSTIC),s.usb.error);
        text(fb,346,value,th.amber);
    }
}
static void start_action(snapshot_t *s) {
    if(!start_allowed(s)) return;
    refresh(s_component);
    if(!s_have_candidate[s_component]) {disarm();s_message=PK_TR_FWM_NO_CANDIDATE;return;}
    if(s_armed) {
        if(!s_confirmation_visible) return;
        if(!same_candidate(&s_armed_candidate,&s_candidate[s_component]) ||
            s_armed_current_known!=s->current_known ||
            (s->current_known && !same_version(&s_armed_current,&s->current))) {
            disarm();s_message=PK_TR_FWM_CHANGED;return;
        }
        bool ok=s_component==PK_FW_COMPONENT_P4?pk_p4_update_start_candidate(&s_armed_candidate,true):
            pk_firmware_update_start_candidate(s_component==PK_FW_COMPONENT_RP?PK_FW_TARGET_RP:PK_FW_TARGET_CC13,&s_armed_candidate,true);
        disarm();s_message=ok?PK_TR_COUNT:PK_TR_FWM_REFUSED;return;
    }
    bool downgrade=s->current_known && pk_fw_version_compare(&s_candidate[s_component].version,&s->current)<0;
    bool retry=s_component==PK_FW_COMPONENT_P4?
        (s->p4.state==PK_P4_UPDATE_PREVIOUS_FAILURE || s->p4.state==PK_P4_UPDATE_ERROR):
        ((s->sub.state==PK_FIRMWARE_CONFIRM_REQUIRED || s->sub.state==PK_FIRMWARE_ERROR) &&
         s->sub.target==(s_component==PK_FW_COMPONENT_RP?PK_FW_TARGET_RP:PK_FW_TARGET_CC13));
    if(s_component==PK_FW_COMPONENT_P4 || downgrade || retry) {
        s_armed=true;s_confirmation_visible=false;s_armed_candidate=s_candidate[s_component];
        s_armed_current=s->current;s_armed_current_known=s->current_known;
        s_reason=retry?PK_TR_FWM_RETRY:downgrade?PK_TR_FWM_DOWNGRADE:PK_TR_FWM_REPLACE;
        s_message=PK_TR_COUNT;return;
    }
    bool ok=pk_firmware_update_start_candidate(s_component==PK_FW_COMPONENT_RP?PK_FW_TARGET_RP:PK_FW_TARGET_CC13,&s_candidate[s_component],false);
    s_message=ok?PK_TR_COUNT:PK_TR_FWM_REFUSED;
}
bool pk_firmware_maintenance_page_touch(int x,int y) {
    for(unsigned i=0;i<HIT_COUNT;i++) {
        hit_rect_t *hit=&s_hit[i];
        if(x<hit->x || x>=hit->x+hit->w || y<hit->y || y>=hit->y+hit->h) continue;
        if(i==HIT_BACK) {disarm();pk_ui_set_mode(PK_UI_MODE_SETTINGS);return true;}
        if(!hit->enabled || pk_board_profile()!=PK_BOARD_PROFILE_V5) return true;
        snapshot_t s=snapshot();
        if(i>=HIT_P4 && i<=HIT_CC) {
            if(!s.busy) {s_component=(uint8_t)(i-HIT_P4);disarm();refresh(s_component);s_message=PK_TR_COUNT;}return true;
        }
        if(i==HIT_START) {start_action(&s);return true;}
        disarm();s_message=PK_TR_COUNT;
        if(i==HIT_CANCEL) {
            if(p4_cancellable(s.p4.state)) {
                pk_p4_update_cancel();
            } else if(sub_cancellable(s.sub.state)) {
                pk_firmware_update_cancel();
            }
            return true;
        }
        if(s.busy || s.scan) return true;
        bool ok=false;
        printf("[fwm] hit=%d supported=%d hello_seen=%d usb_state=%d\n",
               (int)i,(int)s.usb.bootrom_supported,(int)s.usb.rp_hello_seen,
               (int)s.usb.state);
        if(i==HIT_BOOTROM && (s.usb.bootrom_supported || !s.usb.rp_hello_seen))
            ok=s.usb.bootrom_supported?pk_usb_service_enter_rp_bootrom():pk_usb_service_enter_rp_blank();
        else if(i==HIT_RESET_RP) ok=pk_usb_service_reset_rp();
        else if(i==HIT_RETURN_USB) ok=pk_usb_service_return_p4();
        else if(i==HIT_USB_CONSOLE) ok=pk_usb_service_enter_rp_console();
        if(!ok && i==HIT_BOOTROM) printf("[fwm] enter_rp rejected\n");
        s_message=ok?PK_TR_COUNT:PK_TR_FWM_REFUSED;return true;
    }
    return false;
}
