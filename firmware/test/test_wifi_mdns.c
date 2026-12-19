#include <assert.h>
#include <stdio.h>
#include <string.h>

#define WIFI_MDNS_HOST_TEST 1
#include "../main/wifi_mdns.c"

int main(void)
{
    const uint8_t mac[6] = {0x00, 0x11, 0x22, 0xaa, 0xbb, 0xcc};
    char host[PK_MDNS_HOSTNAME_BUF_SIZE];
    char id[PK_MDNS_ID_BUF_SIZE];

    assert(pk_wifi_mdns_format_hostname(mac, host, sizeof host));
    assert(strcmp(host, "pilotkit-aabbcc") == 0);

    assert(pk_wifi_mdns_format_id(mac, id, sizeof id));
    assert(strcmp(id, "001122aabbcc") == 0);

    assert(!pk_wifi_mdns_format_hostname(NULL, host, sizeof host));
    assert(!pk_wifi_mdns_format_hostname(mac, host, 8));
    assert(!pk_wifi_mdns_format_id(mac, id, 12));

    printf("test_wifi_mdns: PASS\n");
    return 0;
}
