# P4 ↔ RP2040 ADS-B 链路协议（UART），v1.4

状态：v1.0 冻结；v1.1、v1.2、v1.3、v1.4 均为向前兼容新增，见
§6 / §7 / §8 / §9 变更清单。修改协议必须
递增 minor（向前兼容新增）或 major（不兼容），并同步更新
`firmware/components/adsb_link_codec/` 与两侧实现及测试。

物理层：UART 8N1，波特率 **921600（台架候选值）**。P4 侧 UART2：RX=GPIO46（RP2040 TXD）、
TX=GPIO32（RP2040 RXD）。RP2040 侧 UART0：TX=GPIO0、RX=GPIO1。

## 1. 帧格式（小端多字节）

| 偏移 | 长度 | 字段 |
|---|---|---|
| 0 | 2 | magic：`0x50 0x4B`（"PK"） |
| 2 | 1 | ver_major（本版 = 1） |
| 3 | 1 | ver_minor（本版 = 4；v1.3 为 3、v1.2 为 2、v1.1 为 1、v1.0 为 0。接收方只校验 major，§3.2） |
| 4 | 1 | msg_type |
| 5 | 1 | seq（每发送方独立 u8 回绕递增） |
| 6 | 2 | payload_len（LE，≤ 576；v1.0 为 464，v1.1 扩容见 §6） |
| 8 | N | payload |
| 8+N | 2 | crc16（LE，CRC-16/CCITT-FALSE：poly 0x1021、init 0xFFFF、无反转；
覆盖偏移 0..8+N-1） |

帧总长上限 = 8 + 576 + 2 = **586 字节**（v1.0 为 474）。
CRC 已知答案向量：`crc16("123456789") = 0x29B1`。

## 2. 消息类型（v1）

| 值 | 名称 | 方向 | payload |
|---|---|---|---|
| 0x01 | HELLO | 双向 | `{u8 proto_min_minor; char build[16]}`（build 以 \0 结尾） |
| 0x02 | CAPABILITIES | RP→P4 | `{u32le caps_bitmask}`（bit0=1090，bit1=978 预留） |
| 0x03 | HEALTH_STATS | RP→P4，1 Hz | 见 §4 |
| 0x10 | MODES_RAW | RP→P4 | `{u8 flags; u8 rssi; u32le rp_ts_us; u8 frame[7 或 14]}`；flags bit0=112-bit 帧；rssi 单位 0.5 dB、0xFF=无值；rp_ts_us 为模 2^32 单调 µs（帧 preamble 首沿；约 71.6 分钟回绕，见下方勘误）；RP2040 MVP 始终提供有效值，0 是合法回绕值 |
| 0x11 | UAT_UPLINK | RP→P4 | v1.1 新增，固定 557 B，见 §6 |
| 0x12 | SWEEP_ROW | RP→P4 | v1.3 新增，门限扫描逐点结果，固定 21 B，见 §8.1 |
| 0x13 | UAT_RX_FRAME | RP→P4 | v1.4 新增，可变 42/60/564 B，见 §9 |
| 0x20 | CONFIG_REQ | P4→RP | `{u8 n; {u8 key; u8 val;} item[n]}`（v1.2，§7） |
| 0x21 | CONFIG_ACK | RP→P4 | `{u8 applied; u8 rejected;}`（v1.2，§7） |
| 0x7F | ERROR | RP→P4 | `{u8 code; u8 len; u8 msg[len]}` |

> 勘误：`rp_ts_us` 为**模 2^32 单调** µs（约
> 71.6 分钟回绕）。消费者必须用无符号差值 `(u32)(ts_now − ts_prev)` 解释
> 时间差，不得把回绕当作回跳。RP2040 MVP 始终提供有效值（preamble 首沿
> 即有）；0 是合法回绕值，**不是**"无值"哨兵。

## 3. 编解码与恢复行为（两侧行为一致，由共享 codec 保证）

1. 字节流按帧头扫描重同步：magic 不符则前进 1 字节。
2. ver_major ≠ 1：本帧作废、前进 1 字节、计 version_mismatch；**不进入工作态**
   （P4 侧 `pk_adsb_link_state` 停在 LINK_PROTO_MISMATCH）。
3. payload_len > 576（v1.0 上限 464；v1.1 扩容见 §6）：作废、前进 1 字节、
   计 len_errors（长度攻击防御）。
4. CRC 错：作废、前进 1 字节、计 crc_errors。
5. **未知 msg_type：CRC 正常校验后必须向上递交**，由应用决定忽略（minor 前向兼容）。
6. seq：接收方检测 `(u8)(seq_now - seq_prev) != 1` 计 seq_gaps；不丢帧、不要求重传。
7. 帧被作废后，流中**后续**合法帧必须仍可解出（滑窗前进 1 字节而非清空）。

> 勘误：实际校验顺序为 **magic → len → CRC → version**；
> `version_mismatch` 仅统计 **CRC 合法**的异版本帧。坏 CRC 一律计 `crc_errors`
> （§3.2 按列表序理解会先查版本，实际以本条为准）。

## 4. HEALTH_STATS payload（u32le × N，均为开机累计）

| 序 | 字段 |
|---|---|
| 0..5 | preamble_hits, frames_56, frames_112, time_degraded, dropped_noise, edge_overruns |
| 6..9 | tx_frames, tx_drops（背压丢帧）, rx_frames, rx_seq_gaps |
| 10 | vbus_mid_mV：USB_VBUS_SENSE **分压中点**电压（mV），**不是 VBUS 本身**（v1.3，见 §8.2） |
| 11 | 门限**实际生效值**（permille；RP 侧 `threshold_ctl_get_permille()`）（v1.3，见 §8.3） |
| 12 | 1090 天线**实际生效值**（0=板载 IFA / 1=外接 J6；RP 侧 `rf_safety`）（v1.3，见 §8.3） |
| 13 | UAT RF flags：bit0=active、bit1=最近探测成功、bit2=idle RSSI 有效、bit3=recovering |
| 14 | UAT idle/noise RSSI（i8 dBm 符号扩展为 u32；不是空中包 RSSI） |
| 15 | UAT 最近一次原始 RF Core/本地探测错误状态（低 16 bit） |
| 16 | UAT 只读 RF 探测成功次数 |
| 17 | UAT 只读 RF 探测失败次数 |
| 18 | UAT RF 接收链重新初始化次数 |
| 19 | 1090 场强窗口峰值（RSSI 节点 mV；`0xFFFFFFFF`=本窗口无样本） |
| 20 | 1090 场强窗口底噪基线（RSSI 节点 mV，256 µs 静默块均值下界；`0xFFFFFFFF`=无样本） |

