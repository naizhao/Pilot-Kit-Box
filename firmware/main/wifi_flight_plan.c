/*
 * wifi_flight_plan.c — Wi-Fi HTTP /api/v1/flight-plan 接口实现（Spec §5.3）。
 *
 * 端点：
 *   GET    /api/v1/flight-plan
 *   PUT    /api/v1/flight-plan             (JSON 或 application/octet-stream PKFPL1)
 *   DELETE /api/v1/flight-plan
 *   POST   /api/v1/flight-plan/active-leg
 */
#include "wifi_flight_plan.h"

#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "esp_attr.h"
#include "esp_log.h"
#include "esp_timer.h"

#include "gps.h"
#include "own_ship.h"
#include "pk_fpl_json.h"
#include "pk_fpl_nav.h"
#include "pk_fpl_store.h"

#define FPL_URI            "/api/v1/flight-plan"
#define FPL_ACTIVE_LEG_URI "/api/v1/flight-plan/active-leg"
#define FPL_HTTP_MAX_BODY  (48u * 1024u)

static const char *TAG = "wifi_fpl";
static pk_wifi_http_auth_fn_t s_auth_fn;

/* httpd 单线程串行调度：将大请求体与 128 腿工作区放 PSRAM，不压占 httpd 6 KB 栈。 */
static EXT_RAM_BSS_ATTR char         s_body_buf[FPL_HTTP_MAX_BODY + 1];
static EXT_RAM_BSS_ATTR pk_fpl_plan_t s_parse_plan;
static EXT_RAM_BSS_ATTR pk_fpl_leg_t  s_resp_legs[PK_FPL_MAX_LEGS];

static esp_err_t send_status_empty(httpd_req_t *req, const char *status)
{
    httpd_resp_set_status(req, status);
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, NULL, 0);
}

static esp_err_t send_plan_response(httpd_req_t *req, bool include_idem, bool idempotent)
{
    pk_fpl_summary_t sum;
    uint16_t n_legs = pk_fpl_store_copy_legs(s_resp_legs, PK_FPL_MAX_LEGS, &sum);

    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");

    if (!sum.has_plan && !sum.direct_to.active) {
        return httpd_resp_sendstr(req, "{\"version\":1,\"active\":false}");
    }

    pk_fpl_nav_t nav;
    pk_fpl_nav_get(&nav);

    char head[768];
    pk_fpl_json_format_head(&sum, &nav, include_idem, idempotent, head, sizeof(head));
    if (httpd_resp_sendstr_chunk(req, head) != ESP_OK) return ESP_FAIL;

    char leg_buf[320];
    for (uint16_t i = 0; i < n_legs; ++i) {
        if (i > 0 && httpd_resp_sendstr_chunk(req, ",") != ESP_OK) return ESP_FAIL;
        pk_fpl_json_format_leg(&s_resp_legs[i], i, leg_buf, sizeof(leg_buf));
        if (httpd_resp_sendstr_chunk(req, leg_buf) != ESP_OK) return ESP_FAIL;
    }

    if (httpd_resp_sendstr_chunk(req, "]}") != ESP_OK) return ESP_FAIL;
    return httpd_resp_send_chunk(req, NULL, 0);
}

static void refresh_nav_once(void)
{
    pk_fpl_nav_input_t in = {0};
    pk_gps_state_t gps = {0};
    if (pk_gps_get(&gps) && gps.have_fix) {
        in.pos_valid    = true;
        in.lat_deg      = gps.lat;
        in.lon_deg      = gps.lon;
        in.gs_valid     = gps.have_ground_speed;
        in.gs_kt        = (float)gps.ground_speed_kt;
        in.trk_valid    = gps.have_track;
        in.trk_true_deg = (float)gps.track_deg;
    } else {
        aircraft_t own = {0};
        if (pk_own_ship_resolve_ex(esp_timer_get_time(), AIRCRAFT_STALE_AGE_US,
                                   &own, NULL, NULL) && own.have_position) {
            in.pos_valid    = true;
            in.lat_deg      = own.lat;
            in.lon_deg      = own.lon;
            in.gs_valid     = own.have_ground_speed;
            in.gs_kt        = (float)own.ground_speed_kt;
            in.trk_valid    = own.have_heading;
            in.trk_true_deg = (float)own.heading_deg;
        }
    }
    pk_fpl_nav_step(&in, NULL);
}

