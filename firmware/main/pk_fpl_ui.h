/*
 * pk_fpl_ui.h — Box 4.3" (800x480) 地图航线叠加、顶部导航条与航腿切腿/Direct-To 抽屉。
 *
 * 设计依据：Pilot Kit 3.0 M4 Spec §5.5。
 * 渲染线程单线程消费 pk_fpl_store / pk_fpl_nav，所有大数组放 PSRAM。
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "pk_aero_layer.h" /* pk_aero_rect_t */

#ifdef __cplusplus
extern "C" {
#endif

/* 在地图页面上叠加激活航线（按 leg_phase 分色、当前激活腿加粗高亮、Direct-To 虚线）
 * 与航点符号/名称标签（登记进 occ 占位池避免重叠）。 */
void pk_fpl_map_render_route(uint16_t *fb,
                             double center_lat, double center_lon,
                             uint8_t zoom, float map_rot_deg,
                             bool own_valid, double own_lat, double own_lon,
                             pk_aero_rect_t *occ, int *nocc, int occ_max);

/* 在地图顶栏下方绘制紧凑航线导航条（仅当有激活计划或 Direct-To 时显示）。 */
void pk_fpl_map_render_banner(uint16_t *fb);

/* 命中地图顶部导航条（预览态响应 START NAV / CLR，导航态开关航腿抽屉）。 */
bool pk_fpl_map_banner_hit(int x, int y);
void pk_fpl_map_banner_tap(int x, int y);

/* ── 全局「收到移动设备飞行计划」置顶确认模态窗 ─────────────────────── */
bool pk_fpl_incoming_modal_visible(void);
void pk_fpl_incoming_modal_render(uint16_t *fb);
/* 处理弹窗点击：返回 1=点击「查看并确认」(宿主跳地图全览)，-1=点击「稍后」，0=其余吞掉 */
int  pk_fpl_incoming_modal_tap(int x, int y);

/* ── 盒端航腿列表 / 手动切腿 / Direct-To 抽屉（地图页 & PFD 共用）────── */
bool pk_fpl_drawer_is_open(void);
void pk_fpl_drawer_open(void);
void pk_fpl_drawer_close(void);
void pk_fpl_drawer_toggle(void);

void pk_fpl_drawer_render(uint16_t *fb);

/* 触摸入口：当抽屉打开时拦截全部触控（点击 PREV/NEXT/ACT/DCT/CLR/关闭 或上下滚动）。
 * 返回 true 表示事件已被抽屉消费。 */
bool pk_fpl_drawer_touch_down(int x, int y, bool own_valid, double own_lat, double own_lon);
bool pk_fpl_drawer_touch_move(int x, int y);
void pk_fpl_drawer_touch_up(void);

#ifdef __cplusplus
}
#endif