> 字段 10/11/12 的**存在性由 payload_len 判断**：40 B = 只有 0..9，
> 44 B = 含字段 10，52 B = 含 11/12。接收方必须按 `payload_len >= 4×(idx+1)`
> 逐字段判断，缺字段时回退到本地值——不得拿越界内存当读数（那会是一个看着
> 完全正常的假值）。

> v1.4 新 RP 固件追加字段 13..18，完整 payload 为 76 B；旧前缀保持不变。
> P4 仅在收到该 HEALTH_STATS 后 5 秒内且 UART 链路仍为 LINKED 时将其作为
> 有效健康证据。超过 5 秒无合法帧、或收到 RP HELLO/CAPABILITIES（对端重启）
> 必须使快照失效，不能继续把历史 `active/probe_ok` 显示为绿色。

> **字段 19**（追加在 v1.4 之后，完整 payload 80 B）是 **1090 场强窗口峰值**，
> 不是逐包 RSSI：1090 链路把包解成脉冲（PULSES → GPIO19），ADC 采的是
> AD8313 的直流输出，与帧不同步。RP 侧每 100µs 采一点，每次 HEALTH 上报
> 取走"自上次取走以来的最大值"。单位是**节点 mV**而不是 dBm——斜率/截距
> 随器件批次和频率变化，换算留给 P4，RP 只上报它真正量到的电压。
> `0xFFFFFFFF` 表示本窗口没有任何样本（主循环被 CDC/BSL 阻塞等），
> 不能用 0 代替：AD8313 无信号时输出确实接近地，0 mV 是可能的真读数。
> 该值超过约 2000mV 时应视为不可信（检波器可能没有驱动 `RF_DET_OUT`，
> 读到的是门限分压），但协议层不做判定。

> 字段 3 说明：`time_degraded` 为 sticky 丢沿退化标志——
> 1 = 自启动以来发生过丢沿/断点，断点后的 rp_ts_us 时间可信度降级
> （带轻微提前偏置，单调性不受影响），重启前不清除。原 `resyncs` 槽位
> 从未使用（恒 0），v1.0 起复用；P4 侧 v1.0 可忽略该位（diag 页呈现为
> 后续项）。

## 5. 链路建立与看护

- RP 上电 200 ms 后发 HELLO，之后每 1 s 重发，直到收到任何 P4 合法帧。
- 任一侧收到首个 major 匹配的合法帧即视为 LINKED。
- P4 侧 >5 s 无合法帧 → STALLED（诊断页可见，不重启整机）。
- RP2040 重启后 seq 从 0 重新开始：按 §3.6，`(u8)(seq_now - seq_prev) != 1` 照常计入 seq_gaps——seq 回跳同样被计数器统计。但 P4 状态机只看帧活性（>5 s 无合法帧才 STALLED），从不依据 gap 计数做状态迁移。
- 实现说明：RP 侧 HELLO 由 1 Hz tick 触发，首个 HELLO 在上电后 ≤1 s（上电 200 ms 发 HELLO 为设计意图，实际行为以本条为准）。

## 6. v1.1 变更：UAT_UPLINK

v1.1 只做向前兼容新增，不改变任何 v1.0 消息的字节行为：

1. **payload 上限 464 → 576**（§1/§3.3）：新消息 0x11 的 payload 为 557 B。
   576 = 552 B UAT 帧 + 24 B 余量（覆盖元数据扩展与未来 978 下行 48 B 帧族），
   帧总长上限随之 474 → 586。v1.0 接收方对 557 B 帧按 §3.3 计 len_errors
   作废，滑窗重同步语义不变（§3.7），后续帧仍可解——降级安全。
2. **ver_minor 0 → 1**（§1）：仅编码侧自述；接收方校验规则不变（§3.2 只看
   major，minor 前向兼容）。
3. **新增消息类型 0x11 UAT_UPLINK**（RP→P4）：类型号取 0x1x 原始 RF 帧
   族的下一空位（0x10 = MODES_RAW）。

### 6.1 UAT_UPLINK payload（固定 557 B，小端多字节）

| 偏移 | 长度 | 字段 |
|---|---|---|
| 0 | 1 | rssi：0.5 dB/LSB、无符号，0xFF=无值——与 SPI RX_DESCRIPTOR 同族单位（PROTOCOL_RP2040_CC1312R_SPI.md §4.3），不发明新单位 |
| 1 | 4 | rp_ts_us：模 2^32 单调 µs，**时钟域 = CC1312R 描述符时钟**（SPI §4.3 `ts_us`，RP2040 原样转发；字名沿用 v1.1 载荷族惯例）。差值按 `(u32)(now − prev)` 无符号解释，0 是合法回绕值。**与 §2 MODES_RAW 的 rp_ts_us（RP2040 preamble 沿时钟）不同源——跨链时效比较不得混用** |
| 5 | 552 | frame：978 UAT 上行解调帧**原样**（交织、含各块 20 B RS 校验字） |

设计依据：

- **帧原样透传，RS/解交织/消息层解码在 P4**：
  CC1312R 交付 552 B 含校验字的交织帧，RS 纠错统计跨链路保留。
