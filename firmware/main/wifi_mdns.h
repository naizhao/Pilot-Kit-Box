/*
 * wifi_mdns.h — Pilot Kit Box 局域网 mDNS / DNS-SD 服务公告。
 *
 * 在 Wi-Fi STA 或 SoftAP 就绪期间注册 `_pilotkit._udp`（端口 PK_DISCOVERY_PORT=49190），
 * 供 iOS（NWBrowser / Bonjour）、Android（NsdManager）与 HarmonyOS（@ohos.net.mdns）
 * 无需 IPv4 广播权限即可发现盒子地址，再走单播 PKD1/PKD2 握手与 GDL90 数据流。
 *
 * 身份与安全边界：mDNS 只提供候选 IPv4 与控制端口，不授予订阅或控制权；
 * 实际订阅与数据发送仍严格经由 receiver_discovery + pk_gdl90_wifi_ip_allowed 校验。
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifndef WIFI_MDNS_HOST_TEST
#include "wifi_sta.h"
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define PK_MDNS_SERVICE_TYPE "_pilotkit"
#define PK_MDNS_SERVICE_PROTO "_udp"
#define PK_MDNS_HOSTNAME_BUF_SIZE 24
#define PK_MDNS_ID_BUF_SIZE 13

/* 按 P4 eFuse Base MAC 格式化 RFC 1035 合规主机名："pilotkit-aabbcc"（小写）。 */
bool pk_wifi_mdns_format_hostname(const uint8_t mac[6], char *out, size_t cap);

/* 按 P4 eFuse Base MAC 格式化 12 位小写十六进制设备 ID（与 PKD1/PKD2 同源）。 */
bool pk_wifi_mdns_format_id(const uint8_t mac[6], char *out, size_t cap);

#ifndef WIFI_MDNS_HOST_TEST
/* 按当前 Wi-Fi 会话状态与设备名同步 mDNS 生命周期（幂等，由后台任务周期调用）。 */
void pk_wifi_mdns_sync(const pk_wifi_sta_status_t *sta);
#endif

#ifdef __cplusplus
}
#endif
