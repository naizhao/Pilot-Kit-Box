/*
 * wifi_flight_plan.h — Wi-Fi HTTP /api/v1/flight-plan 端点注册模块。
 *
 * 严格沿用 wifi_recordings.c 的 STA/Hotspot 接口绑定与 pk_gdl90_wifi_ip_allowed
 * 访问控制；统一读写 pk_fpl_store 真源。
 */
#pragma once

#include <stdbool.h>
#include "esp_err.h"
#include "esp_http_server.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef bool (*pk_wifi_http_auth_fn_t)(httpd_req_t *req);

/* 在已启动的 httpd 上注册 GET/PUT/DELETE /api/v1/flight-plan 与
 * POST /api/v1/flight-plan/active-leg。 */
esp_err_t pk_wifi_flight_plan_register(httpd_handle_t server,
                                       pk_wifi_http_auth_fn_t auth_fn);

#ifdef __cplusplus
}
#endif