- **无长度字段**——UAT 上行只有一种帧长 552 B（长/短帧是下行
  概念），payload 总长恒 557 B。接收方校验 `payload_len == 557`，不符即
  整帧丢弃（P4 侧 uat_ingest 不收半帧）。
- **无 flags 字节**——MODES_RAW 需要 flags bit0 区分 56/112-bit 帧长，
  UAT 上行单一帧长，无此需求（最小元数据）。
- **rssi/ts_us 元数据复用 SPI 描述符的语义**——RP2040 转发时直接
  取自 CC1312R 链路 RX_DESCRIPTOR 的同名字段（SPI §4.3），UART 段不改写
  单位与回绕语义，P4 侧可与 1090 路径共用同一套解释代码。

完整性：UART 帧级 crc16（§1）即传输校验；UAT payload 本身**无 CRC**，业务
完整性由 RS(92,72)×6 承担。

### 6.2 golden vector（V1-UPLINK-CLEAN）

帧 = UP-CLEAN 无错上行帧（552 B 与 test_uat_decode.c 的 VEC_UP_CLEAN_552
为同一帧），元数据 rssi=0x37、rp_ts_us=0x11223344：

```
50 4B 01 04 11 00 2D 02          ; magic ver=1.4 type=0x11 seq=0 plen=0x022D
37 44 33 22 11                   ; rssi=0x37, rp_ts_us=0x11223344 (LE)
35 F0 FC 07 30 00 … C1 F7 00 00  ; 552 B 交织帧（UP-CLEAN 全文见
                                  ;   test_uat_decode.c VEC_UP_CLEAN_552）
B6 DD                            ; crc16 = 0xDDB6（LE）
```

帧总长 567 B。**注意 ver_minor 在帧头里、也进 CRC**：每次递增 minor
这个向量的末两字节都会变（v1.1 时是 `AD 5F`、v1.2 时 `A4 21`、v1.3 时
`BC FB`、v1.4 时 `B6 DD`），这属于预期，不是回归；codec 测试钉死同一向量
（test_adsb_link_codec.c
case 19-21 / test_uat_ingest.c 向量节）。

---

## 7. v1.2 新增：CONFIG_REQ / CONFIG_ACK

v1.0/v1.1 把 0x20/0x21 列为"预留不实现"，RP2040 收到一律回 ERROR code=1。
v1.2 给出定义，用于把**天线选择**这类持久配置从 P4 推到 RP2040。

### 7.1 payload

```
CONFIG_REQ (P4→RP):  u8 n;  然后 n 组 { u8 key; u8 val; }        长度 = 1 + 2n
CONFIG_ACK (RP→P4):  u8 applied;  u8 rejected;                    长度 = 2
```

`n ≤ 16`（`ADSB_LINK_CFG_MAX_ITEMS`）。**声明条数与 payload 长度必须严格
相符**，多一字节少一字节都整包拒收并回 ERROR code=2——这不是"宽容"问题，
照单全收等于把来路不明的字节应用到 RF 通路上。

| key | 含义 | val |
|---|---|---|
| 0x01 | 1090 天线 | 0 = 板载 IFA（默认）/ 1 = 外接 J6 |
| 0x02 | GNSS 天线 | 0 = 外接 J2（默认）/ 1 = 板载 patch J8 |
| 0x03 | 1090 门限（v1.3） | 0 = 用固件默认 / 1..100 = 10..1000‰（见 §8.3） |
| 0x04 | 门限扫描开关（v1.3） | 0 = 停止（默认）/ 1 = 启动扫描（见 §8.1） |

未知 key 计入 `rejected` 但不影响其它项——与 §3.5「未知 msg_type 必须递交」
同一条前向兼容原则：对面比我们新的时候，该忽略的是不认识的那一项，不是整包。

### 7.2 状态归属与重推时机

**NVS 里 P4 那一份是真源**，RP2040 上的是它的投影。RP2040 自己不持久化，
上电一律回到 `rf_safety` 的上电安全向量。

key 的取值刻意让 **val=0 等于上电默认**。这样"配置还没送到"和"用户选的就是
默认值"落在同一个 RF 状态上，不会出现半套配置——RF 通路上一半新一半旧最难
查：屏上一切正常，实际接的是另一根天线。

P4 在两个时机下发：用户在设置页改值；以及**每次收到 RP2040 的 HELLO**。
挂在 HELLO 上而不是 linked 边沿，是因为 RP 侧未 linked 时就是 1 Hz 发
HELLO，边沿判定漏一次，用户的选择要等到下次开机才生效。

### 7.3 与 CDC 调试键的关系

RP2040 的 CDC `A/a/N/n` 仍可切天线，但那是**易失**的台架入口：P4 下一次
下发就会覆盖回设置页里存的值。串口提示里已标注。


## 8. v1.3 变更

v1.3 只做向前兼容新增，不改变任何既有消息的字节行为。ver_minor 2 → 3（§1）。

### 8.1 SWEEP_ROW（0x12，RP→P4）：门限扫描逐点结果

RP2040 侧门限扫描状态机每点驻留结束时上报一行。逐点上报而不是整轮攒完再发：
一轮 9 点 × 10 s = 90 s，P4 要能边收边画进度，也要有机会中途叫停。

payload（固定 21 B，小端）：

| 偏移 | 长度 | 字段 |
|---|---|---|
| 0 | 1 | idx：本行是第几点（0 起） |
| 1 | 1 | total：本轮总点数 |
| 2 | 1 | permille_val：该点门限，编码与 CFG_THRESHOLD 相同（§8.3） |
| 3 | 2 | level_mv：该点门限直流回读（mV） |
| 5 | 4 | frames：本点驻留期内 f56+f112 增量 |
| 9 | 4 | pre：preamble 命中增量 |
| 13 | 4 | noise：解码器丢弃计数增量 |
| 17 | 4 | ovr：捕获/解码缓冲溢出增量 |