static esp_err_t fpl_get_handler(httpd_req_t *req)
{
    if (!s_auth_fn || !s_auth_fn(req)) return send_status_empty(req, "403 Forbidden");
    return send_plan_response(req, false, false);
}

static esp_err_t fpl_put_handler(httpd_req_t *req)
{
    if (!s_auth_fn || !s_auth_fn(req)) return send_status_empty(req, "403 Forbidden");
    if (req->content_len == 0) return send_status_empty(req, "400 Bad Request");
    if (req->content_len > FPL_HTTP_MAX_BODY) return send_status_empty(req, "413 Payload Too Large");

    char ctype[64] = {0};
    if (httpd_req_get_hdr_value_str(req, "Content-Type", ctype, sizeof(ctype)) != ESP_OK) {
        return send_status_empty(req, "400 Bad Request");
    }
    const bool is_json = (strncasecmp(ctype, "application/json", 16) == 0 &&
                          (ctype[16] == '\0' || ctype[16] == ';'));
    const bool is_bin  = (strncasecmp(ctype, "application/octet-stream", 24) == 0 &&
                          (ctype[24] == '\0' || ctype[24] == ';'));
    if (!is_json && !is_bin) return send_status_empty(req, "415 Unsupported Media Type");

    size_t got = 0;
    while (got < req->content_len) {
        int n = httpd_req_recv(req, s_body_buf + got, req->content_len - got);
        if (n <= 0) return ESP_FAIL;
        got += (size_t)n;
    }

    if (!s_auth_fn(req)) return send_status_empty(req, "403 Forbidden");

    bool idempotent = false;
    pk_fpl_result_t res;
    if (is_bin) {
        res = pk_fpl_store_apply_wire((const uint8_t *)s_body_buf, got, &idempotent);
    } else {
        if (memchr(s_body_buf, 0, got) != NULL) return send_status_empty(req, "400 Bad Request");
        s_body_buf[got] = '\0';
        res = pk_fpl_json_parse_plan(s_body_buf, &s_parse_plan);
        if (res == PK_FPL_RES_OK) {
            res = pk_fpl_store_apply_plan(&s_parse_plan, &idempotent);
        }
    }

    if (res == PK_FPL_RES_TOO_LARGE)    return send_status_empty(req, "413 Payload Too Large");
    if (res == PK_FPL_RES_CRC_MISMATCH) return send_status_empty(req, "422 Unprocessable Entity");
    if (res == PK_FPL_RES_IO_ERR)       return send_status_empty(req, "500 Internal Server Error");
    if (res != PK_FPL_RES_OK)           return send_status_empty(req, "400 Bad Request");

    refresh_nav_once();
    /* 无论是否幂等（例如盒子重启后从 SD 卡恢复了旧计划，手机再次点击推送），都弹出确认窗 */
    pk_fpl_store_notify_remote_received();
    ESP_LOGI(TAG, "HTTP PUT /api/v1/flight-plan OK (idempotent=%d)", idempotent ? 1 : 0);
    return send_plan_response(req, true, idempotent);
}

static esp_err_t fpl_delete_handler(httpd_req_t *req)
{
    if (!s_auth_fn || !s_auth_fn(req)) return send_status_empty(req, "403 Forbidden");
    (void)pk_fpl_store_clear();
    pk_fpl_nav_reset();
    ESP_LOGI(TAG, "HTTP DELETE /api/v1/flight-plan OK");
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_sendstr(req, "{\"version\":1,\"active\":false}");
}

