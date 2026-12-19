#pragma once
#include <stdbool.h>
typedef enum {
    PK_USB_SERVICE_P4 = 0,
    PK_USB_SERVICE_WAITING,
    PK_USB_SERVICE_RP_BOOTROM,
    /* USB switched to the RP running its normal app (CDC console / CC1312R
     * ROM-BSL via CDC). No automatic return; manual pk_usb_service_return_p4
     * hands the port back. */
    PK_USB_SERVICE_RP_CONSOLE,
    PK_USB_SERVICE_ERROR
} pk_usb_service_state_t;
typedef struct {
    pk_usb_service_state_t state;
    bool bootrom_supported;
    bool rp_hello_seen;
    char error[80];
} pk_usb_service_status_t;
void pk_usb_service_status(pk_usb_service_status_t *out);
bool pk_usb_service_enter_rp_bootrom(void);
bool pk_usb_service_enter_rp_blank(void);
bool pk_usb_service_enter_rp_console(void);
bool pk_usb_service_reset_rp(void);
bool pk_usb_service_return_p4(void);

void pk_usb_service_start_commands(void);