长度不符整帧拒绝且不写任何输出（与 uat_uplink_decode 同款单元契约）。扫描
开关经 CFG_SWEEP（key 0x04）下发，RP 侧与 CDC 的 `W` 共用同一状态机。

### 8.2 HEALTH_STATS 扩展字段 10（vbus 中点）

payload 由 10×u32（40 B）扩到 11×u32（44 B），新增字段 10：

| 字段 | 含义 |
|---|---|
| 10 | `USB_VBUS_SENSE` **分压中点**电压（mV）——**不是 VBUS 本身** |

分压网物理在 RP2040 的 ADC2（U8 pad 40）。RP2040 是两块板共用的
**单一构建、没有板型检测**，而分压比 V4=30k/10k(4.0)、V3=10k/10k(2.0) 差整整
两倍，所以本侧只报中点电压，换算由 P4 用 `pk_board_profile()` 完成
（`firmware/main/vbus_sense.c`）。

⚠ 该读数**未经标定**：ADC 输入阻抗对分压网有负载，实际中点比理想值低约 7%。
判 5V/9V 档位应直接在中点电压上比门限，不要拿换算后的电压去比 7 V——那会把
偏差带进判据。详见 `vbus_sense.h`。

### 8.3 HEALTH_STATS 扩展字段 11/12 + CFG_THRESHOLD（key 0x03）

payload 再扩到 **13×u32（52 B）**：

| 字段 | 含义 |
|---|---|
| 11 | 门限**实际生效值**（permille，RP 侧 `threshold_ctl_get_permille()`） |
| 12 | 1090 天线**实际生效值**（0=板载 IFA / 1=外接 J6，RP 侧 `rf_safety`） |

**为什么是"实际生效"而不是 P4 下发值**：门限扫描期间 RP 逐点改门限，CDC 的
`A/a` 又能直接切天线，两者都不经过 P4；P4 本地 NVS 里存的只是用户设定值。
诊断日志（`/sdcard/rf1090.csv`）要求"计数与产生它的配置写在同一行"，只有取
RP 实报值才成立，否则扫描窗口内每行计数不同而门限列恒定，事后无法判断。

CFG_THRESHOLD（key 0x03）用于 P4 下发门限，val 编码与 SWEEP_ROW 的
`permille_val` 相同：

```
val = 0        → 用固件默认（不是 0‰）
val = 1..100   → 10..1000‰
val > 100      → 无效，计 rejected（不悄悄套默认值）
```

val=0 必须是"用默认"而不是"0‰"：否则"配置没送到"和"配置是 0‰"落到同一个
字节上，而 0‰ 是灾难性取值（判决电平贴地、比较器被噪声淹没、一帧都解不出）。

### 8.4 前向兼容

接收方必须用 `payload_len >= 4×(idx+1)` 逐字段判断存在性（40 B = 只有 0..9、
44 B = 含字段 10、52 B = 含 11/12），v1.0/v1.1 的 RP2040 只发 40 B。用前缀
继续解析的旧接收方不受影响；新接收方遇到旧发送方时，字段 11/12 回退到 P4
本地值，不得拿越界内存当读数。

## 9. v1.4 变更：UAT_RX_FRAME

v1.4 新增 0x13，不改变旧 0x11 UAT_UPLINK 的编码或解析。新生产路径统一用
0x13 承载 UAT 下行短帧 30 B、下行长帧 48 B 和 uplink 552 B；旧 0x11 helper
继续保留。RP 从 SPI 收到 v1.0 `RX_DESCRIPTOR_LEGACY`（kind=0、固定 552 B）时
必须按旧单位原样转为 0x11；收到 v1.1 `RX_DESCRIPTOR_V2` 才转为 0x13。这样
升级 RP 固件不会把仍运行旧 CC 镜像的 552 B 帧静默丢弃。

payload = 12 B metadata + 原始 RF frame：

| 偏移 | 长度 | 字段 |
|---|---:|---|
| 0 | 1 | `kind`：1=DOWNLINK_SHORT，2=DOWNLINK_LONG，3=UPLINK |
| 1 | 1 | `flags`：bit0=36-bit sync 完整；bit1=RF status OK；bit2=SET_LEN OK；其余必须 0 |
| 2 | 1 | `rssi_dbm`：二补码有符号 dBm |
| 3 | 1 | `reserved0`：必须 0 |
| 4 | 2 | `frame_seq`：u16le，来自 CC1312R；模回绕，gap 可观测 CC 队满丢弃 |
| 6 | 2 | `frame_len`：u16le；严格与 kind 对应 30/48/552 |
| 8 | 4 | `cc_time`：u32le，CC1312R RAT 原始 4 MHz tick；不是 µs |
| 12 | N | `frame`：N=`frame_len`，未经截断或补齐的原始交织帧 |

因此 payload 总长分别为 42、60、564 B，均不超过既有 576 B 上限。编码与解码
两边都必须拒绝未知 kind、kind/长度不匹配、保留 flag、reserved 非 0、声明长度
与 payload 尾长不符；失败不得部分修改输出。UART 帧级 CRC16 继续承担传输
完整性，UAT 的 RS/解交织/消息层解码仍在 P4。

## 10. GNSS 前端扩展：能力版本 2（未台架定标）

本扩展保留现有帧版本 1.4 与 UAT golden vector，以能力版本独立协商。
硬件身份必须来自独立的 `GNSS_FRONT_CAP`，不得按 minor、构建字符串或
`CONFIG_ACK.applied` 推断。RP 构建默认 `PK_RF_FRONTEND=legacy`，V4.13 必须
显式传 `-DPK_RF_FRONTEND=v4_13`（包装脚本使用 `PK_RF_FRONTEND=v4_13`）。
默认 legacy 不配置 GPIO8/9/29，不广播新能力，并拒绝新前端请求。

