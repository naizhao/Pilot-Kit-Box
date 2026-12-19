/* cc -std=gnu11 -Wall -Wextra -Werror -I firmware/test/network_stubs \
 * -I firmware/test/host_stubs -I firmware/main firmware/test/test_network_reboot.c \
 * firmware/main/receiver_discovery.c firmware/main/gdl90_wifi.c firmware/main/gdl90_udp.c \
 * -o /tmp/test-network-reboot && /tmp/test-network-reboot
 * Each child starts with pristine application RAM; only mock flash is shared. */
#include "nvs.h"
#include "gdl90_wifi.h"
#include "wifi_sta.h"
#include "esp_netif.h"
#include <arpa/inet.h>
#include <assert.h>
#include <stdbool.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

typedef struct { char key[16]; unsigned char data[128]; size_t len; } entry_t;
static entry_t *flash;
static entry_t pending;
static bool fail;
int pk_host_nvs_set_blob_calls;

static entry_t *entry(const char *key)
{
    for (int i = 0; i < 8; ++i) if (!strcmp(flash[i].key,key)) return &flash[i];
    for (int i = 0; i < 8; ++i) if (!flash[i].key[0]) return &flash[i];
    assert(0); return NULL;
}

esp_err_t nvs_open(const char *ns, int mode, nvs_handle_t *h)
{ assert(!strcmp(ns,"pk_network")); *h = mode; return ESP_OK; }
void nvs_close(nvs_handle_t h) { (void)h; memset(&pending,0,sizeof pending); }
esp_err_t nvs_get_blob(nvs_handle_t h, const char *key, void *out, size_t *size)
{
    (void)h;
    entry_t *e = entry(key);
    if (!e->len) return ESP_ERR_NVS_NOT_FOUND;
    if (out && *size < e->len) return ESP_ERR_INVALID_SIZE;
    if (out) memcpy(out,e->data,e->len);
    *size=e->len;
    return ESP_OK;
}
esp_err_t nvs_set_blob(nvs_handle_t h, const char *key, const void *data, size_t size)
{
    assert(h == NVS_READWRITE && size <= sizeof pending.data && strlen(key) < sizeof pending.key);
    strcpy(pending.key,key);
    if (size) memcpy(pending.data,data,size);
    pending.len=size;
    ++pk_host_nvs_set_blob_calls;
    return ESP_OK;
}
esp_err_t nvs_erase_key(nvs_handle_t h, const char *key) { return nvs_set_blob(h,key,NULL,0); }
esp_err_t nvs_commit(nvs_handle_t h)
{
    assert(h == NVS_READWRITE && pending.key[0]);
    if (fail) return ESP_FAIL;
    *entry(pending.key)=pending;
    return ESP_OK;
}
int64_t esp_timer_get_time(void) { return 0; }
pk_wifi_sta_status_t pk_wifi_sta_status(void) { return (pk_wifi_sta_status_t){0}; }
bool pk_wifi_sta_submission_begin(uint32_t gen,uint32_t ip) { (void)gen;(void)ip;return false; }
void pk_wifi_sta_submission_end(void) {}
esp_netif_t *esp_netif_get_handle_from_ifkey(const char *s) { (void)s;return NULL; }
bool esp_netif_is_netif_up(esp_netif_t *n) { (void)n;return false; }
esp_err_t esp_netif_get_ip_info(esp_netif_t *n,esp_netif_ip_info_t *ip)
{ (void)n;(void)ip;return ESP_FAIL; }
esp_err_t esp_netif_get_netif_impl_name(esp_netif_t *n,char *s)
{ (void)n;(void)s;return ESP_FAIL; }
int pk_host_setsockopt(int fd,int a,int b,const void *s,socklen_t len)
{ (void)fd;(void)a;(void)b;(void)s;(void)len;return 0; }

static void boot(bool first)
{
    pk_gdl90_wifi_init();
    if (first) {
        assert(pk_gdl90_wifi_add_target("192.0.2.12","4000")==ESP_OK);
        assert(pk_gdl90_wifi_add_rule(false,"192.0.2.13")==ESP_OK);
        assert(pk_gdl90_wifi_add_rule(true,"192.0.2.12")==ESP_OK);
        assert(pk_gdl90_wifi_set_whitelist_mode(true)==ESP_OK);
        fail=true;
        assert(pk_gdl90_wifi_add_target("192.0.2.14","5678")!=ESP_OK);
        assert(pk_gdl90_wifi_set_whitelist_mode(false)!=ESP_OK);
        assert(pk_gdl90_wifi_remove_rule(true,inet_addr("192.0.2.12"))!=ESP_OK);
    }
    pk_gdl90_wifi_endpoint_t target;
    assert(pk_gdl90_wifi_endpoints(0,&target,1,NULL)==1);
    assert(target.target.ipv4_be==inet_addr("192.0.2.12") && target.target.port==4000);
    assert(pk_gdl90_wifi_whitelist_mode() && target.allowed);
    uint32_t ip;
    assert(pk_gdl90_wifi_rules(false,0,&ip,1)==1 && ip==inet_addr("192.0.2.13"));
    assert(pk_gdl90_wifi_rules(true,0,&ip,1)==1 && ip==inet_addr("192.0.2.12"));
}
int main(void)
{
    flash=mmap(NULL,8*sizeof(*flash),PROT_READ|PROT_WRITE,MAP_SHARED|MAP_ANON,-1,0);
    assert(flash!=MAP_FAILED);
    for (int i=0;i<2;++i) {
        pid_t pid=fork();
        assert(pid>=0);
        if (pid==0) { boot(i==0); _exit(0); }
        int status; assert(waitpid(pid,&status,0)==pid && WIFEXITED(status) && WEXITSTATUS(status)==0);
    }
    return 0;
}
