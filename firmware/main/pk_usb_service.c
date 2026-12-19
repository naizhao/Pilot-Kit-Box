#include "pk_usb_service.h"
#include "pk_boot_health.h"
#include "pk_firmware_update_internal.h"
#include <stdio.h>
#include <string.h>
/* Both DP pull-ups (P4 USJ, RP Pico CDC) sit behind the mux permanently, so a
 * plain SGM7222 switch keeps D+ at 3.3 V (its break-before-make gap is ns-scale,
 * far below the >2.5 us the host hub needs) and the port never re-enumerates.
 * Each direction must therefore create its own disconnect edge and give the
 * host time to retire the old device before the port changes hands; 300 ms is
 * conservative against macOS/Windows device retirement. */
enum { USB_SWITCH_SETTLE_MS = 300 };
#ifndef PK_USB_SERVICE_HOST_TEST
#include "adsb_link_task.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "pk_board.h"
static portMUX_TYPE s_usb_lock = portMUX_INITIALIZER_UNLOCKED;
#define USB_LOCK() portENTER_CRITICAL(&s_usb_lock)
#define USB_UNLOCK() portEXIT_CRITICAL(&s_usb_lock)
static bool usb_platform_supported(void) {
    return pk_board_profile() == PK_BOARD_PROFILE_V5;
}
static bool usb_platform_scan(void) {
    return pk_sweep_running();
}
static uint32_t usb_platform_ms(void) {
    return (uint32_t)(esp_timer_get_time() / 1000);
}
static void usb_platform_wait(void) {
    vTaskDelay(pdMS_TO_TICKS(10));
}
static bool usb_platform_hold(bool enabled) {
    return pk_adsb_rf_v5_maintenance_hold(enabled);
}
static bool usb_platform_safe(void) {
    return pk_adsb_rf_v5_maintenance_safe();
}
static void usb_platform_reset_delay(void) {
    esp_rom_delay_us(10000);
}
static void usb_task(void *arg);
static bool usb_platform_spawn(void) {
    return xTaskCreate(usb_task, "usb_service", 4096, NULL, 3, NULL) == pdPASS;
}
#else
#define USB_LOCK() ((void)0)
#define USB_UNLOCK() ((void)0)
#endif

#if !defined(PK_USB_SERVICE_HOST_TEST) || defined(PK_USB_SERVICE_GPIO_HOST_TEST)
#include "driver/gpio.h"
static bool usb_gpio_config(unsigned pin, int mode) {
    const gpio_config_t config = {.pin_bit_mask = 1ULL << pin,
                                  .mode = mode,
                                  .pull_up_en = GPIO_PULLUP_DISABLE,
                                  .pull_down_en = GPIO_PULLDOWN_DISABLE,
                                  .intr_type = GPIO_INTR_DISABLE};
    return gpio_config(&config) == ESP_OK;
}
static bool usb_gpio_mux(bool rp) {
    if (rp && gpio_set_level(47, 1) != ESP_OK)
        return false;
    return usb_gpio_config(47, rp ? GPIO_MODE_OUTPUT : GPIO_MODE_INPUT);
}
static bool usb_gpio_reset(void) {
    bool ok = gpio_set_level(48, 0) == ESP_OK &&
              usb_gpio_config(48, GPIO_MODE_OUTPUT_OD);
    /* User-approved engineering 10 ms low pulse, not an RP2040 minimum spec. */
    if (ok)
        usb_platform_reset_delay();
    bool released = usb_gpio_config(48, GPIO_MODE_INPUT);
    return ok && released;
}
#endif
#ifndef PK_USB_SERVICE_HOST_TEST
#include "hal/usb_serial_jtag_ll.h"
#include "hal/usb_serial_jtag_types.h"
static bool usb_platform_mux(bool rp) {
    return usb_gpio_mux(rp);
}
static bool usb_platform_reset(void) {
    return usb_gpio_reset();
}
static bool usb_platform_pullup(bool attach) {
    const usb_serial_jtag_pull_override_vals_t pulls = {.dp_pu = attach};
    usb_serial_jtag_ll_phy_enable_pull_override(&pulls);
    if (attach) {
        usb_serial_jtag_ll_phy_enable_pad(true);
        usb_serial_jtag_ll_phy_disable_pull_override();
    }
    return USB_SERIAL_JTAG.conf0.dp_pullup == attach &&
        USB_SERIAL_JTAG.conf0.pad_pull_override == !attach;
}
static void usb_platform_settle(void) {
    vTaskDelay(pdMS_TO_TICKS(USB_SWITCH_SETTLE_MS));
}
#endif

