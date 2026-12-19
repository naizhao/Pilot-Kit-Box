/*
 * boot_splash.h — pre-PFD boot logo screen.
 *
 * Renders the Pilot Kit logo (128×128 RGB565, embedded as a
 * .rodata blob via the build system's EMBED_FILES mechanism) into
 * the centre of the framebuffer, with "PILOT KIT BOX" and a short
 * version line below it. Called from main.c once `pk_display_init()`
 * returns, *before* the rest of the firmware finishes coming up —
 * gives the user something to look at during the ~1 second between
 * LCD ready and PFD task starting (USB host, ESP-Hosted, IMU init,
 * BLE all happen in that window).
 *
 * Once the PFD task starts spinning at 30 FPS it will overwrite the
 * splash on the next frame — no explicit dismiss needed.
 */
#pragma once

#include <stdint.h>

/* Renders the boot splash into the logical 800×480 RGB565 framebuffer. */
void pk_boot_splash_render(uint16_t *fb);

/*
 * 报一步开机进度：logo 下方那条进度条 + 阶段名。
 *
 * 为什么要有它
 * ------------
 * 上电出 logo 后，IMU/气压计初始化和 pk_map_store_scan() 的 pmtiles 扫描
 * 都是**同步**耗时动作，PFD 要再过几秒才起。也就是说 logo 出来以后屏上
 * 是一个一动不动的 logo，用户不知道在等什么。这条进度条就是把这段等待讲清楚。
 *
 * 语义与用法
 * ----------
 *   label  阶段名，直接喂 pk_i18n_text(PK_TR_BOOT_STAGE_*) 的返回值。
 *          描述**接下来要做的事**，所以在耗时动作之前调，不是之后。
 *          NULL 或空串 = 只画条不画字。文案会被拷进模块内的定长缓冲，
 *          调用方不必保证生命周期。
 *   done   已完成的步数，[0, total]，越界自动钳位。
 *   total  总步数，<1 按 1 处理。
 *
 * 内部自己取 framebuffer（pk_display_framebuffer）、重画整屏、同步推屏
 * （pk_display_flush_full），调用方一行即可。点屏失败（framebuffer 为 NULL）
 * 时静默返回——app_main 那边已经记过一条日志了。
 *
 * 只能在 **pk_pfd_start() 之前**调用
 * ---------------------------------
 * PFD 任务一起来就按 30 FPS 独占 framebuffer 与 flush，app_main 再往里画就是
 * 两个写者抢同一块内存 + 抢同一个 flush，会撕帧。所以 ADS-B 链路那一步
 * （adsb 链路任务排在 pk_pfd_start() 之后，理由见 main.c 那段注释）**不在**
 * 这条进度条的覆盖范围内，别为它补一次调用。
 *
 * 建议的调用次序（app_main）：
 *
 *   pk_boot_splash_progress(pk_i18n_text(PK_TR_BOOT_STAGE_START),   0, 3);
 *   pk_boot_splash_progress(pk_i18n_text(PK_TR_BOOT_STAGE_SENSORS), 1, 3);
 *       ← 紧接在 pk_imu_init() 之前。这一步几乎不耗时：
 *         BNO085/BMP388 的握手已经挪进各自的长期任务（见 pk_bringup_retry.h），
 *         init 只做装配。这一格主要是给用户一个"传感器这步过了"的标记。
 *   pk_boot_splash_progress(pk_i18n_text(PK_TR_BOOT_STAGE_MAP),     2, 3);
 *       ← 紧接在 pk_tile_loader_init() 之前（最慢的一步）
 *   pk_boot_splash_progress(pk_i18n_text(PK_TR_BOOT_STAGE_READY),   3, 3);
 *       ← splash 最短驻留那段 vTaskDelay 之前、pk_pfd_start() 之前
 *
 * 每次调用的代价 = 重画一屏 + 一次 full flush，只在上面这几个点调，别放进循环。
 */
void pk_boot_splash_progress(const char *label, int done, int total);
