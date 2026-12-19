/*
 * cc -std=gnu11 -ffunction-sections -fdata-sections \
 *   -Wl,$(if [ "$(uname -s)" = Darwin ]; then echo -dead_strip; else echo --gc-sections; fi) \
 *   -I firmware/test/host_stubs -I firmware/main -I firmware/components/adsb_link_codec \
 *   firmware/test/test_wifi_sta_settings.c -lm -o /tmp/test_pk_wifi_sta_settings
 */
/* Host touch regression. Link with dead-code elimination to isolate the
 * production Wi-Fi subpage from the rest of the settings render layer. */
#include "../main/settings_draw.c"
#include <assert.h>

static pk_wifi_sta_status_t station;
static pk_wifi_scan_network_t submitted;
static char manual_ssid[PK_WIFI_STA_SSID_MAX + 1];
static char submitted_password[PK_WIFI_STA_PASSWORD_MAX + 1];
static unsigned scan_joins, manual_joins, scan_starts, leaves;
static bool keyboard_secret, remembered;
static unsigned resumes, forgets;
bool pk_wifi_remembered(void) { return remembered; }
esp_err_t pk_wifi_resume(void) { ++resumes; return ESP_OK; }
esp_err_t pk_wifi_forget(void) { ++forgets; return ESP_OK; }
static pk_keyboard_commit_fn keyboard_commit;

pk_wifi_sta_status_t pk_wifi_sta_status(void) { return station; }
esp_err_t pk_wifi_sta_leave(void) { leaves++; return ESP_OK; }
esp_err_t pk_wifi_sta_scan_start(void) { scan_starts++; return ESP_OK; }
esp_err_t pk_wifi_sta_join_network(const pk_wifi_scan_network_t *network,
                                   const char *password)
{
    submitted = *network;
    strcpy(submitted_password, password);
    scan_joins++;
    return ESP_OK;
}
esp_err_t pk_wifi_sta_join(const char *ssid, const char *password)
{
    strcpy(manual_ssid, ssid);
    strcpy(submitted_password, password);
    manual_joins++;
    return ESP_OK;
}
static unsigned hotspot_joins;
esp_err_t pk_wifi_hotspot_start(const char *ssid, const char *password)
{
    assert(!strcmp(ssid, "Test AP") && !strcmp(password, "test-pass"));
    hotspot_joins++;
    return ESP_OK;
}
const char *pk_i18n_text(pk_tr_id_t id) { (void)id; return ""; }
void pk_keyboard_page_open_wifi(const char *title, const char *initial, int limit,
                                bool secret, pk_keyboard_commit_fn commit,
                                pk_keyboard_cancel_fn cancel)
{
    (void)title; (void)initial; (void)limit; (void)cancel;
    keyboard_secret = secret;
    keyboard_commit = commit;
}

int main(void)
{
    const pk_wifi_scan_network_t open = {
        .ssid = "训练网络", .bssid = {1, 2, 3, 4, 5, 6}, .open = true,
    };
    const pk_wifi_scan_network_t secured = {
        .ssid = "训练网络", .bssid = {6, 5, 4, 3, 2, 1}, .authmode = 3,
    };
    s_scan_rows[0] = open;
    s_scan_rows[1] = secured;
    s_scan_visible = 2;
    wifi_join_touch(100, WIFI_SCAN_TOP + SET_CTL_H);
    assert(scan_joins == 0 && !keyboard_commit);
    wifi_join_touch(100, WIFI_SCAN_TOP);
    assert(scan_joins == 1 && !keyboard_commit && submitted_password[0] == '\0');
    assert(submitted.open && !memcmp(submitted.bssid, open.bssid, 6));
    assert(!memcmp(submitted.ssid, open.ssid, sizeof(open.ssid)));

    wifi_join_touch(100, WIFI_SCAN_TOP + SET_ROW_H);
    assert(scan_joins == 1 && keyboard_secret && keyboard_commit);
    keyboard_commit("");
    assert(scan_joins == 1 && s_wifi_join_error == ESP_ERR_INVALID_ARG);
    s_scan_rows[1] = open; /* A render refresh must not change the selection. */
    keyboard_commit("test-pass");
    assert(scan_joins == 2 && !submitted.open && submitted.authmode == secured.authmode);
    assert(!memcmp(submitted.bssid, secured.bssid, 6));
    assert(!memcmp(submitted.ssid, secured.ssid, sizeof(secured.ssid)));
    assert(!strcmp(submitted_password, "test-pass"));

    wifi_join_touch(400, 420);
    assert(scan_starts == 1 && s_scan_visible == 0);
    wifi_join_touch(550, 420);
    assert(!keyboard_secret);
    keyboard_commit("Hidden-Test");
    wifi_join_touch(230, 250);
    assert(keyboard_secret);
    keyboard_commit("test-pass");
    assert(manual_joins == 1 && !strcmp(manual_ssid, "Hidden-Test") && scan_joins == 2);

    station.state = PK_WIFI_STA_CONNECTED;
    wifi_join_touch(50, 315);
    assert(leaves == 1);
    station.state = PK_WIFI_STA_DISCONNECTED;
    remembered = true;
    wifi_join_touch(420, 64);
    wifi_join_touch(580, 64);
    assert(resumes == 1 && forgets == 1);
    remembered = false;
    s_wifi_manual = s_wifi_hotspot = false;
    wifi_join_touch(500, 365);
    assert(s_wifi_hotspot && !keyboard_secret);
    keyboard_commit("Test AP");
    wifi_join_touch(100, 245);
    assert(hotspot_joins == 0);
    wifi_join_touch(230, 245);
    assert(keyboard_secret);
    keyboard_commit("test-pass");
    assert(hotspot_joins == 1 && !s_wifi_hotspot);
    return 0;
}