enum { USB_ACTION_BOOTROM = 1, USB_ACTION_RESET, USB_ACTION_RETURN, USB_ACTION_BLANK,
       USB_ACTION_CONSOLE };
static pk_usb_service_status_t s_usb_status;
static bool s_usb_owned, s_usb_queued, s_usb_task_started;
static uint8_t s_usb_action;
static uint32_t s_usb_boot, s_usb_request;
static bool s_usb_blank;

static void usb_state(pk_usb_service_state_t state, const char *error) {
    USB_LOCK();
    s_usb_status.state = state;
    snprintf(s_usb_status.error, sizeof s_usb_status.error, "%s",
             error ? error : "");
    USB_UNLOCK();
}
void pk_usb_service_status(pk_usb_service_status_t *out) {
    if (!out)
        return;
    USB_LOCK();
    *out = s_usb_status;
    USB_UNLOCK();
    pk_fw_cap_t cap;
    out->bootrom_supported = usb_platform_supported() &&
                             pk_firmware_update_capability(&cap) &&
                             (cap.caps & PK_FW_CAP_BOOTROM);
    out->rp_hello_seen = pk_firmware_update_capability(&cap) &&
                         (cap.known_bits & 1u);
    if (!usb_platform_supported()) {
        out->state = PK_USB_SERVICE_ERROR;
        snprintf(out->error, sizeof out->error, "unsupported board");
    }
}
static bool usb_start(uint8_t action) {
    if (!usb_platform_supported() || usb_platform_scan()) {
        printf("[usbsvc] start %u rejected: supported/scan gate\n",
               (unsigned)action);
        return false;
    }
    if (action == USB_ACTION_BOOTROM) {
        pk_fw_cap_t cap;
        if (pk_boot_health_status() != PK_BOOT_HEALTH_VALID ||
            !pk_firmware_update_capability(&cap) ||
            !(cap.caps & PK_FW_CAP_BOOTROM))
            return false;
    }
    USB_LOCK();
    bool busy = s_usb_queued || s_usb_status.state == PK_USB_SERVICE_WAITING;
    bool owned = s_usb_owned;
    USB_UNLOCK();
    if (busy || (!owned && !pk_firmware_update_claim(PK_UPDATE_OWNER_USB))) {
        printf("[usbsvc] start %u rejected: busy=%d owned=%d\n",
               (unsigned)action, (int)busy, (int)owned);
        return false;
    }
    USB_LOCK();
    s_usb_owned = true;
    s_usb_queued = true;
    s_usb_action = action;
    s_usb_status.state = PK_USB_SERVICE_WAITING;
    bool spawn = !s_usb_task_started;
    if (spawn)
        s_usb_task_started = true;
    USB_UNLOCK();
    if (spawn && !usb_platform_spawn()) {
        USB_LOCK();
        s_usb_task_started = false;
        s_usb_queued = false;
        s_usb_owned = false;
        USB_UNLOCK();
        pk_firmware_update_release(PK_UPDATE_OWNER_USB);
        usb_state(PK_USB_SERVICE_ERROR, "service task creation failed");
        return false;
    }
    return true;
}
bool pk_usb_service_enter_rp_bootrom(void) {
    return usb_start(USB_ACTION_BOOTROM);
}
bool pk_usb_service_enter_rp_blank(void) {
    return usb_start(USB_ACTION_BLANK);
}
bool pk_usb_service_enter_rp_console(void) {
    return usb_start(USB_ACTION_CONSOLE);
}
bool pk_usb_service_reset_rp(void) {
    return usb_start(USB_ACTION_RESET);
}
bool pk_usb_service_return_p4(void) {
    return usb_start(USB_ACTION_RETURN);
}
static void usb_release(void) {
    (void)usb_platform_hold(false);
    s_usb_blank = false;
    USB_LOCK();
    s_usb_owned = false;
    USB_UNLOCK();
    pk_firmware_update_release(PK_UPDATE_OWNER_USB);
    usb_state(PK_USB_SERVICE_P4, NULL);
}
static bool usb_return_to_p4(void) {
    /* Switch to P4 while its USB pull-up is off, then keep the host port
     * disconnected during the settle window. Resetting RP before the switch
     * would let its app re-attach to the host during that window. */
    if (!usb_platform_pullup(false) || !usb_platform_mux(false))
        return false;
    usb_platform_settle();
    const bool reset = usb_platform_reset();
    const bool attached = usb_platform_pullup(true);
    return reset && attached;
}

