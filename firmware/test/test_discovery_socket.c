/* Reuse the Wi-Fi netif and host send stubs for a deterministic socket collision. */
#define main original_target_suite
#include "test_gdl90_wifi_targets.c"
#undef main
#include "receiver_discovery.h"
#include <errno.h>

static int fixed_attempts, ephemeral_attempts;
static int port_policy_bind(int fd, const struct sockaddr *address, socklen_t length)
{
    struct sockaddr_in candidate = *(const struct sockaddr_in *)address;
    if (ntohs(candidate.sin_port) == PK_DISCOVERY_PORT) {
        ++fixed_attempts;
        /* Unrelated occupant releases the port after the initial attempt. */
        if (fixed_attempts == 1) { errno = EADDRINUSE; return -1; }
    } else if (candidate.sin_port == 0) {
        ++ephemeral_attempts;
        candidate.sin_port = htons(PK_DISCOVERY_PORT);
        if (bind(fd,(struct sockaddr *)&candidate,length) == 0) return 0;
    }
    return bind(fd,address,length);
}
#define bind port_policy_bind
#include "../main/gdl90_wifi.c"
#undef bind

int main(void)
{
    pk_gdl90_wifi_init();
    s_sta.up = true;
    pk_gdl90_wifi_discovery_poll();
    assert(fixed_attempts == 1 && s_control < 0);
    pk_gdl90_wifi_discovery_poll();
    assert(s_control >= 0 && s_port && s_port != PK_DISCOVERY_PORT);
    assert(fixed_attempts == 2 && ephemeral_attempts >= 1);
    close_socket();
}