| 消息 | 类型 | 方向 | 精确长度 |
|---|---:|---|---:|
| GNSS_FRONT_REQ | 0x22 | P4→RP | 10 B |
| GNSS_FRONT_STATE | 0x23 | RP→P4 | 24 B |
| GNSS_FRONT_CAP | 0x24 | RP→P4 | 6 B：`{protocol=2, hardware=1, boot:u32le}` |

能力按原 HEALTH 周期重复广播，保证只重启 P4 也能重新发现。boot 是 RP 每次启动
通过既有 Pico SDK `pico_rand` 产生的非零随机标识；P4 看到 boot 改变，清除旧确认并
发送新的 operation。即使 HELLO/初始 IDLE 丢失、RP 已先接纳旧心跳，也能恢复；
普通状态丢失不会因此重试电气故障。新 P4 未看到该能力
时继续使用旧配置。新 RP 拒绝旧 `ANT_GNSS` key，避免旧 P4 把偏置和通路拆开
控制；1090、门限及扫描的旧 key/ACK 行为保留。新 GNSS 消息不进入旧 ACK FIFO。

REQ：`session:u32le, operation:u32le, source:u8, mode:u8`。
两个 id 均非零；P4 启动随机 session，每次用户操作递增 operation；source 保持
`0=外接 J2 / 1=内置`，mode 为 `0=自动 / 1=手动有源 / 2=手动无源`。
旧 NVS `pk_ant/antgnss` 不变，新增 `pk_ant/gnssmode` 默认自动。
内置 J8 固定有源，不受外口 mode 影响；选中即由 Q5 供电，公共 AT2659S 旁路。相同完整请求每秒续租，不重置探测
或电气故障；同 session/operation 携带不同内容拒绝。

STATE：前 10 B 回显请求；偏移 10 为状态；11 为 flags；12/16/20 分别为
`generation:u32le / sample_ms:u32le / current_uA:u32le`。
flags：bit0 外口偏置开启，bit1 公共 LNA/放大通路开启，bit2 电流测量有效，
bit3 经防抖达到外口有源负载参考值；bit4 内口 Q5 供电；bit5 实际 RF 选择
（0=外口，1=内口）；bit6/7 必须零。`request.source` 仍回显用户请求，不等于
故障断电时的实际选择。电流和时间只有 bit2 为真才有效，
sample_ms 是 RP 单调毫秒，允许 u32 回绕，不能与 P4 时间直接相减。
来源/操作确认、有源负载判断及测量有效性是三个不同概念；状态反映 RP 已执行的
GPIO 命令，并非物理引脚回读或已经收到卫星信号。

状态编号：0=未配置，1=检测中，2=有源通路，3=无源通路，4=无源或未接，
5=过流锁断，6=检测/采样失效锁断，7=控制租约丢失。
故障先关闭偏置再发送状态；过流/采样故障仅新的明确用户操作可解除。
控制租约丢失可在 P4 恢复通信后以新 operation 恢复。

V4.13 输出：GPIO6/7 为互补内外选择，通过一次 SIO masked write 更新；
GPIO8 为外 J2 偏置低有效；GPIO9 高为 LNA 开且走放大通路，低为关且旁路。
先关偏置再改通路，不依赖 RF 开关未保证的 00/11 状态。内置选中为 6=1/7=0、
外偏置关、内 Q5 开、LNA 旁路；外置有源为 6=0/7=1、偏置开、LNA 旁路；外置无源偏置关、LNA 开。
J8 的 Q5 门极接 GPIO7，供电从 R70 上游 GNSS_VCC_RF 取得；ADC3 只能测 J2。
内部 ACTIVE 状态必须 current_valid=false、active_load=false，但可凭实际内选、
内供电开启、LNA 旁路确认来源；界面写“内置有源：已供电”，不称检测到负载。
内部失联/诊断锁断实际执行 GPIO6=0/7=1、GPIO8=1、GPIO9=0，切外口同时关闭
Q5/Q4；遥测实际选择变外口，请求仍为内口，旧 GPS 来源确认作废。
能力版本2的语义与早期原型板不同；版本不匹配不会发送新控制。
旧 P4 无法控制新版前端，RP 拒绝其旧 GNSS key 并保持安全默认；旧硬件 legacy
仍用原协议选择与 ACK，未改出厂默认与 NVS source 值。

工程默认（均需回板校准，不是芯片/天线厂商保证）：

- ADC 由 `threshold_ctl` 独占；GPIO29/ADC3 切换后丢首样本。INA180A1×20、
  2.00Ω采样电阻、3.3V参考，40mV/mA，保留原始 ADC 精度至最终换算。
- 20ms 采样；偏置启动消隐100ms。2.5mA 为有源负载参考，连续3样本判定；
  自动低负载只能称“无源或未接”。手动有源可覆盖低电流判断，仍受安全关断。
- 40mA 连续2样本过流锁断；探测最长500ms；已有有效样本后200ms无新样本锁断。
  J8 不经过该采样支路，无法使用此软件过流检测，内置电气保护依赖硬件。
  软件不取代50mA级硬件限流，尤其不能保护失控CPU或启动消隐期的硬短路。
- 自动“无源或未接”每30s重探一次，每次≤500ms，供电占空比有界，支持后续插入。
  电气故障不周期重试；手动无源不探测、不供电；无有效样本不判为无源。
- 3s无有效请求续租，RP本地关闭偏置；P4 2s无新状态即丢弃确认，显示未知。
  迟到心跳及恢复后的新 ADC 样本必须先检查此前截止时间，不得抹去超时。
- CDC 命令（含读取诊断、BSL/cJTAG 代刷、BOOTSEL）执行前关闭前端，锁存状态6；
  BSL 接收全程拒绝新前端控制。结束后仍须用户重新选择才能恢复，旧心跳不解锁。
  过流/采样锁断不会因租约过期被改成可自动恢复的状态7。
- V4.13 将后台 USB printf 等待限制为1ms；连续 UART RX 内也推进采样。
  SPI 复位的既有102ms等待低于200ms失效窗口；长时阻塞诊断不依赖轮询来关断。