static void usb_run(uint8_t action) {
    if (action == USB_ACTION_BLANK) {
        /* Blank-flash rescue: no RP app to acknowledge, mute RF then switch
         * blind. A blank RP2040 boots straight into ROM MSC, so the host
         * should now see RPI-RP2. Manual return via pk_usb_service_return_p4,
         * or automatic return once the flashed RP sends HELLO (any boot count
         * differs from the sentinel). */
        printf("[usbsvc] BLANK: requesting RF hold\n");
        if (!usb_platform_hold(true)) {
            usb_state(PK_USB_SERVICE_ERROR, "RF hold failed");
            return;
        }
        printf("[usbsvc] BLANK: RF hold ok, waiting silence confirm\n");
        uint32_t started = usb_platform_ms();
        while (!usb_platform_safe()) {
            if ((uint32_t)(usb_platform_ms() - started) >= 3000) {
                usb_state(PK_USB_SERVICE_ERROR, "RF hold not confirmed");
                return;
            }
            usb_platform_wait();
        }
        printf("[usbsvc] BLANK: RF silence confirmed, dropping P4 pull-up\n");
        if (!usb_platform_pullup(false)) {
            usb_state(PK_USB_SERVICE_ERROR, "USB disconnect failed");
            return;
        }
        usb_platform_settle();
        printf("[usbsvc] BLANK: switching mux\n");
        if (!usb_platform_mux(true)) {
            usb_state(PK_USB_SERVICE_ERROR, "USB mux selection failed");
            return;
        }
        printf("[usbsvc] BLANK: mux to RP done, state RP_BOOTROM\n");
        s_usb_boot = 0;
        s_usb_blank = true;
        usb_state(PK_USB_SERVICE_RP_BOOTROM, NULL);
        return;
    }
    if (action == USB_ACTION_CONSOLE) {
        /* Hand the port to the RP running its normal app (CDC console; the
         * unlocked 'U' entry drives the CC1312R ROM-BSL from there). No
         * BOOTROM handshake and no bootrom capability gate — only RF silence,
         * then a blind switch. usb_tick deliberately does not auto-return in
         * the RP_CONSOLE state; the user hands the port back via
         * pk_usb_service_return_p4 (reset + mux to P4 + pull-up re-attach).
         * 2026-11-28 user approved (SD 分发链与 P4 功能两条路都做). */
        printf("[usbsvc] CONSOLE: requesting RF hold\n");
        if (!usb_platform_hold(true)) {
            usb_state(PK_USB_SERVICE_ERROR, "RF hold failed");
            return;
        }
        printf("[usbsvc] CONSOLE: waiting silence confirm\n");
        uint32_t started = usb_platform_ms();
        while (!usb_platform_safe()) {
            if ((uint32_t)(usb_platform_ms() - started) >= 3000) {
                usb_state(PK_USB_SERVICE_ERROR, "RF hold not confirmed");
                return;
            }
            usb_platform_wait();
        }
        printf("[usbsvc] CONSOLE: dropping P4 pull-up\n");
        if (!usb_platform_pullup(false)) {
            usb_state(PK_USB_SERVICE_ERROR, "USB disconnect failed");
            return;
        }
        usb_platform_settle();
        printf("[usbsvc] CONSOLE: switching mux\n");
        if (!usb_platform_mux(true)) {
            usb_state(PK_USB_SERVICE_ERROR, "USB mux selection failed");
            return;
        }
        s_usb_blank = false;
        usb_state(PK_USB_SERVICE_RP_CONSOLE, NULL);
        return;
    }
    if (action != USB_ACTION_BOOTROM) {
        if (!usb_return_to_p4()) {
            usb_state(PK_USB_SERVICE_ERROR, "USB return or RP reset failed");
            return;
        }
        usb_release();
        return;
    }
    pk_fw_cap_t cap;
    if (!pk_firmware_update_capability(&cap) ||
        !(cap.caps & PK_FW_CAP_BOOTROM) || !usb_platform_hold(true)) {
        usb_state(PK_USB_SERVICE_ERROR, "recovery capability unavailable");
        return;
    }
    uint32_t started = usb_platform_ms();
    while (!usb_platform_safe()) {
        if ((uint32_t)(usb_platform_ms() - started) >= 3000) {
            usb_state(PK_USB_SERVICE_ERROR, "bias OFF not confirmed");
            return;
        }
        usb_platform_wait();
    }
    uint32_t request = ++s_usb_request;
    if (!request)
        request = ++s_usb_request;
    if (!pk_firmware_update_service_send(PK_FW_SERVICE_ENTER_BOOTROM,
                                         request)) {
        usb_state(PK_USB_SERVICE_ERROR, "recovery request failed");
        return;
    }
    started = usb_platform_ms();
    while ((uint32_t)(usb_platform_ms() - started) <
           PK_FW_OPERATION_TIMEOUT_MS) {
        pk_fw_service_state_t reply;
        if (pk_firmware_update_service_result(request, &reply)) {
            if (reply.result != PK_FW_OK ||
                reply.state == PK_FW_SERVICE_ERROR) {
                usb_state(PK_USB_SERVICE_ERROR, "RP rejected recovery");
                return;
            }
            if (reply.state == PK_FW_SERVICE_ACCEPTED ||
                reply.state == PK_FW_SERVICE_COMPLETE) {
                if (!usb_platform_pullup(false)) {
                    usb_state(PK_USB_SERVICE_ERROR, "USB disconnect failed");
                    return;
                }
                usb_platform_settle();
                if (!usb_platform_mux(true)) {
                    usb_state(PK_USB_SERVICE_ERROR, "USB mux selection failed");
                    return;
                }
                s_usb_boot = cap.boot;
                /* Acknowledged handoff, not a claim of PC USB enumeration. */
                usb_state(PK_USB_SERVICE_RP_BOOTROM, NULL);
                return;
            }
        }
        usb_platform_wait();
    }
    usb_state(PK_USB_SERVICE_ERROR, "RP recovery handshake timed out");
}
static void usb_tick(void) {
    USB_LOCK();
    bool queued = s_usb_queued;
    uint8_t action = s_usb_action;
    s_usb_queued = false;
    pk_usb_service_state_t state = s_usb_status.state;
    USB_UNLOCK();
    if (queued) {
        usb_run(action);
        return;
    }
    if (state == PK_USB_SERVICE_RP_BOOTROM) {
        pk_fw_cap_t cap;
        if (pk_firmware_update_capability(&cap) &&
            (s_usb_blank || cap.boot != s_usb_boot)) {
            if (usb_return_to_p4())
                usb_release();
            else
                usb_state(PK_USB_SERVICE_ERROR, "USB automatic return failed");
        }
    }
}
#ifndef PK_USB_SERVICE_HOST_TEST
/* The secondary USB console is dedicated to this physical maintenance port.
 * Discard an entire malformed line, including any valid-looking suffix. */
