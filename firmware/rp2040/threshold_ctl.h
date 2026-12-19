/* threshold_ctl.h — 比较器门限 PWM（TL_PWM）+ 门限/RSSI 回读。
 * F5：R34=10k × C49=100nF → RC≈1ms（极点≈159Hz）；PWM 20kHz 衰减≈42dB。
 * MVP 固定门限：闭环留给 bring-up 后。
 *
 * 固定默认值 **600** permille 来自实板标定；permille→tl_level 的映射会随
 * 硬件改版变化，**这个常数只在配套的标度下成立**，换板、改分压、动
 * TL_PWM 的 RC 都要重扫，不要照抄数字。
 *
 * ⚠ 当前默认值是在 RXSTALL 丢沿不重锚奇偶的缺陷下测得的（见
 * edge_consume.h）；缺陷修掉之后曲线形状预计会变——高 overrun 的低
 * 门限段本来被额外惩罚了一道。**修掉后必须重扫，再回来订正这个默认值。**
 *
 * ── rssi_raw 不可信────────────────────────────────
 * `H` 报的 rssi_raw **跟着门限 PWM 走**，不是 RF 场强：宽范围里两通道读数
 * 始终一致、随门限同步变化，可排除采样电容没充到位或换通道读错。
 *
 * 机理在网表上：LEVEL_BIAS ─R33(100k)─ SLICER_LEVEL ─R32(10k)─ RF_DET_OUT
 * ─R35(10k)─ RSSI 是一条纯电阻直流通路。只要 RF_DET_OUT
 * 这一端没有被检波器按住，链上没有直流电流，压降就全为 0，RSSI 节点就等于
 * LEVEL_BIAS——正是实测到的样子。为什么没被按住属于硬件侧（U14 供电/贴装/
 * 输出状态），固件量不到，**不在这里下结论**。
 *
 * 固件能做的只有一件事：不要让这个数字看起来像个有效读数。 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define THRESHOLD_CTL_DEFAULT_PERMILLE 600

void threshold_ctl_init(void);
void threshold_ctl_set_permille(int pml);   /* 0..1000，越界按 clamp 处理 */
int  threshold_ctl_get_permille(void);      /* clamp 后的当前生效值 */
int  threshold_ctl_read_level_mv(void);     /* ADC0，门限直流回读 */
/* ⚠ ADC1。**当前不可信**：读回来的是门限那一路的电压，不是 AD8313 的
 * 检波输出。见文件头「rssi_raw 不可信」。任何基于它的判断都不成立。 */
int  threshold_ctl_read_rssi_raw(void);

/* 诊断：连读同一通道 n 次。被驱动的节点应当立刻稳定，悬空的高阻节点会被
 * 采样电容反复充电而漂——用来区分"这一路没人驱动"和"读错了通道"。 */
void threshold_ctl_adc_burst(unsigned int gpio, uint16_t *out, int n);

/* ── 1090 场强窗口（HEALTH_STATS 字段 19）──────────────────────────
 *
 * 1090 没有逐包 RSSI：链路上是把包解成脉冲（PULSES → GPIO19），ADC 采的是
 * AD8313 的直流输出，与帧不同步。这里做的是**窗口峰值**——每调用一次采一个
 * 点，1 Hz 的 HEALTH 上报取走"自上次取走以来的最大值"。
 *
 * 采样间隔必须远快于 1 Hz：Mode-S 帧只有 64/120µs，而 AD8313 输出经
 * R35(10k)/C51(1nF)（τ=10µs）很快回落。100µs 一次意味着室外每秒几百帧时
 * 每个窗口能命中若干帧；只按 1 Hz 采是采不到峰值的。
 *
 * 节流用**调用方传入的时间**，不是内部读时钟：core0 一轮在发 8 帧时可达
 * 数毫秒，窗口语义不能被主循环的快慢左右；也让 host 测试能决定节奏。
 *
 * 已知限制：如果 AD8313 没在驱动 RF_DET_OUT，读到的是门限分压（见本文件
 * 「rssi_raw 不可信」）。窗口峰值无法区分"真信号"和"门限被读进来"，
 * P4 侧靠数值合理性（正常 AD8313 输出不会到 2V 以上）做粗筛。 */
#define THRESHOLD_CTL_RSSI_SAMPLE_INTERVAL_US 100u

/* 清空窗口。开机时调用一次；运行期不需要。 */
void threshold_ctl_rssi_window_reset(void);

/* 距上次成功采样满 THRESHOLD_CTL_RSSI_SAMPLE_INTERVAL_US 时采一个点并
 * 返回 true；否则立即返回 false，不做任何转换。 */
bool threshold_ctl_rssi_window_sample(uint32_t now_us);

/* 取走本窗口峰值并清零。窗口内没有任何样本时返回 -1。
 * 返回单位是 RSSI 节点的 mV（不是 dBm）——斜率/截距随批次和频率变化，
 * 换算留给 P4，RP2040 只负责如实上报 ADC 看到的电压。 */
int threshold_ctl_rssi_window_take_mv(void);

/* USB_VBUS_SENSE 分压**中点**的电压（mV），不是 VBUS 本身。
 *
 * 换算成 VBUS 要乘板型分压比（V4=4.0 / V3=2.0），而 RP2040 是两块板共用的
 * 单一构建、没有板型检测，所以这一步交给 P4（见 board_pins.h:PIN_ADC_VBUS）。
 *
 * 本函数放在 threshold_ctl 而不是新开一个模块：ADC 的初始化和"换通道要丢弃
 * 一次转换"的纪律都在这里，另起炉灶会重复 adc_init、并且很容易漏掉那条纪律。 */
int  threshold_ctl_read_vbus_node_mv(void);

/* V4.13 only; same ADC owner and settled conversion as other channels.
 * 3.3V reference, INA180A1 gain20 * 2 ohm => 40mV/mA. Legacy returns -1. */
int threshold_ctl_read_gnss_current_ua(void);