P4 仅接纳匹配完整 request 的状态；source、mode、operation、探测 generation
变化均作废旧 GPS epoch。PROBING/故障不能确认定位来源。GPTXT 保留在
`module_ant_status` 作辅助诊断，V4.13 电流判断不使用它触发重探或恢复供电。

## 11. 978 来源选择扩展（V4.13，待回板验证）

此能力与GNSS独立。`PK_RF_FRONTEND=v4_13`显式启用`PK_UAT_FRONT_V413=1`，
legacy为0，不初始化GPIO20/21、不广播978能力，并对978请求返回ERROR code=3。
不能因为收到GNSS_FRONT_CAP就假定存在978开关；只支持GNSS的固件不具备此能力。

| 消息 | 类型 | 方向 | 精确长度 |
|---|---:|---|---:|
| UAT_FRONT_CAP | 0x25 | RP→P4 | 6 B：`protocol=1, hardware=1, boot:u32le` |
| UAT_FRONT_REQ | 0x26 | P4→RP | 9 B：`boot:u32le, operation:u32le, source:u8` |
| UAT_FRONT_STATE | 0x27 | RP→P4 | 10 B：`boot:u32le, operation:u32le, actual_source:u8, bias=0` |

source：0=内置共享IFA，1=外置J5；默认内置。本版只选择来源，不开放978有源天线
供电控制，Q2偏置始终关闭，不能把GNSS有源/无源模式套到978。
NVS新增`pk_ant/ant978`，默认0，非法存储值回到0；既有1090、GNSS与门限键不变，
旧CONFIG三项长度也不变。两路接收机来源可独立设置，978请求不更改1090或GNSS。

SKY13355-374LF的V1(pin5)=GPIO20、V2(pin2)=GPIO21：H/L选内部ANT1(pin6)→RX(pin3)，
L/H选外部ANT2(pin1)→RX。TX(pin4)在硬件经隔直50Ω端接。先令GPIO3=1关闭Q2，
再以一次SIO masked write同时更新20/21；不使用00/11充当全断。硬件V1上拉/V2下拉
与固件上电内选相同。1090使用同器件但保留GPIO4/5及原有内外真值表。

RP能力携带非零启动cookie并按health周期广播。P4只在精确能力版本/硬件编号匹配后
发送请求，操作号从随机基值递增，避免P4单独重启时复用固定operation=1；改变来源
开启新操作，同一请求每秒续租。RP检查当前启动cookie、非零操作号、合法来源；
相同操作号携带不同来源拒绝且不续租。成功STATE在执行GPIO后生成，并读取当前已应用
来源；状态确认不是物理引脚电压、天线效率或收到有效包的测量。

3秒没有有效978请求，RP在本地轮询中先关偏置并切回内置，随后报告operation=0、
actual_source=0、bias=0，明确表示当前安全默认而非旧请求成功。迟到心跳必须先评估
此前截止时间；重复已过期操作不能自动恢复。P4接到同boot的operation=0默认状态后
立即作废旧确认，下一次发送使用新操作号恢复持久化意图。RP重启同样上电内选，新的
boot使P4丢弃旧确认并重新配置。此轮询策略不替代CPU停转时的硬件复位默认。

P4只将当前cookie、operation、source全部匹配且bias=0的STATE作为来源确认；旧操作、
旧启动、额外供电标志均不能确认。状态2秒过期，能力5秒未刷新后失效；HELLO清除
能力与确认，等待独立能力重新广播。设置页保存选择与“已确认”分开显示；能力缺失时
不提供可点击切换。1090扫频中禁止改变978来源，避免共享IFA负载改变污染扫描结果。

模拟器没有RP能力来源，GNSS/978前端桩默认supported=false、state_known=false，
978行显示切换不可用；不能通过桌面截图伪造实板已经支持。

## 12. V5.3 独立 RF 控制（能力版本 1）

V5.3 使用 RP 直控三路来源与真实旁路、两路受保护 bias 和 INA3221。
不复用 V4.13 GNSS/UAT 的硬件身份或将 bias 与 gain 绑定的状态合同。
帧版本仍为 1.4；精确能力匹配后使用下列消息，多字节均为小端。
共享实现为 `components/adsb_link_codec/rf_v5_protocol.h`。

| 类型 | 消息 | 方向 | 固定 payload 长度 |
|---|---|---|---:|
| 0x28 | RF_V5_CAP | RP→P4 | 6 |
| 0x29 | RF_V5_REQ | P4→RP | 17 |
| 0x2A | RF_V5_STATE | RP→P4 | 46 |

CAP：byte0 protocol=1，byte1 hardware=5，byte2..5 非零 RP boot cookie。
这三种消息不占用旧 CONFIG_ACK FIFO；后续固件代刷消息须另行分配类型号。
RP按既有1000ms健康周期广播CAP；P4连续3000ms未收到完整匹配CAP即使能力、
请求与实际确认失效，并作废GNSS来源证据。STATE或其他流量不能续CAP，失效后不再
下发控制或恢复动作。新匹配CAP触发重新发送完整意图，不清RP故障锁；同boot保留
generation下界与操作号，只有新RP boot重置generation下界。

REQ：`boot:u32, session:u32, operation:u32, source_bits:u8, gain_bits:u8,
bias_gnss:u8, bias1090:u8, recover_mask:u8`。三个身份字段均非零。
三路位图 bit0=GNSS、bit1=1090、bit2=978，其余位必须零；source 0内置/1外置，
gain 0真实旁路/1放大。两路 bias 模式为 OFF=0、AUTO=1、BOARD=2、EXTERNAL=3；
978 不存在 bias 字段。模式与 gain 独立，内置来源不使能对应外口 bias。
recover_mask 仅 bit0=GNSS、bit1=1090 合法，表示显式恢复动作，不持久化。