static esp_err_t fpl_active_leg_post_handler(httpd_req_t *req)
{
    if (!s_auth_fn || !s_auth_fn(req)) return send_status_empty(req, "403 Forbidden");
    char body[256], ctype[64];
    if (req->content_len == 0 || req->content_len >= sizeof(body) ||
        httpd_req_get_hdr_value_str(req, "Content-Type", ctype, sizeof(ctype)) != ESP_OK ||
        strncasecmp(ctype, "application/json", 16) != 0 ||
        (ctype[16] != '\0' && ctype[16] != ';')) {
        return send_status_empty(req, "400 Bad Request");
    }

    size_t got = 0;
    while (got < req->content_len) {
        int n = httpd_req_recv(req, body + got, req->content_len - got);
        if (n <= 0) return ESP_FAIL;
        got += (size_t)n;
    }
    if (memchr(body, 0, got) != NULL) return send_status_empty(req, "400 Bad Request");
    body[got] = '\0';

    pk_fpl_leg_cmd_t cmd;
    if (!pk_fpl_json_parse_leg_cmd(body, &cmd)) {
        return send_status_empty(req, "400 Bad Request");
    }
    if (!s_auth_fn(req)) return send_status_empty(req, "403 Forbidden");

    pk_fpl_result_t res = PK_FPL_RES_INVALID_ARG;
    switch (cmd.kind) {
    case PK_FPL_LEG_CMD_SET_LEG:
        res = pk_fpl_store_set_active_leg(cmd.index);
        break;
    case PK_FPL_LEG_CMD_NEXT:
        res = pk_fpl_store_step_leg(1);
        break;
    case PK_FPL_LEG_CMD_PREV:
        res = pk_fpl_store_step_leg(-1);
        break;
    case PK_FPL_LEG_CMD_DIRECT_TO: {
        bool have_from = cmd.has_from;
        double flat = cmd.from_lat, flon = cmd.from_lon;
        if (!have_from) {
            pk_gps_state_t gps = {0};
            if (pk_gps_get(&gps) && gps.have_fix) {
                have_from = true;
                flat = gps.lat;
                flon = gps.lon;
            }
        }
        res = pk_fpl_store_set_direct_to(flat, flon, have_from,
                                         cmd.lat, cmd.lon, cmd.ident);
        break;
    }
    case PK_FPL_LEG_CMD_CANCEL_DIRECT_TO:
        res = pk_fpl_store_cancel_direct_to();
        break;
    default:
        break;
    }

    if (res == PK_FPL_RES_NO_PLAN) return send_status_empty(req, "409 Conflict");
    if (res != PK_FPL_RES_OK)      return send_status_empty(req, "400 Bad Request");

    refresh_nav_once();
    return send_plan_response(req, false, false);
}

esp_err_t pk_wifi_flight_plan_register(httpd_handle_t server,
                                       pk_wifi_http_auth_fn_t auth_fn)
{
    if (!server || !auth_fn) return ESP_ERR_INVALID_ARG;
    s_auth_fn = auth_fn;

    const httpd_uri_t uris[] = {
        { .uri = FPL_URI,            .method = HTTP_GET,    .handler = fpl_get_handler },
        { .uri = FPL_URI,            .method = HTTP_PUT,    .handler = fpl_put_handler },
        { .uri = FPL_URI,            .method = HTTP_DELETE, .handler = fpl_delete_handler },
        { .uri = FPL_ACTIVE_LEG_URI, .method = HTTP_POST,   .handler = fpl_active_leg_post_handler },
    };
    for (size_t i = 0; i < sizeof(uris) / sizeof(uris[0]); ++i) {
        esp_err_t err = httpd_register_uri_handler(server, &uris[i]);
        if (err != ESP_OK) return err;
    }
    return ESP_OK;
}