static uint32_t remote_console_start;
static bool remote_console;
static void usb_read_command(void) {
    static char line[32];
    static size_t used;
    static bool invalid;
    uint8_t packet[64];
    int count=usb_serial_jtag_ll_read_rxfifo(packet,sizeof packet);
    for(int i=0;i<count;i++) {
        unsigned ch=packet[i];
        if(ch=='\r' || ch=='\n') {
            line[used]=0;
            if(used && !invalid) {
                if(strcmp(line,"PK USB STATUS")==0) {
                    pk_usb_service_status_t status;
                    pk_usb_service_status(&status);
                    printf("[usbsvc] state=%u ready=%u\n",(unsigned)status.state,(unsigned)status.bootrom_supported);
                } else if(strcmp(line,"PK USB RP BOOTROM")==0) {
                    printf("[usbsvc] bootrom queued=%u\n",(unsigned)pk_usb_service_enter_rp_bootrom());
                } else if(strcmp(line,"PK USB RP CONSOLE")==0) {
                    remote_console=pk_usb_service_enter_rp_console();
                    printf("[usbsvc] console queued=%u\n",(unsigned)remote_console);
                }
            }
            used=0;invalid=false;
        } else if(ch<32 || ch>126 || used+1>=sizeof line) invalid=true;
        else line[used++]=(char)ch;
    }
}
void pk_usb_service_start_commands(void) {
    if(!usb_platform_supported()) return;
    USB_LOCK();
    bool spawn=!s_usb_task_started;
    if(spawn) s_usb_task_started=true;
    USB_UNLOCK();
    if(spawn && !usb_platform_spawn()) {
        USB_LOCK();s_usb_task_started=false;USB_UNLOCK();
        printf("[usbsvc] command reader unavailable\n");
    }
}
static void usb_task(void *arg) {
    (void)arg;
    for (;;) {
        usb_tick();
        USB_LOCK();
        pk_usb_service_state_t state=s_usb_status.state;
        USB_UNLOCK();
        if(state==PK_USB_SERVICE_P4) {
            remote_console_start=0;
            usb_read_command();
        } else if(remote_console && state==PK_USB_SERVICE_RP_CONSOLE) {
            uint32_t now=usb_platform_ms();
            if(!remote_console_start) remote_console_start=now;
            if(now-remote_console_start>=60000u)
                remote_console=!pk_usb_service_return_p4();
        } else if(state==PK_USB_SERVICE_ERROR) remote_console=false;
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}
#endif