P4 每次启动使用新非零 session；用户修改或明确恢复开启新 operation，普通
每秒心跳复用完整请求及 operation。RP 对同一操作的恢复动作仅执行一次，普通
续租、HELLO 和重发不能清除锁断。租约为3000ms，过期后实际确认失效；该软件
租约不替代停核时的硬件保护。未知能力不能通过固件 build 字符串推测。

STATE 字节布局：

| 偏移 | 字段 |
|---:|---|
| 0/4/8/12 | boot/session/operation/generation，各 u32 |
| 16/17/18/19 | 实际 source/gain/bias_EN/锁断位图，各 u8 |
| 20/21/22/23 | 原始 FAULT/样本有效/full-scale 位图、ready，各 u8 |
| 24/25 | GNSS/1090 bias status，各 u8 |
| 26/28 | GNSS/1090 样本年龄，各 u16 ms |
| 30/34/38/42 | GNSS电流µA/母线mV、1090电流µA/母线mV，各 i32 |

后三类两口位图同样 bit0=GNSS、bit1=1090，其余必须零。ready仅0/1，表示
固定启动等待是否完成，不能解释成已经检测所有电源轨正常。boot、generation
非零；session/operation 同时为零表示尚未配置或租约失效，不能确认用户请求。
generation在RP单次boot内跨operation全局递增，回绕跳过0。P4按boot保留全局
serial-number下界，包括实际状态过期或开始新请求后；旧op=0状态不能清除新请求。
电流与母线电压保留负数，样本有效、full-scale、锁断相互独立；无效样本不能
解释成0mA无源天线。INA读数不是天线远端电压。

status：OFF=0、PROBING=1、POWERED=2、OPEN=3、HW_FAULT=4、OVERCURRENT=5、
NO_SAMPLE=6、LINK_LOST=7、EXTERNAL=8、STARTUP=9，其他值拒绝。EXTERNAL仅表示
用户选择外供模式，不证明检测到外来电源；HW_FAULT不自动解释成短路。
内置来源对应状态OFF且外口EN关闭；bias EN有效时必须选外置、无原始/锁存故障，
且status为PROBING或POWERED。故障导致EN关闭仍是可上报状态，不能因为它与用户
请求供电不同而丢弃故障信息。外供模式零电流不得自动改变来源、gain或打开bias。

P4分别保存用户意图与匹配boot/session/operation且新鲜的实际状态；ready未完成、
实际source/gain不匹配不能显示已执行。重复或旧操作、旧启动、旧P4会话不得确认。
实际状态过期后显示未知，已接收的较新generation不能被迟到旧状态倒退覆盖。


## 13. V5 固件传输与恢复服务（独立能力版本 1）

本节对应共享 `components/adsb_link_codec/fw_update_protocol.h`，仅由 V5 RP
注册；不改变前述 RF、旧 CONFIG_ACK FIFO 或 V3/V4 合同。P4 自身的 SD OTA
使用 ESP-IDF 双槽机制，不占用本节 target 枚举，也不把初始化 merged 镜像
作为日常 OTA 镜像。当前只有离线及主机验证；V5.3 实板刷写、掉电和恢复仍待验证。

### 13.1 消息与公共字段

所有多字节数均为小端；不得直接序列化 C struct。以下长度均指 payload：

| 类型 | 方向 | 长度 | 用途 |
|---|---|---:|---|
| 0x30 FW_CAP | RP→P4 | 34 | 能力、真实版本及 RAM 容量 |
| 0x31 FW_BEGIN | P4→RP | 59 | 绑定目标、版本、长度与 CRC |
| 0x32 FW_CHUNK | P4→RP | 13..140 | 12 B 头加 1..128 B 数据 |
| 0x33 FW_ACK | RP→P4 | 20 | 请求结果与接收/写入计数 |
| 0x34 FW_STATUS | RP→P4 | 20 | 实际阶段和进度 |
| 0x35 FW_COMMIT | P4→RP | 8 | 提交已校验完整候选 |
| 0x36 FW_ABORT | P4→RP | 8 | 撤销尚可撤销的传输 |
| 0x37 SERVICE_REQ | P4→RP | 10 | 查询、RP ROM 恢复或释放调试总线 |
| 0x38 SERVICE_STATE | RP→P4 | 12 | 服务请求的独立确认 |
| 0x39 FW_STATUS_REQ | P4→RP | 8 | 查询当前传输状态 |

`boot` 为本次 RP 启动非零标识，`transfer` / 服务 `request` 为非零 u32。
旧 boot、错误 transfer 不能推进当前传输。版本为 10 B：major/minor/patch 各
u16，随后 build u32；最低 P4 版本为 6 B semver。build=0 可用于开发态版本
展示，不能作为 BEGIN 或自动安装候选。协议版本 1 不是 RP 固件版本。

FW_CAP 布局：

| 偏移 | 字段 |
|---:|---|
| 0/1 | protocol=1 / hardware=5，各 u8 |
| 2 | boot u32 |
| 6/16 | RP / CC13 版本，各 10 B |
| 26 | known_bits：bit0 RP、bit1 CC13，其余零 |
| 27 | rp_max_logical u32，当前可接收的 RP 逻辑镜像上界 |
| 31 | chunk_max u16，1..128 |
| 33 | caps：bit0 RP_SELF、bit1 CC_SAFE、bit2 BOOTROM、bit3 DEBUG_RELEASE |

未知组件的版本必须全零，不能以旧缓存或构建字符串推断已知。RP 每 1 s 发送
CAP；P4 在 3 s 新鲜度截止后撤销能力和运行版本证据。RP 镜像还必须实际分配
全 RAM 缓冲成功，CAP 上界不保证运行时一定能分配。CC13 运行版本来自实际
SPI HELLO：旧 8 B HELLO 保持兼容，新增 14 B HELLO 才带 patch/build；代刷后
须收到新 HELLO generation 且实际版本完全匹配，旧缓存不能使传输 COMPLETE。

