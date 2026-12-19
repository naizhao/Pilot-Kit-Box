# 航空电台扫描

扫描复用固件诊断页的 118–137 MHz、25 kHz 步进及 250 ms 驻留。使用单个接收机，启动时保存原台，停止时恢复原台。选择频道后结束扫描并调至该频道。选台使用盒子既有本地异步调谐请求及硬件确认。

同一 Wi-Fi STA 的 GET /api/v1/radio/scan?after=0 返回 JSON。字段 version=1、bootId、session、scanning、round、nowMs、oldestSeq、latestSeq、startHz、endHz、stepHz、dwellMs、gap 及 samples。bootId 随设备重启变化，session 每次启动扫描递增。round 从 1 开始。nowMs 和样本 timeMs 都是设备开机以来的单调毫秒。每项样本包含 seq、round、timeMs、carrierHz、channelKhz、valid、rssiDbmX2。有效 RSSI 以半 dBm 表示，无效时为 null。channelKhz 为 0 的样本无法选台。

after 是上一次实际收到的最后一项 seq；省略等同于 0。每包最多 32 项，顺序递增。样本序号跨同次开机的扫描递增。gap 表示游标已过期，当前包从仍保存的最早样本开始。客户端在 bootId 或 session 变化时清除上一轮扫描会话视图，按新会话从头读取。停止后仍可读取最近历史。

POST 同一路径，Content-Type 为 application/json。请求体为 {"action":"start"}、{"action":"stop"} 或 {"action":"tune","channelKhz":121500}。成功返回 200 的 JSON，含 version=1 及 scanning；成功选台还包含经硬件回读确认的 channelKhz 和 carrierHz。参数错误返回 400，设备状态冲突返回 409，接收机不可用返回 503，非当前 STA 会话返回 403。

盒子本机点选样本调用 pk_airband_scan_tune(channel_khz)，拒绝正在录音或收尾时切台，并用返回的请求号和 pk_airband_get_local_tune_status 核对结果。

停止与选台均在对应请求的硬件回读成功后返回 channelKhz 与 carrierHz。恢复原台失败、被新请求替换或超时返回 409。重复停止可重新尝试失败的恢复。
