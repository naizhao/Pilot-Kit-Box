# Pilot Kit 局域网接收器发现 v1

IPv4 UDP 端口 49190 单独用于控制。ASCII 单行，无换行、NUL 或尾随空格。手机在实际接收 GDL90 的 UDP socket 上发送和接收发现报文，从而自动登记真实监听端口。所有响应由盒子 49190 端口单播回请求源。发现只限同一 Wi-Fi 子网。盒子设备 ID 为 P4 出厂 eFuse Base MAC 的 12 位小写十六进制表示，不能作为认证凭据；协议用于可信局域网。

- 手机广播或单播 `PKD1 FIND <nonce>`。nonce 为每轮随机的 16 位小写十六进制数。
- 盒子回复 `PKD1 OFFER <nonce> <id> <port> <cookie>`。port 是当前 GDL90 发送 socket 的十进制源端口；cookie 为 16 位小写十六进制，绑定此次来源 IP 和端口。发现不会订阅。
- **v2 扩展（透出统一设备名，向后兼容 v1）**：手机发送 `PKD2 FIND <nonce>` 时，盒子回复 `PKD2 OFFER <nonce> <id> <port> <cookie> <name>`，其中第 5 个空格后的整段 `<name>` 为统一设备名（默认 `Pilot Kit Box-<P4_MAC后3字节>`，若用户在设置页自定义了名称则为自定义名，与 BLE 广播名和热点 SSID 严格一致）。订阅同样支持 `PKD2 SUB <id> <cookie>` → `PKD2 OK <id> <cookie> <port>` / `PKD2 DENY <id> <cookie>`。
- 用户选中，或 App 仅认回已保存的设备 ID 后，向该盒子单播 `PKD1 SUB <id> <cookie>`。成功返回 `PKD1 OK <id> <cookie> <port>`，拒绝返回 `PKD1 DENY <id> <cookie>`。订阅须在发现后 15 秒内发起。App 必须匹配本次请求、来源和确认的端口，再用该端点的合法 GDL90 帧确认数据就绪。相同 ID 同时从多个地址出现时停止自动选择。
- 在选中期间每 10 秒重新发现并续订。盒子在 35 秒未续订或网络会话改变时回收自动目标；这些目标不会写入 NVS。手动目标独立。发现和订阅均服从设备访问名单。原有第三方 GDL90 不受此协议影响。

## mDNS / DNS-SD 协同发现

Wi-Fi STA 与 SoftAP 连接就绪期间，盒子通过 mDNS（`espressif/mdns`）对外公告：

- 主机名：`pilotkit-<P4_MAC后3字节小写>.local`
- 服务类型：`_pilotkit._udp`，端口：`49190`（`PK_DISCOVERY_PORT`）
- 实例名：当前统一设备名（默认 `Pilot Kit Box-<MAC后3字节>`，改名后同步更新）
- TXT 记录：`id=<12位小写十六进制MAC>`、`ver=2`、`proto=pkd2`、`name=<统一设备名>`

三端 App（iOS `NWBrowser` / Android `NsdManager` / HarmonyOS `@ohos.net.mdns`）浏览 `_pilotkit._udp` 并解析出 IPv4 后，直接经 GDL90 监听 socket 向该 IPv4 **单播**发送 `PKD2 FIND`（兼容 `PKD1`）握手。mDNS 仅提供候选地址，不替代 `PKD1/PKD2` 挑战与盒子访问名单；该路径在 iOS 上不依赖 `com.apple.developer.networking.multicast` 特殊授权即可工作。