### 13.2 BEGIN、数据和状态布局

FW_BEGIN：

| 偏移 | 字段 |
|---:|---|
| 0/4 | boot / transfer，各 u32 |
| 8 | 当前 P4 版本，10 B |
| 18 | target u8：RP=1、CC13=2 |
| 19/23/27 | logical / physical / physical_crc，各 u32 |
| 31 | 候选固件版本，10 B |
| 41 | min_p4，6 B |
| 47/51/55 | expected_bl / expected_image / expected_ccfg_crc，各 u32 |

RP 的 physical 为 logical 向上对齐 256 B，填充字节 0xFF；physical_crc 覆盖
全部 physical 字节。RP 的三个 expected 字段必须为零。CC13 的 logical 和
physical 均为 0x58000，必须真实包含最后 0x2000 B CCFG；expected_image=0，
BL 四字段须满足 ROM bootloader 合同，CCFG CRC 覆盖从 0x56000
开始的完整 8 KiB。当前真实候选 BL_CONFIG=0xC5FF0DC5，IMAGE_VALID_CONF
位于 0x57FEC 且值为 0；本协议不改变这些固件字段。

FW_CHUNK 偏移 0/4/8 为 boot/transfer/offset，各 u32，偏移 12 起为数据。
顺序必须连续；最近一块完全相同的重传只重复确认，不重复编程。不同内容或
不连续偏移不能冒充已接收。COMMIT/ABORT/STATUS_REQ 为 boot、transfer 两个
u32。重复 COMMIT 返回缓存结果，不再次擦写；冻结后的提交不能撤销。

ACK 和 STATUS 使用同一布局：

| 偏移 | 字段 |
|---:|---|
| 0/4 | boot / transfer，各 u32 |
| 8/9/10/11 | target / stage / result / reserved=0，各 u8 |
| 12/16 | received / programmed，各 u32 |

stage：IDLE=0、RECEIVING=1、READY=2、ERASING=3、PROGRAMMING=4、
VERIFYING=5、COMPLETE=6、ERROR=7、ABORTED=8。result：OK=0、INVALID=1、
INCOMPATIBLE=2、BUSY=3、SEQUENCE=4、CRC=5、IO=6、TIMEOUT=7、ABORTED=8、
NO_MEMORY=9、CCFG=10、VERIFY=11；其他值拒绝。received 不等于 programmed，
ACK 不等于升级成功。发送端单块 ACK 等待为 500 ms，并保留现有三次尝试；
RP 接收端 RECEIVING 会话保留为既有操作时限 5000 ms，不能在发送端首次
500 ms 重传时已清除接收状态。操作等待为 5000 ms；CC13 完成后的新运行
版本确认窗口为 5000 ms 与 500 ms 之和。传输错误应按真实阶段报告，不伪造完成。

### 13.3 提交、安全状态与恢复边界

RP 候选须先全部留在 RAM，校验 boot2 CRC、向量、物理填充 CRC、唯一完整
NUL 终止身份记录及版本/最低兼容字段后才允许 COMMIT。固定 profile 标记和
`PK_FW_IDENTITY_V1|component|v5|version|build|minP4` 身份记录来自真实镜像，
不能被文件名或调用参数替代。只有完整身份记录参与唯一性判定；解析器的裸前缀
或 printf 模板不算记录，额外完整记录仍拒绝。

实际 RP 提交顺序为：冻结传输、撤两口 bias、停 core1 与 DMA、发送提交 ACK、
等待 UART 发送排空，再进入唯一的 self-flash 调用。擦写后执行闭包在
SRAM，调用预先核对的 ROM 函数，校验回读后复位；不返回被覆盖的旧 XIP 应用。
回调返回不能被报告为成功重启。静态 ELF 审计不等于运行时堆峰值或实板验证。

CC13 先写非 CCFG 区，最后 8 KiB 留在 RAM；完整流、设备前缀 CRC、预期 CCFG
和身份均校验后才最后擦写 CCFG，再核整镜像设备 CRC。写后失败/取消保留 ROM
恢复态，不自动复位至可能不完整的旧应用；允许从已有 ROM 状态重新 BEGIN。
取消不能证明旧应用仍可用。CC13 完整写入还不是 COMPLETE，须额外确认上述
新运行 HELLO。真实掉电恢复与器件 ROM 行为仍由实板验收，不作软件保证。

维护期间 RF 用户意图不改写：P4 暂发两口 bias OFF，并等匹配新鲜 EN=0 状态
后才开始代刷。已确认故障的会话 guard 跨 RP 重启保留，自动重发对故障口保持
OFF；只有用户明确恢复操作及匹配的新鲜有效样本/raw 和 latch 均清才解锁。
原始 FAULT、RP latch 和 P4 会话 guard 分开展示，不能把旧锁伪装成当前电平。

### 13.4 USB / 调试服务

SERVICE_REQ 的偏移 0/4 为 boot/request，各 u32，8 为 action u8，9 为零。
SERVICE_STATE 的偏移 0/4 同上，8/9/10 为 action/result/state，各 u8，11 为零。
action：QUERY=0、ENTER_BOOTROM=1、RELEASE_DEBUG=2；state：IDLE=0、ACCEPTED=1、
COMPLETE=2、ERROR=3。相同当前 request/action 的重传只回报缓存，不重复动作；
同 request 改 action 拒绝。升级活动时不得插入恢复盘动作。

ENTER_BOOTROM 在撤 bias 后先回 ACCEPTED 并排空 UART，再进入 RP ROM USB
恢复；ACCEPTED 不是 P4 已观察到 USB 恢复盘的证明。RELEASE_DEBUG 撤 bias 后
释放调试总线，不自动清故障锁或恢复供电。QUERY 返回服务状态与实际 CAP。
USB 通道由 P4 的独立服务状态管理，不能因按钮已按就显示物理切换成功。
