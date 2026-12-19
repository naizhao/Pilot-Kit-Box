/*
 * map_page.c — SD 离线地图页。本机居中跟随，PMTiles 栅格底图 + ADS-B 目标
 * 叠加。设计依据 docs/superpowers/specs/2026-08-01-sd-offline-map-design.md。
 *
 * 数据获取照 traffic_page.c 的 PFD 分支：own_ship 取位置、
 * aircraft_state_snapshot 取目标。绘制原语（pk_pfd_draw_aircraft /
 * pk_aa_puts / pk_pfd_darken_rect …）照抄 traffic_page.c / pfd.c 的用法，
 * 不发明新的绘制抽象层。
 *
 * 与 traffic_page 的关键差异：traffic 是"本机为原点的极坐标"，本页是
 * "地理坐标 → Web Mercator 世界像素 → 屏幕像素"的平移+缩放视口，且整数
 * zoom（V5 为 0..14，旧板为 0..12，无小数级连续缩放——单指触摸硬件不支持捏合，spec 已把这条
 * 手势砍掉，缩放只有 +/− 两档步进，见 touch_gt911.c 顶部注释）。
 *
 * 渲染顺序严格按 spec：底图 blit（含缺瓦片占位）→ ADS-B 目标 → 本机符号 →
 * 比例尺 + 署名 → 最后是页头/按钮等 UI 铬层。
 *
 * north-up / heading-up（2026-08-03 加）：朝向设置用 config_traffic.h 的
 * pk_map_orient_t（设置页"地图朝向"行 + 本页按钮，同一个开关）。2026-09-29
 * 起与雷达页的朝向分拆成两个设置（pk_radar_orient_*）——两页的"机头朝上"
 * 说的不是同一件事，互不踩。north-up 时 map_rot_deg 恒为 0，底图走原来的
 * 轴对齐 blit（memcpy 级，帧率关键路径不碰三角函数）；heading-up 且拿到本机
 * 航向时，底图整体绕视口中心反向旋转 map_rot_deg，走 render_tiles_heading_up()
 * 的逐像素旋转扫描线（整数增量步进 + 按瓦片边界锁采样，不逐像素查表/浮点，
 * 耗时估算见该函数注释）。ADS-B 目标、本机符号、搜索 PIN、pk_aero_layer 的
 * 机场/导航台/FIX 位置都跟着同一个 map_rot_deg 旋转；比例尺/按钮/顶栏等铬层
 * 是屏幕坐标系的东西，不旋转。文字标签一律保持正立——旋转只动"画在哪"，不
 * 动"字形本身"。 */
#include "map_page.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "esp_attr.h"    /* EXT_RAM_BSS_ATTR —— 见 render 里两个大数组的注释 */
#include "esp_log.h"
#include "esp_timer.h"
#include "sdkconfig.h"

#include "display.h"
#include "i18n.h"
#include "pfd_layout.h"
#include "pfd_statusbar.h"
#include "pfd_aa_text.h"
#include "pfd_draw.h"
#include "pfd_font.h"
#include "pfd_icon_font.h"

#include "aircraft_state.h"
#include "config_traffic.h"  /* pk_map_orient_get —— north-up/heading-up 开关，
                              * 设置页"地图朝向"与本页按钮共用（雷达页另有
                              * pk_radar_orient_*，互不影响） */
#include "imu_task.h"   /* pk_imu_sample_get —— 本机符号旋转的 IMU 航向来源 */
#include "mag_var.h"    /* 磁->真 修正，见 own_heading_true_deg 注释 */
#include "own_ship.h"
#include "pk_aero_layer.h"
#include "pk_fpl_ui.h"
#include "pk_win.h"           /* pk_win_set_viewport（W1.5：视口格钉住）*/
#include "pk_callsign.h"    /* pk_callsign_display —— 呼号/ICAO 回退，三页共用 */
#include "aircraft_db.h"    /* pk_aircraft_registration —— 呼号缺失时的注册号回退 */
#include "airline_codes.h"  /* pk_airline_from_callsign —— ICAO 呼号 → IATA 航班号 */
#include "adsb_drawer.h"    /* 点飞机 → 页内详情抽屉（与列表页共用实现） */
#include "traffic_geom.h"   /* pk_traffic_own_press_alt —— 威胁色板的相对高度基准 */
#include "baro.h"             /* pk_baro_get —— 相对高度基准的气压计印证源 */
#include "gps.h"              /* pk_gps_get  —— 同上，GNSS 正高印证/兜底源 */
#include "pk_own_sampler.h"   /* pk_own_sampler_get_phase() —— 显著性跟随本机相位 */
#include "pk_sdcard.h"
#include "pk_tile_loader.h"
#if PK_MAP_STORE_VECTOR
#include "pk_shell.h"         /* pk_shell_set_day_theme —— 快速开灯/日夜切换 */
#include "pk_mvt_labels.h"
#include "pk_clock.h"
#include "pk_map_ownship.h"
#if defined(ESP_PLATFORM)
#define MAP_V3_UX 1
#include "pk_map_sheet.h"
#include "pk_ui_theme.h"
#include "esp_heap_caps.h"
#include "esp_async_memcpy.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#else
#define MAP_V3_UX 0
#endif
#include <sys/time.h>
#include <time.h>
#else
#define MAP_V3_UX 0
#endif
#include "pk_ui_nav.h"

/* ── 视口 / 常量 ─────────────────────────────────────────────────── */
#define MAP_TOP        PFD_BAR_BOT
#define MCX            (PK_DISPLAY_W / 2)
#define MCY            (MAP_TOP + (PK_DISPLAY_H - MAP_TOP) / 2)

#define MAP_ZOOM_MIN   0
#if defined(CONFIG_PK_BOARD_PROFILE_V5)
#define MAP_ZOOM_MAX   14
#else
#define MAP_ZOOM_MAX   12
#endif
#define MAP_ZOOM_DEFAULT 10

/* 底部 UI 铬层：先留出一条署名/比例尺条，按钮贴着它上方，避免互相压。 */
#define FOOTER_H       18
#define FOOTER_Y0      (PK_DISPLAY_H - FOOTER_H)

#define BTN_D          56
#define BTN_HIT_PAD    12
#define BTN_M          16
#define BTN_GAP_ABOVE_FOOTER  8
#define BTN_ZOUT_X     (PK_DISPLAY_W - BTN_M - BTN_D)
#define BTN_ZOUT_Y_DEF (FOOTER_Y0 - BTN_GAP_ABOVE_FOOTER - BTN_D)
#define BTN_ZIN_X      BTN_ZOUT_X
#define BTN_RECENTER_X BTN_M
#define BTN_RECENTER_Y_DEF (FOOTER_Y0 - BTN_GAP_ABOVE_FOOTER - BTN_D)

/* FAB 可拖动，固定坐标躲不开它——每帧按 FAB 当前占位动态避让：竖直方向
 * 与本列按钮堆相交时，把整堆抬到 FAB 上沿之上（顶到 MAP_TOP 为止）。
 * render 与 touch 用同一套结果，保证看见的位置就是点得中的位置。
 *
 * 2026-08-02：右列多了一枚「搜索」，压在 zoom-in 之上，整堆从两枚变三枚。
 * 它**跟着这一堆一起避让**而不是自成一列——避让逻辑只有一份，多开一列就得
 * 再抄一遍相交判定，而这一堆的总高 3×56+2×10 = 188，从 FOOTER_Y0−8 往上排
 * 到 y=266，离 MAP_TOP(48) 还远，摆得下。 */
#define BTN_SEARCH_X   BTN_ZOUT_X
#define BTN_THEME_X    BTN_ZOUT_X
/* 左列自下而上：朝向切换（常驻）→ 回中（仅手动平移时出现）。
 *
 * 朝向钮放最下面而不是回中——它与交通页左下角那枚是同一个功能、同一套图标，
 * 位置也该一致，用户在两页之间切换时手不用重新找。回中是条件出现的，摆在它
 * 上方，出现/消失不会把朝向钮挤走。 */
#define BTN_ORIENT_X   BTN_M
#define BTN_ORIENT_Y_DEF BTN_RECENTER_Y_DEF

/*
 * 「回结果列表」——收起的搜索/详情 sheet 的返回入口（见 map_page.h）。
 *
 * 位置：**左列最上方**，紧贴顶栏下沿。四周都是被占掉的：
 *   - 右列自下而上是 缩放− / 缩放+ / 放大镜，还带 FAB 避让；
 *   - 左列下方是 朝向 / 回中；
 *   - 顶栏 y<48 是状态图标；左下角 y≥462 是比例尺与署名。
 * 左上这块是整屏唯一一处既不与既有元素相撞、又在拇指自然落点上的空地。
 *
 * 为什么不放在 PIN 旁边：PIN 是"我刚查的就是这个"的唯一凭据，它周围必须留白。
 * 而且 PIN 会随视口移动、还会滚出屏外，把返回钮拴在它身上就是把一个常驻功能
 * 挂到一个会跑掉的锚点上。
 *
 * 视觉刻意与其余四枚按钮**完全一致**（同一个 draw_btn_plate、同一支浅色墨）：
 * 它是一枚普通的地图控件，不该和琥珀色的 PIN 抢焦点。
 *
 * 只在有收起的 sheet 时出现，其余时候一格地方都不占。
 */
#define BTN_SHEET_X    BTN_M
#define BTN_SHEET_Y_DEF (MAP_TOP + 10)

#if !MAP_V3_UX
/* FAB 避让：只有一枚钮，用不着上面那套整堆搬迁——相交就挪到 FAB 下沿之下。
 * 往下挪而不是往上：上面就是顶栏，没有余量。FAB 最低只能到 PK_DISPLAY_H−56，
 * 那时它离左上角十万八千里，本分支根本不会进。 */
static int sheet_btn_y(void)
{
    int y = BTN_SHEET_Y_DEF;
    int fx, fy, fw, fh;
    if (pk_ui_nav_fab_rect(&fx, &fy, &fw, &fh)) {
        const int gap = 10;
        const bool left_col = fx < BTN_SHEET_X + BTN_D + BTN_HIT_PAD;
        if (left_col && fy < y + BTN_D + gap && fy + fh > y - gap)
            y = fy + fh + gap;
    }
    return y;
}

static void btn_layout(int *search_y, int *zin_y, int *zout_y, int *recenter_y,
                       int *orient_y)
{
    int zo = BTN_ZOUT_Y_DEF, zi = BTN_ZOUT_Y_DEF - BTN_D - 10;
    int ori = BTN_ORIENT_Y_DEF, rc = BTN_ORIENT_Y_DEF - BTN_D - 10;
    int fx, fy, fw, fh;
    if (pk_ui_nav_fab_rect(&fx, &fy, &fw, &fh)) {
        const int gap = 10;
        bool right_col = fx + fw > BTN_ZOUT_X - BTN_HIT_PAD;
        bool left_col  = fx < BTN_RECENTER_X + BTN_D + BTN_HIT_PAD;
        /* 相交判定要按**整堆**的上沿算（搜索钮在 zi 之上一格），否则 FAB 停在
         * 搜索钮那一格的高度时整堆纹丝不动，搜索钮正好被压住点不着。 */
        if (right_col && fy < zo + BTN_D + gap && fy + fh > zi - BTN_D - 10 - gap) {
            zo = fy - gap - BTN_D;            /* 堆底贴 FAB 上沿 */
            zi = zo - BTN_D - 10;
            if (zi - BTN_D - 10 < MAP_TOP + gap) {  /* 上方不够就翻到 FAB 下方 */
                zi = fy + fh + gap + BTN_D + 10;
                zo = zi + BTN_D + 10;
            }
        }
        /* 左列同样按**整堆**上沿算（回中在朝向之上一格），否则 FAB 停在回中
         * 那一格时整堆不动、回中被压住点不着——右列踩过一次的同一个坑。 */
        if (left_col && fy < ori + BTN_D + gap && fy + fh > rc - gap) {
            ori = fy - gap - BTN_D;
            rc  = ori - BTN_D - 10;
            if (rc < MAP_TOP + gap) {          /* 上方不够就整堆翻到 FAB 下方 */
                rc  = fy + fh + gap;
                ori = rc + BTN_D + 10;
            }
        }
    }
    if (search_y) *search_y = zi - BTN_D - 10;
    if (zin_y) *zin_y = zi;
    if (zout_y) *zout_y = zo;
    if (recenter_y) *recenter_y = rc;
    if (orient_y) *orient_y = ori;
}
#endif /* !MAP_V3_UX */

#define TILE_PX        256

/* ── 状态（跨帧持久，单渲染任务，无需加锁）───────────────────────── */
static uint8_t  s_zoom        = MAP_ZOOM_DEFAULT;
/* 无 GPS fix 时的默认地图中心：ZGGG（广州白云）跑道区。开机没定位就把地图
 * 摆在这里，而不是停在 (0,0) 那个没意义的点（几内亚湾外海）。一旦拿到 fix
 * 且 s_follow=true，中心自动跳到本机位置（见 render 里 own_valid 分支）。 */
#define MAP_DEFAULT_CENTER_LAT  23.3924   /* ZGGG 跑道中线 */
#define MAP_DEFAULT_CENTER_LON  113.2989
static double   s_center_lat  = MAP_DEFAULT_CENTER_LAT;
static double   s_center_lon  = MAP_DEFAULT_CENTER_LON;
static bool     s_follow      = true;    /* true=本机居中跟随；false=手动平移 */
#if PK_MAP_STORE_VECTOR
static pk_map_ownship_t s_own_marker;
static time_t s_own_fix_utc;
#else
static bool     s_have_last_own = false; /* 是否曾经有过一次有效本机位置 */
static double   s_last_own_lat, s_last_own_lon;
#endif

static bool     s_press_active = false;  /* 正在拖动/按下 */
static int      s_press_lx, s_press_ly;  /* 上一帧触点，算增量用 */
static int      s_btn_down = -1;         /* 0=recenter 1=zoom-in 2=zoom-out
                                          * 3=search 4=orient 5=回结果列表，
                                          * -1=无 */
static bool     s_press_moved = false;   /* 本次按压有没有真的挪过视口 */

/* 搜索结果 PIN（见 map_page.h）。经纬度而不是屏幕坐标——视口一动，PIN 要
 * 跟着地面走，存屏幕坐标就成了贴在玻璃上的一个点。 */
static bool   s_pin_valid = false;
static double s_pin_lat, s_pin_lon;
static char   s_pin_label[8];

/* 上一帧 render() 用过的地图旋转角（north-up 恒 0；heading-up 拿到本机航向
 * 时=当前航向，拿不到时也是 0——见 render() 里 map_rot_deg 的计算）。
 * touch_up() 的命中测试要用**与刚画的那一帧完全一致**的投影参数（同
 * s_center_lat/lon 的道理，见 touch_up 头注释），旋转角不像中心点/zoom 那样
 * 是用户操作决定的持久状态，是每帧从实时航向算出来的，所以单独存一份供
 * touch_up 读，不重新走一遍航向解析（触摸回调没有 own/src，也不该现查）。 */
static float  s_map_rot_deg = 0.0f;

/* ADS-B 目标命中快照：render() 每帧发布屏上目标（通过屏内过滤与本机剔除
 * 之后）的屏幕坐标，touch_up() 的点击命中读它。与 s_map_rot_deg 同一条
 * "看得见的就是点得中的"原则——坐标来自与绘制**同一帧**的投影，不存在
 * 一帧的错位。render 与触摸回调都跑在 pfd 任务上，无并发。
 * 只存 icao + 坐标（各 8 字节 × 64 目标 = 512 B），放 PSRAM 保内部堆。 */
static EXT_RAM_BSS_ATTR struct { uint32_t icao; int16_t x, y; } s_ac_hits[AIRCRAFT_TABLE_CAPACITY];
static int s_n_ac_hits;

/*
 * 飞机详情抽屉（2026-10-03 起）：点地图上的飞机原地开关，不再跳 ADS-B 列表。
 * 讲哪架按 ICAO 记（行号会随视口/目标进出漂移），目标过期由 render 收起。
 * s_press_drawer 记"这次按压落在抽屉上"——抽屉区的按压不归地图（不平移、
 * 不判飞机命中），松手时只有绑定按钮有动作，其余只吃掉。
 */
static uint32_t s_drawer_icao;
static bool     s_press_drawer;
static bool     s_press_fpl_drawer;

/* 容差 28 px：取 aero 层同款上限（GT911 抖动比手机大，见 0088a64f）。
 * 飞机符号本体 9 px，容差给到符号半径外 ~20 px 才点得中。 */
#define AC_HIT_RADIUS_PX 28

/* 点击命中测试：28 px 内最近的目标；没有返回 0。触摸回调跑在 pfd 任务的
 * 6 KB 栈上（见 0088a64f 的栈约束说明），这里只读快照数组，最坏 64 次
 * 距离比较，无库查询、无动态分配。 */
static uint32_t pk_map_page_hit_aircraft(int lx, int ly)
{
    uint32_t best = 0;
    int best_d2 = AC_HIT_RADIUS_PX * AC_HIT_RADIUS_PX;
    for (int i = 0; i < s_n_ac_hits; i++) {
        const int dx = lx - s_ac_hits[i].x;
        const int dy = ly - s_ac_hits[i].y;
        const int d2 = dx * dx + dy * dy;
        if (d2 < best_d2) { best_d2 = d2; best = s_ac_hits[i].icao; }
    }
    return best;
}

/* ── Web Mercator 世界像素 ↔ 经纬度（度）── */
static void lonlat_to_world(double lon, double lat, uint8_t z, double *wx, double *wy)
{
    if (lat >  85.0511) lat =  85.0511;
    if (lat < -85.0511) lat = -85.0511;
    double n = (double)(1u << z) * (double)TILE_PX;
    double latrad = lat * M_PI / 180.0;
    *wx = (lon + 180.0) / 360.0 * n;
    *wy = (0.5 - log(tan(M_PI / 4.0 + latrad / 2.0)) / (2.0 * M_PI)) * n;
}

static void world_to_lonlat(double wx, double wy, uint8_t z, double *lon, double *lat)
{
    double n = (double)(1u << z) * (double)TILE_PX;
    *lon = wx / n * 360.0 - 180.0;
    double yfrac = wy / n;
    double latrad = atan(sinh(M_PI * (1.0 - 2.0 * yfrac)));
    *lat = latrad * 180.0 / M_PI;
}

/* 世界像素 → 屏幕像素，按 (cos_r,sin_r)=(cos,sin)(map_rot_deg) 把内容绕视口
 * 中心旋转。这是**正变换**（世界→屏幕），ADS-B 目标/本机符号/搜索 PIN 这些
 * "个位数量级"的点都走它——north-up 时 cos_r=1,sin_r=0 退化成原来的纯平移，
 * 不需要为这几十个点单独维护一条快路径。
 *
 * 与 pk_aero_layer.c 的 proj_screen() 是**同一套矩阵**（sx=dx·cos+dy·sin，
 * sy=dy·cos−dx·sin），两边分属两个文件是因为 pk_aero_layer 的视口宏
 * （AERO_MCX/AERO_MCY）是它自己抄的一份、不导出——公式必须逐字同步，任何一处
 * 改了另一处要跟着改，否则底图转了、叠加层没转，画面会整体错位。 */
static inline void world_to_screen_rot(double wx, double wy, double cwx, double cwy,
                                       double cos_r, double sin_r, int *sx, int *sy)
{
    const double dx = wx - cwx, dy = wy - cwy;
    *sx = MCX + (int)lround(dx * cos_r + dy * sin_r);
    *sy = MCY + (int)lround(dy * cos_r - dx * sin_r);
}

/*
 * heading-up 底图：逐屏幕行做**增量步进**的逆向采样，把 north-up 快路径换成
 * "旋转扫描线"，不用离屏画布+整体旋转的两趟方案（那个方案的第二趟要多一次
 * 800×432 的全屏拷贝+双线性/最近邻重采样，且离屏画布本身要一块 800×480×2B
 * ≈768KB 的缓冲区，即使放 PSRAM 也是一次额外的读写往返；逐像素方案只有一趟，
 * 没有这块开销）。
 *
 * 数学：设本函数把内容绕视口中心 (MCX,MCY) 反向旋转 map_rot_deg 度，屏幕
 * 偏移 (sdx,sdy)=(x-MCX,y-MCY) 对应的世界偏移是**逆旋转**：
 *     wdx = sdx·cos(H) − sdy·sin(H)
 *     wdy = sdx·sin(H) + sdy·cos(H)     (H = map_rot_deg，与 world_to_screen_rot
 *                                         的正变换互为转置——旋转矩阵是正交阵)
 * 固定一行（sdy 不变），wdx/wdy 随 sdx 每 +1 线性递增 cos(H)/sin(H)——这正是
 * "沿扫描线增量步进"：每列只需 wx+=cosH、wy+=sinH 两次加法，不必重算三角函数
 * 或重新做除法。
 *
 * 定点化：cosH/sinH 与累加器都转成 Q8 定点整数（乘 256）而不是每像素跑
 * double：
 *   - world 像素坐标在 zoom≤14 时最大 2^14×256=4,194,304，乘 256 后
 *     为 2^30，加上视口偏移仍落在 int32_t 范围内（上限 2.15×10^9），一次 32 位加法搞定，
 *     不需要 int64；
 *   - 单步误差 ≤0.5/256 世界像素，累加 800 步最坏漂移 ≈1.56/256 ≈ 0.006 像素，
 *     远小于 1 像素，肉眼与量测都看不出；
 *   - tx = wx_fp >> 16（Q8 再除以 256 定位到瓦片，等价再右移 8，合计 16）；
 *     lx = (wx_fp >> 8) & 0xFF（瓦片内局部坐标，256 对齐，移位+掩码代替取模）。
 *     两者都依赖"负数算术右移在这颗目标（RISC-V + gcc）上是符号扩展"这一条
 *     实现定义行为——本项目的 riscv32-esp-elf 工具链恒如此，是嵌入式/图形代码
 *     里公认可依赖的写法，这里落成注释而不是当成理所当然。
 *
 * 单像素成本（tile 命中、未跨瓦片边界的稳态路径）：2 次 int32 加法（步进）
 * + 2 次移位+掩码（tx/ty 与 lx/ly）+ 2 次整数比较（判断是否跨瓦片）+ 1 次
 * 数组下标读——十条上下的整数指令，个位数周期量级（不含 fb 写回与 cache miss）。
 * 跨瓦片边界时才多付一次 pk_tile_loader_lock_sample()（一次路由查找 + 一次
 * 哈希/线性查表 + 一把互斥量），一整行横跨的瓦片数最多 (800/256)+2 ≈ 5 张，
 * 432 行 × 5 ≈ 2160 次——量级与 north-up 路径每帧最多 ~15 次 try_blit() 调用
 * 不同，但每次的成本也低得多（不做 256×256 整块拷贝，只挂一个指针）。
 *
 * 与 north-up 的差异（已知取舍，未做的原因见下）：
 *   - 不做 ancestor 放大回退（try_blit_ancestor 那一套）：未命中的像素直接
 *     露出函数外层已经填过的背景色，不画缺瓦片网格。给每个缺失像素单独算
 *     "属于哪个 256 网格、网格内第几个格子"要重新引入按瓦片对齐的坐标系，
 *     增加的分支/查表成本不值得——旋转态本来就是新瓦片正在到达的过渡状态，
 *     真瓦片一到自然替换，与 north-up 的连续性诉求（overzoom 场景）不是
 *     同一件事。
 *   - 不做双线性插值：最近邻（整数截断）与 north-up 的 blit_tile_scaled 一致，
 *     没有引入新的视觉差异。
 */
/* Prioritize missing tiles center-outward, kick off coarse z-1 parent
 * placeholder tile(s) at queue front when entering an uncached view, and track
 * exact static-viewport full-load timing (first tile + all visible tiles). */
static void request_grid_tiles_prioritized(uint8_t zoom, int32_t tx0, int32_t ty0,
                                           int gw, int gh,
                                           const pk_tile_grid_entry_t *grid,
                                           double cwx, double cwy,
                                           int64_t now_us)
{
    const int32_t ntiles = (int32_t)1 << zoom;
    typedef struct {
        int32_t tx, ty;
        int32_t dist2;
    } miss_tile_t;
    miss_tile_t miss[64];
    int n_miss = 0, total_valid = 0, exact_hits = 0, no_bg_count = 0;

    const double ctx_f = cwx / (double)TILE_PX;
    const double cty_f = cwy / (double)TILE_PX;

    for (int gy = 0; gy < gh; gy++) {
        const int32_t ty = ty0 + gy;
        if (ty < 0 || ty >= ntiles) continue;
        for (int gx = 0; gx < gw; gx++) {
            const int32_t tx = tx0 + gx;
            if (tx < 0 || tx >= ntiles) continue;
            total_valid++;
            const pk_tile_grid_entry_t *e = &grid[gy * gw + gx];
            if (e->exact_hit) {
                exact_hits++;
                continue;
            }
            if (!e->data) no_bg_count++;
            if (!e->negative && n_miss < 64) {
                double dx = ((double)tx + 0.5) - ctx_f;
                double dy = ((double)ty + 0.5) - cty_f;
                miss[n_miss++] = (miss_tile_t){
                    .tx = tx, .ty = ty,
                    .dist2 = (int32_t)((dx * dx + dy * dy) * 256.0),
                };
            }
        }
    }

    /* Static-page full-load telemetry (logs once when all visible tiles settle). */
    uint64_t view_sig;
    {
        static uint64_t s_view_sig;
        static int64_t  s_start_us, s_first_us, s_bg_us;
        static bool     s_logged;
        uint32_t theme = 0;
#if PK_MAP_STORE_VECTOR
        theme = pk_tile_loader_is_night() ? 1u : 0u;
#endif
        view_sig = ((uint64_t)zoom << 56) | ((uint64_t)theme << 55) |
                   ((uint64_t)(uint32_t)(tx0 & 0xFFFF) << 32) |
                   ((uint64_t)(uint32_t)(ty0 & 0xFFFF) << 16) |
                   ((uint64_t)(uint8_t)gw << 8) | (uint64_t)(uint8_t)gh;
        if (view_sig != s_view_sig) {
            s_view_sig = view_sig;
            s_start_us = now_us;
            s_first_us = (exact_hits > 0) ? now_us : 0;
            s_bg_us    = (no_bg_count == 0 && total_valid > 0) ? now_us : 0;
            s_logged   = (exact_hits >= total_valid);
        } else if (!s_logged && total_valid > 0) {
            if (s_bg_us == 0 && no_bg_count == 0) s_bg_us = now_us;
            if (s_first_us == 0 && exact_hits > 0) s_first_us = now_us;
            if (exact_hits >= total_valid) {
                s_logged = true;
                ESP_LOGI("map_page",
                         "MAP_LOAD COMPLETE z=%u %s tiles=%d/%d bg=%dms first=%dms all=%dms",
                         (unsigned)zoom, theme ? "night" : "day",
                         exact_hits, total_valid,
                         s_bg_us ? (int)((s_bg_us - s_start_us) / 1000) : -1,
                         s_first_us ? (int)((s_first_us - s_start_us) / 1000) : 0,
                         (int)((now_us - s_start_us) / 1000));
            }
        }
    }

    if (n_miss == 0) return;

    /* Insertion sort missing tiles ascending by distance from viewport center. */
    for (int i = 1; i < n_miss; i++) {
        miss_tile_t key = miss[i];
        int j = i;
        while (j > 0 && miss[j - 1].dist2 > key.dist2) {
            miss[j] = miss[j - 1];
            j--;
        }
        miss[j] = key;
    }

    for (int i = 0; i < n_miss; i++) {
        pk_map_route_result_t route;
        if (pk_tile_loader_route(zoom, (uint32_t)miss[i].tx,
                                 (uint32_t)miss[i].ty, &route)) {
            pk_tile_loader_request(&route);
        }
    }

#if PK_MAP_STORE_VECTOR
    /* Cold-start parent placeholder: push 1-2 coarse z-1 parent tiles to the
     * FRONT of the queue AT MOST ONCE per view signature when >=4 tiles have
     * neither exact tile nor any cached ancestor (prevents parent ping-pong). */
    {
        static uint64_t s_parent_sig;
        if (zoom >= 3 && zoom <= 11 && no_bg_count >= 4 && s_parent_sig != view_sig) {
            s_parent_sig = view_sig;
            const uint8_t pz = (uint8_t)(zoom - 1);
            const int32_t pntiles = (int32_t)1 << pz;
            int32_t ptx[2], pty[2];
            int np = 0;
            for (int i = 0; i < n_miss && np < 2; i++) {
                int32_t px = miss[i].tx >> 1;
                int32_t py = miss[i].ty >> 1;
                if (px < 0 || px >= pntiles || py < 0 || py >= pntiles) continue;
                bool dup = false;
                for (int k = 0; k < np; k++)
                    if (ptx[k] == px && pty[k] == py) { dup = true; break; }
                if (!dup) { ptx[np] = px; pty[np] = py; np++; }
            }
            for (int k = np - 1; k >= 0; k--) {
                /* Only promote z-1 placeholder to queue front when it is an instant
                 * L2 disk cache hit (~30 ms). Cold z-1 tiles would trigger a slow
                 * cross-DB SQLite read and delay crisp center z tiles by 3-5 s. */
                if (!pk_tile_loader_has_fast_tile(pz, (uint32_t)ptx[k], (uint32_t)pty[k])) {
                    continue;
                }
                pk_map_route_result_t proute;
                if (pk_tile_loader_route(pz, (uint32_t)ptx[k], (uint32_t)pty[k], &proute)) {
                    pk_tile_loader_request_front(&proute);
                }
            }
        }
    }
#endif
}

static bool render_tiles_heading_up(uint16_t *fb, double cwx, double cwy, uint8_t zoom,
                                    double cos_r, double sin_r, uint32_t now_ms,
                                    int64_t now_us, uint16_t col_bg)
{
    const int32_t ntiles = (int32_t)1 << zoom;
    const int32_t COS_FP = (int32_t)lround(cos_r * 256.0);
    const int32_t SIN_FP = (int32_t)lround(sin_r * 256.0);

    /* Compute rotated visible tile bounding box ONCE per frame (at most ~6x6). */
    const double hw = (double)(PK_DISPLAY_W / 2);
    const double hh = (double)((PK_DISPLAY_H - MAP_TOP) / 2);
    const double hx = fabs(cos_r) * hw + fabs(sin_r) * hh;
    const double hy = fabs(sin_r) * hw + fabs(cos_r) * hh;
    int32_t tx_min = (int32_t)floor((cwx - hx) / TILE_PX);
    int32_t tx_max = (int32_t)floor((cwx + hx) / TILE_PX);
    int32_t ty_min = (int32_t)floor((cwy - hy) / TILE_PX);
    int32_t ty_max = (int32_t)floor((cwy + hy) / TILE_PX);
    if (tx_min < 0) tx_min = 0;
    if (ty_min < 0) ty_min = 0;
    if (tx_max >= ntiles) tx_max = ntiles - 1;
    if (ty_max >= ntiles) ty_max = ntiles - 1;

    const int gw = (tx_max >= tx_min) ? (int)(tx_max - tx_min + 1) : 0;
    const int gh = (ty_max >= ty_min) ? (int)(ty_max - ty_min + 1) : 0;
    enum { MAX_GRID_CELLS = 64 };
    if (gw <= 0 || gh <= 0 || gw * gh > MAX_GRID_CELLS) {
        pk_pfd_fill_rect(fb, 0, MAP_TOP, PK_DISPLAY_W, PK_DISPLAY_H, col_bg);
        return false;
    }

    /* Pre-resolve all visible tiles under a SINGLE s_lock hold (replaces up to
     * 2,160 per-scanline mutex locks + 4,320 atan(sinh()) calls per frame!). */
    static EXT_RAM_BSS_ATTR pk_tile_grid_entry_t s_grid[MAX_GRID_CELLS];
    pk_tile_loader_lock_grid(zoom, tx_min, ty_min, gw, gh, now_ms, s_grid);

    for (int y = MAP_TOP; y < PK_DISPLAY_H; y++) {
        const double sdy = (double)(y - MCY);
        const double wx0 = cwx + (double)(0 - MCX) * cos_r - sdy * sin_r;
        const double wy0 = cwy + (double)(0 - MCX) * sin_r + sdy * cos_r;
        int32_t wx_fp = (int32_t)lround(wx0 * 256.0);
        int32_t wy_fp = (int32_t)lround(wy0 * 256.0);

        int32_t cur_tx = INT32_MIN, cur_ty = INT32_MIN;
        const uint16_t *cur_data = NULL;
        uint32_t cur_shift = 0, cur_crop_x0 = 0, cur_crop_y0 = 0;
        uint16_t *dst_row = &fb[(size_t)y * PK_DISPLAY_W];

        for (int x = 0; x < PK_DISPLAY_W; x++, wx_fp += COS_FP, wy_fp += SIN_FP) {
            const int32_t tx = wx_fp >> 16;
            const int32_t ty = wy_fp >> 16;
            if (tx != cur_tx || ty != cur_ty) {
                cur_tx = tx; cur_ty = ty;
                if (tx < tx_min || tx > tx_max || ty < ty_min || ty > ty_max) {
                    cur_data = NULL;
                } else {
                    const pk_tile_grid_entry_t *e = &s_grid[(ty - ty_min) * gw + (tx - tx_min)];
                    cur_data    = e->data;
                    cur_shift   = e->shift;
                    cur_crop_x0 = e->crop_x0;
                    cur_crop_y0 = e->crop_y0;
                }
            }
            if (!cur_data) {
                dst_row[x] = col_bg;
                continue;
            }
            const uint32_t lx = ((uint32_t)(wx_fp >> 8)) & 0xFFu;
            const uint32_t ly = ((uint32_t)(wy_fp >> 8)) & 0xFFu;
            const uint32_t sx_in = cur_crop_x0 + (lx >> cur_shift);
            const uint32_t sy_in = cur_crop_y0 + (ly >> cur_shift);
            dst_row[x] = cur_data[sy_in * TILE_PX + sx_in];
        }
    }

    pk_tile_loader_unlock_grid();

    bool all_complete = true;
    for (int i = 0; i < gw * gh; i++) {
        if (!s_grid[i].exact_hit && !s_grid[i].negative) {
            all_complete = false;
            break;
        }
    }

    /* Enqueue missing target-zoom tiles (center-outward + parent placeholder). */
    request_grid_tiles_prioritized(zoom, tx_min, ty_min, gw, gh, s_grid, cwx, cwy, now_us);
    return all_complete;
}

#if !MAP_V3_UX
/* ── 圆形按钮底（照抄 traffic_page.c 的 draw_btn_plate，本页自成一份：
 * 那份是 static，不跨文件导出，同一套视觉语言直接照抄写法）── */
static void draw_btn_plate(uint16_t *fb, int x, int y, bool down)
{
    const uint16_t face = down ? pk_rgb565( 62,  84, 112) : pk_rgb565( 22,  30,  42);
    const uint16_t edge = down ? pk_rgb565(210, 228, 245) : pk_rgb565(120, 145, 175);
    const int r = BTN_D / 2, cx = x + r, cy = y + r;
    for (int dy = -r; dy <= r; ++dy) {
        for (int dx = -r; dx <= r; ++dx) {
            const int d2 = dx * dx + dy * dy;
            if (d2 > r * r) continue;
            const int px = cx + dx, py = cy + dy;
            if (px < 0 || px >= PK_DISPLAY_W || py < 0 || py >= PK_DISPLAY_H) continue;
            fb[py * PK_DISPLAY_W + px] = (d2 >= (r - 2) * (r - 2)) ? edge : face;
        }
    }
}
#endif /* !MAP_V3_UX */

/* 放大镜图标：一个圆环 + 一根 45° 手柄。
 *
 * 为什么不用 pk_pfd_draw_arc_aa 画那个圆：它把 360° 按 1.5° 拆成 240 段
 * draw_line_aa，pk_aero_layer 就是这么从 8 FPS 掉到 5 FPS 的（见该文件的
 * 性能坑记录）。这里直接按 d² 判环带，一次双重循环 24×24 就画完。
 *
 * 也不用图标字体：pfd_icon_font 里没有放大镜，为一个 22 px 的图形去重跑
 * 字库生成器不划算，而这一个形状用几何原语就能画准。 */
#if PK_MAP_STORE_VECTOR
/* 快速开灯图标（白底/深底地图切换）：
 *   light_on=true  → 金黄实心灯泡 + 放射光线（已开灯 / 日间亮色地图）；
 *   light_on=false → 浅蓝灰空心灯泡轮廓（已关灯 / 夜间暗色地图）。 */
static void draw_lamp_icon(uint16_t *fb, int cx, int cy, bool light_on)
{
    const uint16_t bulb_col = light_on ? pk_rgb565(255, 212, 68) : pk_rgb565(178, 196, 218);
    const uint16_t base_col = pk_rgb565(170, 184, 202);
    const int bx = cx, by = cy - 3;
    const int r_out = 8, r_in = 6;
    for (int dy = -r_out; dy <= r_out; ++dy) {
        for (int dx = -r_out; dx <= r_out; ++dx) {
            const int d2 = dx * dx + dy * dy;
            if (d2 > r_out * r_out) continue;
            if (!light_on && d2 < r_in * r_in) continue;
            const int px = bx + dx, py = by + dy;
            if (px >= 0 && px < PK_DISPLAY_W && py >= 0 && py < PK_DISPLAY_H)
                fb[py * PK_DISPLAY_W + px] = bulb_col;
        }
    }
    /* Neck & screw base under bulb */
    pk_pfd_fill_rect(fb, bx - 4, by + 7, bx + 5, by + 11, base_col);
    pk_pfd_fill_rect(fb, bx - 3, by + 12, bx + 4, by + 14, base_col);
    if (light_on) {
        /* 5 short warm rays around top & sides of lit bulb */
        pk_pfd_draw_line(fb, bx,      by - 12, bx,      by - 16, bulb_col);
        pk_pfd_draw_line(fb, bx - 12, by,      bx - 16, by,      bulb_col);
        pk_pfd_draw_line(fb, bx + 12, by,      bx + 16, by,      bulb_col);
        pk_pfd_draw_line(fb, bx - 9,  by - 9,  bx - 12, by - 12, bulb_col);
        pk_pfd_draw_line(fb, bx + 9,  by - 9,  bx + 12, by - 12, bulb_col);
    }
}
#endif

#if !MAP_V3_UX
static void draw_search_icon(uint16_t *fb, int cx, int cy)
{
    const uint16_t ink = pk_rgb565(225, 235, 248);
    /* 镜片中心略偏左上，给右下角的手柄让位——两者叠在正中的话，图标看着
     * 是个歪掉的圆而不是放大镜。 */
    const int ox = cx - 3, oy = cy - 3;
    const int r_out = 11, r_in = 8;
    for (int dy = -r_out; dy <= r_out; ++dy) {
        for (int dx = -r_out; dx <= r_out; ++dx) {
            const int d2 = dx * dx + dy * dy;
            if (d2 > r_out * r_out || d2 < r_in * r_in) continue;
            const int px = ox + dx, py = oy + dy;
            if (px < 0 || px >= PK_DISPLAY_W || py < 0 || py >= PK_DISPLAY_H) continue;
            fb[py * PK_DISPLAY_W + px] = ink;
        }
    }
    /* 手柄画三条平行线当作 3 px 线宽——draw_line_aa 有线宽参数，但这里是
     * 纯水平/对角的短线，三条整数线比 AA 更实，小尺寸下不糊。 */
    for (int k = -1; k <= 1; ++k)
        pk_pfd_draw_line(fb, ox + 7 + k, oy + 7, ox + 15 + k, oy + 15, ink);
}

/*
 * 「回结果列表」图标：一个左向尖角 + 三条列表横杠。
 *
 * 纯几何自绘，不用文字：任何字符都必须落在 ASCII 0x20–0x7F 内（屏上的 CJK
 * 字形是 i18n catalog 驱动的子集，加一句中文要改 catalog 再重跑字库生成器），
 * 而 "BACK"/"LIST" 这类英文缩写在 56 px 的圆盘里摆不下，摆得下也要先读再想。
 * 尖角 + 横杠是两个通用符号的叠加：「往回」+「一份列表」，扫一眼就知道点了
 * 会回到刚才那张单子。也不用图标字体——pfd_icon_font 里没有这个形状，为一个
 * 26×16 的图形重跑一次字库生成器不划算（同 draw_search_icon 的取舍）。
 */
static void draw_sheet_back_icon(uint16_t *fb, int cx, int cy)
{
    const uint16_t ink = pk_rgb565(225, 235, 248);

    /* 尖角：apex 在左，两条 8 px 的斜边。三条平行线当 3 px 线宽，同
     * draw_search_icon 的手柄——短斜线上整数线比 AA 更实，小尺寸不糊。 */
    const int ax = cx - 15, ay = cy;
    for (int k = -1; k <= 1; ++k) {
        pk_pfd_draw_line(fb, ax, ay + k, ax + 8, ay - 8 + k, ink);
        pk_pfd_draw_line(fb, ax, ay + k, ax + 8, ay + 8 + k, ink);
    }

    /* 列表横杠：三条 15 px 宽、3 px 高、间距 6 —— 总高 15，与尖角的 16 齐平，
     * 两者在竖直方向对得上，看着才像一个整体而不是两个图标挤在一起。 */
    for (int i = 0; i < 3; ++i) {
        const int y0 = cy - 7 + i * 6;
        pk_pfd_fill_rect(fb, cx - 1, y0, cx + 14, y0 + 3, ink);
    }
}
#endif /* !MAP_V3_UX */

/* 搜索结果 PIN：泪滴形（圆头 + 尖脚落地）+ 白描边 + 代码标签。
 * 尖脚**正好落在目标经纬度上**，圆头在它上方——地图上的点位符号必须让人
 * 一眼知道"指的是哪个像素"，画成居中的圆就得靠猜。 */
static void draw_search_pin(uint16_t *fb, int sx, int sy, const char *label)
{
    const uint16_t body = pk_rgb565(255, 176,   0);   /* 琥珀：地图上没有第二处用它画符号 */
    const uint16_t edge = pk_rgb565(255, 255, 255);
    const uint16_t hole = pk_rgb565( 20,  16,   6);

    const int r = 11;                 /* 圆头半径 */
    const int cy = sy - 26;           /* 圆心离地 26 px，尖脚落在 (sx, sy) */

    /* 尖脚：从圆头下沿收到落点的实心三角。 */
    pk_pfd_draw_triangle(fb, sx - 7, cy + 6, sx + 7, cy + 6, sx, sy, edge);
    pk_pfd_draw_triangle(fb, sx - 5, cy + 5, sx + 5, cy + 5, sx, sy - 2, body);

    for (int dy = -r - 2; dy <= r + 2; ++dy) {
        for (int dx = -r - 2; dx <= r + 2; ++dx) {
            const int d2 = dx * dx + dy * dy;
            if (d2 > (r + 2) * (r + 2)) continue;
            const int px = sx + dx, py = cy + dy;
            if (px < 0 || px >= PK_DISPLAY_W || py < MAP_TOP || py >= PK_DISPLAY_H)
                continue;
            fb[py * PK_DISPLAY_W + px] =
                (d2 > r * r) ? edge : (d2 <= 4 * 4 ? hole : body);
        }
    }

    /* 代码标签压在 PIN 上方，带暗底衬——底图颜色不可控，不衬底就会有
     * 「白字压在雪地瓦片上」的读不出来（署名条踩过同一个坑）。 */
    if (label != NULL && label[0] != '\0') {
        const int lw = pk_aa_text_width(label, PK_AA_S);
        int lx = sx - lw / 2, ly = cy - r - 4 - PK_AA_S_H;
        if (lx < 2) lx = 2;
        if (lx + lw > PK_DISPLAY_W - 2) lx = PK_DISPLAY_W - 2 - lw;
        if (ly < MAP_TOP + 2) ly = MAP_TOP + 2;
        pk_pfd_darken_rect(fb, lx - 5, ly - 2, lx + lw + 5, ly + PK_AA_S_H + 2, 170);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, lx, ly, label, body, PK_AA_S);
    }
}

#if !MAP_V3_UX
static bool hit_btn(int x, int y, int bx, int by)
{
    const int r = BTN_D / 2 + BTN_HIT_PAD;
    const int dx = x - (bx + BTN_D / 2);
    const int dy = y - (by + BTN_D / 2);
    return dx * dx + dy * dy <= r * r;
}
#endif /* !MAP_V3_UX */

/* ── 缺瓦片占位：主题底色、网格与 z/x/y ── */
static void draw_missing_tile(uint16_t *fb, int x0, int y0, uint8_t z, uint32_t tx, uint32_t ty,
                              uint16_t col_bg, bool day)
{
    const uint16_t col_grid = day ? pk_rgb565(180, 188, 190) : pk_rgb565(40, 46, 56);
    const uint16_t col_text = day ? pk_rgb565(66, 82, 90) : pk_rgb565(90, 98, 110);
    int x1 = x0 + TILE_PX, y1 = y0 + TILE_PX;
    if (x0 < 0) x0 = 0;
    if (y0 < MAP_TOP) y0 = MAP_TOP;
    if (x1 > PK_DISPLAY_W) x1 = PK_DISPLAY_W;
    if (y1 > PK_DISPLAY_H) y1 = PK_DISPLAY_H;
    if (x0 >= x1 || y0 >= y1) return;
    pk_pfd_fill_rect(fb, x0, y0, x1, y1, col_bg);
    for (int gx = x0; gx < x1; gx += 32) pk_pfd_draw_line(fb, gx, y0, gx, y1 - 1, col_grid);
    for (int gy = y0; gy < y1; gy += 32) pk_pfd_draw_line(fb, x0, gy, x1 - 1, gy, col_grid);
    /* z 最大 12(<100)、x/y 在本项目 zoom 范围内最多 4 位十进制，40 字节绰绰
     * 有余——固定宽度上限让 gcc 的 -Wformat-truncation 静态分析满意
     * （它按 uint32_t 的理论最大 10 位数估算，24 字节会被判定"可能截断"）。 */
    char buf[40];
    snprintf(buf, sizeof(buf), "%u/%lu/%lu", (unsigned)z, (unsigned long)tx, (unsigned long)ty);
    if (x1 - x0 > 60 && y1 - y0 > 16)
        pk_font_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, x0 + 4, y0 + 4, buf,
                    col_text, 1);
}

/* ── 整页错误态：无 SD / 无 maps 目录 / 无有效包（同一症状，HINT 分因）── */
static void draw_no_data_state(uint16_t *fb, bool sd_mounted)
{
    const uint16_t col_bg    = pk_rgb565(7, 10, 16);
    const uint16_t col_amber = pk_rgb565(255, 176, 0);
    const uint16_t col_hint  = pk_rgb565(170, 182, 200);

    pk_pfd_fill_rect(fb, 0, MAP_TOP, PK_DISPLAY_W, PK_DISPLAY_H, col_bg);

    const char *title = pk_i18n_text(PK_TR_MAP_NO_DATA_TITLE);
    const char *hint  = pk_i18n_text(sd_mounted ? PK_TR_MAP_HINT_NO_PACK
                                                : PK_TR_MAP_HINT_NO_CARD);
    const int tw = pk_aa_text_width(title, PK_AA_L);
    const int hw = pk_aa_text_width(hint, PK_AA_S);
    const int cy = MAP_TOP + (PK_DISPLAY_H - MAP_TOP) / 2;

    pk_pfd_darken_rect(fb, PK_DISPLAY_W / 2 - (tw > hw ? tw : hw) / 2 - 16,
                       cy - PK_AA_L_H / 2 - 8,
                       PK_DISPLAY_W / 2 + (tw > hw ? tw : hw) / 2 + 16,
                       cy + PK_AA_L_H / 2 + PK_AA_S_H + 16, 190);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, PK_DISPLAY_W / 2 - tw / 2,
              cy - PK_AA_L_H / 2, title, col_amber, PK_AA_L);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, PK_DISPLAY_W / 2 - hw / 2,
              cy + PK_AA_L_H / 2 + 8, hint, col_hint, PK_AA_S);
}

#if !MAP_V3_UX
/* 指北标识：一个小箭头 + "N"，箭头方向 = 真北当前的屏幕方位（north-up 时
 * map_rot_deg 恒 0，箭头恒指屏幕正上方；heading-up 时随 map_rot_deg 反向
 * 摆动）。north-up/heading-up 只用这一个 widget 就都覆盖了——箭头动不动本身
 * 就在说"地图有没有转"，比另外加一行 "HDG UP" 文案更直观，也不用碰 i18n：
 * "N" 是纯 ASCII，PK_AA 子集字库本来就有，不需要走 i18n_catalog 三件套。
 * 画在铬层（draw_chrome 最后调用，叠在所有地理内容之上），坐标固定、不旋转
 * ——它标的是"北在哪"，自己转了就失去意义了。 */
static void draw_north_ind(uint16_t *fb, int cx, int cy, float map_rot_deg)
{
    /* Compact dark circular badge so the North arrow & "N" stay razor-sharp on
     * both bright Day and dark Night maps, and signal that it is tappable. */
    const uint16_t bg_face = pk_rgb565(22, 30, 42);
    const uint16_t bg_edge = pk_rgb565(120, 145, 175);
    const int br = 22;
    for (int dy = -br; dy <= br; ++dy) {
        for (int dx = -br; dx <= br; ++dx) {
            const int d2 = dx * dx + dy * dy;
            if (d2 > br * br) continue;
            const int px = cx + dx, py = cy + dy;
            if (px < 0 || px >= PK_DISPLAY_W || py < MAP_TOP || py >= PK_DISPLAY_H) continue;
            fb[py * PK_DISPLAY_W + px] = (d2 >= (br - 1) * (br - 1)) ? bg_edge : bg_face;
        }
    }

    const uint16_t col = pk_rgb565(255, 200, 90);
    /* 真北的屏幕方位 = 真北在世界坐标系里的方位(0°) − map_rot_deg，与
     * pk_aero_layer.c 罗盘玫瑰/管制机场 tick 的推导是同一条公式。 */
    const float ang = -map_rot_deg * (float)M_PI / 180.0f;
    const float dx = sinf(ang), dy = -cosf(ang);
    const int r_tip = 7, r_tail = 3, half_w = 4;
    const int tipx  = cx + (int)lroundf(dx * r_tip),  tipy  = cy + (int)lroundf(dy * r_tip);
    const int tailx = cx - (int)lroundf(dx * r_tail), taily = cy - (int)lroundf(dy * r_tail);
    const int wx = (int)lroundf(-dy * half_w), wy = (int)lroundf(dx * half_w);
    pk_pfd_draw_triangle(fb, tipx, tipy, tailx + wx, taily + wy, tailx - wx, taily - wy, col);

    /* "N" 标在箭尖再往外一点，字形本身不跟着转（转了就读不出来）。 */
    const int lx = cx + (int)lroundf(dx * (r_tip + 8));
    const int ly = cy + (int)lroundf(dy * (r_tip + 8));
    const int lw = pk_aa_text_width("N", PK_AA_XS);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, lx - lw / 2, ly - PK_AA_XS_H / 2,
              "N", col, PK_AA_XS);
}
#else
/* ── V5 APP V3.0 Map UX State, Host Callbacks & HUD ────────────── */
static bool    s_show_adsb      = true;
static bool    s_show_trail     = true;
static bool    s_layer_pop_open = false;
static bool    s_sheet_host_init = false;
static double  s_last_ref_lat   = MAP_DEFAULT_CENTER_LAT;
static double  s_last_ref_lon   = MAP_DEFAULT_CENTER_LON;
static bool    s_last_own_hdg_valid = false;

static char    s_map_toast_msg[48];
static bool    s_map_toast_err  = false;
static int64_t s_map_toast_until_us = 0;

/* Deferred focus applied once live s_map_rot_deg is resolved on the next render,
 * so cross-page jumps (e.g. Radar -> Map with right sheet open) land dead-center
 * in the visible left 420 px map half even in Heading-Up mode. */
static bool    s_pf_valid     = false;
static double  s_pf_lat       = 0.0;
static double  s_pf_lon       = 0.0;
static int     s_pf_min_zoom  = 11;
static bool    s_pf_side_open = true;

static void v3_focus_target(double lat, double lon, int min_zoom, bool side_open)
{
    if (min_zoom > MAP_ZOOM_MAX) min_zoom = MAP_ZOOM_MAX;
    if ((int)s_zoom < min_zoom) s_zoom = (uint8_t)min_zoom;
    s_follow = false;
    if (side_open) {
        /* Keep MCX=400 unchanged so tiles/aero/ownship stay aligned; shift
         * world center +190 px along screen-right so the target lands squarely
         * in the center (x=210) of the visible left 420 px map half. */
        const double rad = (double)s_map_rot_deg * M_PI / 180.0;
        const double cos_r = cos(rad), sin_r = sin(rad);
        double twx, twy;
        lonlat_to_world(lon, lat, s_zoom, &twx, &twy);
        const double cwx = twx + 190.0 * cos_r;
        const double cwy = twy + 190.0 * sin_r;
        world_to_lonlat(cwx, cwy, s_zoom, &s_center_lon, &s_center_lat);
    } else {
        s_center_lat = lat;
        s_center_lon = lon;
    }
    pk_tile_loader_bump_view();
    pk_aero_layer_notify_view(s_center_lat, s_center_lon, s_zoom);
}

static void v3_show_toast(const char *msg, bool is_error)
{
    snprintf(s_map_toast_msg, sizeof(s_map_toast_msg), "%s", msg ? msg : "");
    s_map_toast_err = is_error;
    s_map_toast_until_us = esp_timer_get_time() + 2400000LL;
}

static void v3_ensure_host(void)
{
    if (s_sheet_host_init) return;
    static const pk_map_sheet_host_t kHost = {
        .focus_target = v3_focus_target,
        .show_toast   = v3_show_toast,
    };
    pk_map_sheet_set_host(&kHost);
    s_sheet_host_init = true;
}

typedef struct {
    int right_x;
    /* Top-left Compass + HDG + Orient Mode Pill */
    int cmp_x0, cmp_y0, cmp_x1, cmp_y1;
    /* Top-right Search Pill & Zoom Badge */
    int srch_x0, srch_y0, srch_x1, srch_y1;
    int zoom_x0, zoom_y0, zoom_x1, zoom_y1;
    /* Right Dock: Capsule 1 (Lamp / Layers), Capsule 2 (+ / -) */
    int dock_x0, dock_x1;
    int cap1_y0, cap1_mid, cap1_y1;
    int cap2_y0, cap2_mid, cap2_y1;
    /* Floating Layer Popover */
    int pop_x0, pop_y0, pop_x1, pop_y1;
    int pop_close_x0, pop_close_y0, pop_close_x1, pop_close_y1;
    /* Bottom-left Recenter & Resume Target Pills */
    bool has_rc;
    int rc_x0, rc_y0, rc_x1, rc_y1;
    bool has_res;
    char res_lbl[36];
    int res_x0, res_y0, res_x1, res_y1;
} v3_hud_geom_t;

static void v3_compute_hud_geom(v3_hud_geom_t *g, bool own_hdg_valid)
{
    memset(g, 0, sizeof(*g));
    const int sheet_x = pk_map_sheet_left_x();
    g->right_x = sheet_x - 10;

    /* Top-left Compass Pill */
    g->cmp_x0 = 10;
    g->cmp_y0 = MAP_TOP + 10;
    g->cmp_y1 = g->cmp_y0 + 38;
    const bool zh = (pk_i18n_get_lang() == PK_LANG_ZH);
    const bool hdg_up = (pk_map_orient_get() == PK_MAP_HEADING_UP);
    const char *mlbl = hdg_up
        ? (zh ? pk_i18n_text(PK_TR_MAP_ORIENT_HDG_UP) : "HDG")
        : (zh ? pk_i18n_text(PK_TR_MAP_ORIENT_NORTH_UP) : "N-UP");
    char cbuf[32];
    if (own_hdg_valid) snprintf(cbuf, sizeof(cbuf), "HDG 360 %s", mlbl);
    else               snprintf(cbuf, sizeof(cbuf), "%s", mlbl);
    int cw = 46 + pk_aa_text_width(cbuf, PK_AA_S) + 14;
    if (cw < 104) cw = 104;
    if (cw > 218) cw = 218;
    g->cmp_x1 = g->cmp_x0 + cw;

    /* Top-right Zoom & Search Pills */
    g->zoom_x1 = g->right_x;
    g->zoom_x0 = g->zoom_x1 - 48;
    g->zoom_y0 = MAP_TOP + 10;
    g->zoom_y1 = g->zoom_y0 + 36;

    g->srch_x1 = g->zoom_x0 - 8;
    g->srch_x0 = g->srch_x1 - 88;
    g->srch_y0 = MAP_TOP + 10;
    g->srch_y1 = g->srch_y0 + 36;

    /* Right Dock Capsules (46x88 each) */
    g->dock_x1 = g->right_x;
    g->dock_x0 = g->dock_x1 - 46;
    g->cap2_y1 = FOOTER_Y0 - 12;
    g->cap2_y0 = g->cap2_y1 - 88;
    g->cap2_mid = g->cap2_y0 + 44;

    g->cap1_y1 = g->cap2_y0 - 10;
    g->cap1_y0 = g->cap1_y1 - 88;
    g->cap1_mid = g->cap1_y0 + 44;

    /* Floating Layer Popover (234x148) */
    const int pop_w = 234, pop_h = 148;
    g->pop_x1 = g->dock_x0 - 10;
    g->pop_x0 = g->pop_x1 - pop_w;
    if (g->pop_x0 < 10) {
        g->pop_x0 = 10;
        g->pop_x1 = g->pop_x0 + pop_w;
    }
    g->pop_y0 = g->cap1_y0 - 10;
    g->pop_y1 = g->pop_y0 + pop_h;
    g->pop_close_x1 = g->pop_x1 - 6;
    g->pop_close_x0 = g->pop_close_x1 - 28;
    g->pop_close_y0 = g->pop_y0 + 4;
    g->pop_close_y1 = g->pop_y0 + 30;

    /* Bottom-left Contextual Pills */
    int bx = 10;
    const int by1 = FOOTER_Y0 - 10;
    const int by0 = by1 - 36;
    if (!s_follow) {
        const char *rcl = pk_i18n_text(PK_TR_MAP_RECENTER);
        const int rw = pk_aa_text_width(rcl, PK_AA_S) + 26;
        g->has_rc = true;
        g->rc_x0 = bx;
        g->rc_y0 = by0;
        g->rc_x1 = bx + rw;
        g->rc_y1 = by1;
        bx = g->rc_x1 + 8;
    }
    if (pk_map_sheet_has_resume(g->res_lbl, sizeof(g->res_lbl))) {
        int rw = pk_aa_text_width(g->res_lbl, PK_AA_S) + 24 + 32; /* label + right 'X' segment */
        if (bx + rw > g->dock_x0 - 10) rw = g->dock_x0 - 10 - bx;
        if (rw >= 96) {
            g->has_res = true;
            g->res_x0 = bx;
            g->res_y0 = by0;
            g->res_x1 = bx + rw;
            g->res_y1 = by1;
        }
    }
}

static void v3_pop_chip_rect(const v3_hud_geom_t *g, int idx,
                             int *x0, int *y0, int *x1, int *y1)
{
    const int col = idx % 3;
    const int row = idx / 3;
    const int cw = 68, ch = 46, gap = 7;
    const int cx0 = g->pop_x0 + 8 + col * (cw + gap);
    const int cy0 = g->pop_y0 + 36 + row * (ch + gap);
    *x0 = cx0; *y0 = cy0; *x1 = cx0 + cw; *y1 = cy0 + ch;
}

static bool v3_in_rect(int x, int y, int x0, int y0, int x1, int y1)
{
    return x >= x0 && x < x1 && y >= y0 && y < y1;
}

static void draw_mini_search_icon(uint16_t *fb, int cx, int cy, uint16_t ink)
{
    const int ox = cx - 2, oy = cy - 2;
    const int r_out = 6, r_in = 4;
    for (int dy = -r_out; dy <= r_out; ++dy) {
        for (int dx = -r_out; dx <= r_out; ++dx) {
            const int d2 = dx * dx + dy * dy;
            if (d2 > r_out * r_out || d2 < r_in * r_in) continue;
            const int px = ox + dx, py = oy + dy;
            if (px >= 0 && px < PK_DISPLAY_W && py >= MAP_TOP && py < PK_DISPLAY_H)
                fb[py * PK_DISPLAY_W + px] = ink;
        }
    }
    pk_pfd_draw_line(fb, ox + 4, oy + 4, ox + 9, oy + 9, ink);
    pk_pfd_draw_line(fb, ox + 5, oy + 4, ox + 10, oy + 9, ink);
}

static void draw_layers_icon(uint16_t *fb, int cx, int cy, uint16_t ink)
{
    /* Top diamond */
    const int ty = cy - 5;
    pk_pfd_draw_line(fb, cx, ty - 5, cx + 10, ty, ink);
    pk_pfd_draw_line(fb, cx + 10, ty, cx, ty + 5, ink);
    pk_pfd_draw_line(fb, cx, ty + 5, cx - 10, ty, ink);
    pk_pfd_draw_line(fb, cx - 10, ty, cx, ty - 5, ink);
    /* Middle chevron */
    const int my = cy + 1;
    pk_pfd_draw_line(fb, cx - 10, my, cx, my + 5, ink);
    pk_pfd_draw_line(fb, cx + 10, my, cx, my + 5, ink);
    /* Bottom chevron */
    const int by = cy + 6;
    pk_pfd_draw_line(fb, cx - 10, by, cx, by + 5, ink);
    pk_pfd_draw_line(fb, cx + 10, by, cx, by + 5, ink);
}

/* ── V5 APP V3.0 Per-Aircraft ADS-B Trails (PSRAM ring buffers) ───── */
#define AC_TRAIL_SLOTS    AIRCRAFT_TABLE_CAPACITY
#define AC_TRAIL_MAX_PTS  48
#define AC_TRAIL_STALE_US (240LL * 1000000LL)

typedef struct {
    int32_t lat_e7;
    int32_t lon_e7;
} ac_trail_pt_t;

typedef struct {
    uint32_t      icao;
    int64_t       last_seen_us;
    int64_t       last_push_us;
    uint16_t      head;
    uint16_t      count;
    ac_trail_pt_t pts[AC_TRAIL_MAX_PTS];
} ac_trail_slot_t;

static EXT_RAM_BSS_ATTR ac_trail_slot_t s_ac_trails[AC_TRAIL_SLOTS];

static void v3_observe_ac_trails(const aircraft_t *ac_list, size_t n,
                                 bool own_valid, uint32_t own_icao,
                                 int64_t now_us)
{
    for (size_t i = 0; i < n; ++i) {
        const aircraft_t *a = &ac_list[i];
        if (!a->have_position || a->icao24 == 0) continue;
        if (own_valid && own_icao != 0 && a->icao24 == own_icao) continue;

        int slot = -1, free_slot = -1, lru_slot = 0;
        int64_t lru_us = INT64_MAX;
        for (int s = 0; s < AC_TRAIL_SLOTS; ++s) {
            if (s_ac_trails[s].icao == a->icao24) { slot = s; break; }
            if (free_slot < 0 && (s_ac_trails[s].icao == 0 ||
                                  (now_us - s_ac_trails[s].last_seen_us) > AC_TRAIL_STALE_US)) {
                free_slot = s;
            }
            if (s_ac_trails[s].last_seen_us < lru_us) {
                lru_us = s_ac_trails[s].last_seen_us;
                lru_slot = s;
            }
        }
        if (slot < 0) {
            slot = (free_slot >= 0) ? free_slot : lru_slot;
            memset(&s_ac_trails[slot], 0, sizeof(s_ac_trails[slot]));
            s_ac_trails[slot].icao = a->icao24;
        }
        ac_trail_slot_t *t = &s_ac_trails[slot];
        t->last_seen_us = now_us;

        const int32_t lat_e7 = (int32_t)lround(a->lat * 1e7);
        const int32_t lon_e7 = (int32_t)lround(a->lon * 1e7);
        bool should_push = (t->count == 0);
        if (!should_push) {
            const uint16_t last_idx = (uint16_t)((t->head + t->count - 1) % AC_TRAIL_MAX_PTS);
            const int32_t dlat = abs(lat_e7 - t->pts[last_idx].lat_e7);
            const int32_t dlon = abs(lon_e7 - t->pts[last_idx].lon_e7);
            if (dlat > 5000000 || dlon > 5000000) {
                /* Reject impossible >0.5 deg CPR glitch jump by resetting slot. */
                t->head = 0;
                t->count = 0;
                should_push = true;
            } else if ((dlat + dlon) >= 2500 &&
                       ((now_us - t->last_push_us) >= 1200000LL || (dlat + dlon) >= 12000)) {
                should_push = true;
            }
        }
        if (should_push) {
            uint16_t dst;
            if (t->count < AC_TRAIL_MAX_PTS) {
                dst = (uint16_t)((t->head + t->count) % AC_TRAIL_MAX_PTS);
                t->count++;
            } else {
                dst = t->head;
                t->head = (uint16_t)((t->head + 1) % AC_TRAIL_MAX_PTS);
            }
            t->pts[dst].lat_e7 = lat_e7;
            t->pts[dst].lon_e7 = lon_e7;
            t->last_push_us = now_us;
        }
    }
}

static void v3_draw_line_clipped(uint16_t *fb, int x0, int y0, int x1, int y1,
                                 int clip_r, uint16_t col, int radius)
{
    if ((x0 < -4 && x1 < -4) || (x0 >= clip_r + 4 && x1 >= clip_r + 4)) return;
    if ((y0 < MAP_TOP - 4 && y1 < MAP_TOP - 4) ||
        (y0 >= FOOTER_Y0 + 4 && y1 >= FOOTER_Y0 + 4)) return;
    /* Keep drawing clipped safely to map viewport [0..clip_r, MAP_TOP..FOOTER_Y0]. */
    const int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
    const int dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    int x = x0, y = y0;
    for (;;) {
        for (int oy = -radius; oy <= radius; ++oy) {
            const int py = y + oy;
            if (py < MAP_TOP || py >= FOOTER_Y0) continue;
            uint16_t *row = &fb[(size_t)py * PK_DISPLAY_W];
            for (int ox = -radius; ox <= radius; ++ox) {
                if (radius >= 2 && (ox * ox + oy * oy) > radius * radius) continue;
                const int px = x + ox;
                if (px >= 0 && px < clip_r) row[px] = col;
            }
        }
        if (x == x1 && y == y1) break;
        const int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x += sx; }
        if (e2 <= dx) { err += dx; y += sy; }
    }
}

static void v3_draw_one_ac_trail(uint16_t *fb, const ac_trail_slot_t *t,
                                 const aircraft_t *live_ac,
                                 double cwx, double cwy, double cos_r, double sin_r,
                                 int clip_r, bool selected, bool day)
{
    if (t->count == 0) return;
    /* Exact APP V3.0 _TrafficTrails palette (receiver_map_layer.dart). */
    const uint16_t col_halo = day ? pk_rgb565(0xF8, 0xF6, 0xE8)
                                  : pk_rgb565(0x1B, 0x2A, 0x31);
    const uint16_t col_line = selected
        ? (day ? pk_rgb565(0x9F, 0x36, 0x7C) : pk_rgb565(0xFF, 0xAB, 0xEF))
        : (day ? pk_rgb565(0x71, 0x3D, 0x10) : pk_rgb565(0xFF, 0xD0, 0x84));

    int16_t px[AC_TRAIL_MAX_PTS + 1];
    int16_t py[AC_TRAIL_MAX_PTS + 1];
    int np = 0;
    for (uint16_t i = 0; i < t->count; ++i) {
        const ac_trail_pt_t *p = &t->pts[(t->head + i) % AC_TRAIL_MAX_PTS];
        double wx, wy;
        int sx, sy;
        lonlat_to_world((double)p->lon_e7 / 1e7, (double)p->lat_e7 / 1e7, s_zoom, &wx, &wy);
        world_to_screen_rot(wx, wy, cwx, cwy, cos_r, sin_r, &sx, &sy);
        if (np > 0 && abs(sx - px[np - 1]) + abs(sy - py[np - 1]) < 2) continue;
        px[np] = (int16_t)sx;
        py[np] = (int16_t)sy;
        np++;
    }
    if (live_ac && live_ac->have_position) {
        double wx, wy;
        int sx, sy;
        lonlat_to_world(live_ac->lon, live_ac->lat, s_zoom, &wx, &wy);
        world_to_screen_rot(wx, wy, cwx, cwy, cos_r, sin_r, &sx, &sy);
        if (np == 0 || (abs(sx - px[np - 1]) + abs(sy - py[np - 1])) >= 1) {
            px[np] = (int16_t)sx;
            py[np] = (int16_t)sy;
            np++;
        }
    }
    if (np < 2) return;

    if (selected) {
        /* Thick solid magenta highlight with contrasting halo. */
        for (int i = 1; i < np; ++i) {
            const int ddx = px[i] - px[i - 1], ddy = py[i] - py[i - 1];
            if (ddx * ddx + ddy * ddy > 640000) continue;
            v3_draw_line_clipped(fb, px[i - 1], py[i - 1], px[i], py[i], clip_r, col_halo, 2);
        }
        for (int i = 1; i < np; ++i) {
            const int ddx = px[i] - px[i - 1], ddy = py[i] - py[i - 1];
            if (ddx * ddx + ddy * ddy > 640000) continue;
            v3_draw_line_clipped(fb, px[i - 1], py[i - 1], px[i], py[i], clip_r, col_line, 1);
        }
    } else {
        /* Crisp dashed/segmented trail with contrasting halo. */
        for (int i = 1; i < np; ++i) {
            const int ddx = px[i] - px[i - 1], ddy = py[i] - py[i - 1];
            if (ddx * ddx + ddy * ddy > 640000) continue;
            v3_draw_line_clipped(fb, px[i - 1], py[i - 1], px[i], py[i], clip_r, col_halo, 1);
        }
        for (int i = 1; i < np; ++i) {
            const int ddx = px[i] - px[i - 1], ddy = py[i] - py[i - 1];
            if (ddx * ddx + ddy * ddy > 640000) continue;
            v3_draw_line_clipped(fb, px[i - 1], py[i - 1], px[i], py[i], clip_r, col_line, 0);
        }
    }
}

static void v3_draw_ac_trails(uint16_t *fb, const aircraft_t *ac_list, size_t n_ac,
                              double cwx, double cwy, double cos_r, double sin_r,
                              uint32_t sel_icao, bool day)
{
    const int clip_r = pk_map_sheet_left_x();
    const ac_trail_slot_t *sel_slot = NULL;
    const aircraft_t *sel_live = NULL;

    for (size_t i = 0; i < n_ac; ++i) {
        const aircraft_t *a = &ac_list[i];
        if (!a->have_position || a->icao24 == 0) continue;
        for (int s = 0; s < AC_TRAIL_SLOTS; ++s) {
            if (s_ac_trails[s].icao != a->icao24) continue;
            if (a->icao24 == sel_icao) {
                sel_slot = &s_ac_trails[s];
                sel_live = a;
            } else if (s_show_trail) {
                v3_draw_one_ac_trail(fb, &s_ac_trails[s], a, cwx, cwy, cos_r, sin_r,
                                     clip_r, false, day);
            }
            break;
        }
    }
    /* Always render selected aircraft trail on top (even if general trails toggle is off). */
    if (sel_slot) {
        v3_draw_one_ac_trail(fb, sel_slot, sel_live, cwx, cwy, cos_r, sin_r,
                             clip_r, true, day);
    }
}

/* Tap-on-trail hit test (matches APP V3.0 _TrafficTrails.nearest, 14 px radius). */
static uint32_t v3_hit_ac_trail(int lx, int ly)
{
    double cwx, cwy;
    lonlat_to_world(s_center_lon, s_center_lat, s_zoom, &cwx, &cwy);
    const double rad = (double)s_map_rot_deg * M_PI / 180.0;
    const double cos_r = cos(rad), sin_r = sin(rad);
    const int64_t now_us = esp_timer_get_time();

    uint32_t best_icao = 0;
    float best_d2 = 14.0f * 14.0f;

    for (int s = 0; s < AC_TRAIL_SLOTS; ++s) {
        const ac_trail_slot_t *t = &s_ac_trails[s];
        if (t->icao == 0 || t->count < 2) continue;
        if ((now_us - t->last_seen_us) > (int64_t)AIRCRAFT_STALE_AGE_US) continue;

        int prev_sx = 0, prev_sy = 0;
        for (uint16_t i = 0; i < t->count; ++i) {
            const ac_trail_pt_t *p = &t->pts[(t->head + i) % AC_TRAIL_MAX_PTS];
            double wx, wy;
            int sx, sy;
            lonlat_to_world((double)p->lon_e7 / 1e7, (double)p->lat_e7 / 1e7, s_zoom, &wx, &wy);
            world_to_screen_rot(wx, wy, cwx, cwy, cos_r, sin_r, &sx, &sy);
            if (i > 0) {
                const float vx = (float)(sx - prev_sx);
                const float vy = (float)(sy - prev_sy);
                const float len2 = vx * vx + vy * vy;
                if (len2 > 0.5f && len2 < 640000.0f) {
                    float u = ((float)(lx - prev_sx) * vx + (float)(ly - prev_sy) * vy) / len2;
                    if (u < 0.0f) u = 0.0f;
                    if (u > 1.0f) u = 1.0f;
                    const float px = (float)prev_sx + u * vx - (float)lx;
                    const float py = (float)prev_sy + u * vy - (float)ly;
                    const float d2 = px * px + py * py;
                    if (d2 < best_d2) {
                        best_d2 = d2;
                        best_icao = t->icao;
                    }
                }
            }
            prev_sx = sx;
            prev_sy = sy;
        }
    }
    return best_icao;
}

static void draw_v3_target_highlight(uint16_t *fb,
                                     double cwx, double cwy,
                                     double cos_r, double sin_r,
                                     bool have_own, int own_sx, int own_sy,
                                     const aircraft_t *ac_list, size_t n_ac,
                                     bool day)
{
    double tlat = 0.0, tlon = 0.0;
    char tcode[16] = { 0 };
    uint32_t ticao = 0;
    if (!pk_map_sheet_selected_target(&tlat, &tlon, tcode, sizeof(tcode), &ticao))
        return;

    if (ticao != 0) {
        bool found = false;
        for (size_t i = 0; i < n_ac; ++i) {
            if (ac_list[i].icao24 == ticao && ac_list[i].have_position) {
                tlat = ac_list[i].lat;
                tlon = ac_list[i].lon;
                found = true;
                break;
            }
        }
        if (!found) return;
    }

    const int clip_r = pk_map_sheet_left_x();
    double twx, twy;
    lonlat_to_world(tlon, tlat, s_zoom, &twx, &twy);
    int sx, sy;
    world_to_screen_rot(twx, twy, cwx, cwy, cos_r, sin_r, &sx, &sy);

    /* Magenta for selected ADS-B aircraft (matches APP V3.0 trail highlight);
     * Amber for selected airport / navaid. */
    const uint16_t col_ring = (ticao != 0)
        ? (day ? pk_rgb565(0x9F, 0x36, 0x7C) : pk_rgb565(0xFF, 0xAB, 0xEF))
        : pk_rgb565(255, 192, 48);
    const uint16_t col_halo = (ticao != 0)
        ? (day ? pk_rgb565(0xF8, 0xF6, 0xE8) : pk_rgb565(255, 224, 250))
        : pk_rgb565(255, 232, 160);

    /* Dashed bearing line from ownship to selected target. */
    if (have_own && (own_sx != sx || own_sy != sy)) {
        const float dx = (float)(sx - own_sx);
        const float dy = (float)(sy - own_sy);
        const float len = sqrtf(dx * dx + dy * dy);
        if (len > 20.0f && len < 2400.0f) {
            const float step = 12.0f;
            for (float d = 14.0f; d < len - 18.0f; d += step) {
                const float d2 = (d + 6.0f < len - 16.0f) ? (d + 6.0f) : (len - 16.0f);
                const int x0 = own_sx + (int)lroundf(dx * (d / len));
                const int y0 = own_sy + (int)lroundf(dy * (d / len));
                const int x1 = own_sx + (int)lroundf(dx * (d2 / len));
                const int y1 = own_sy + (int)lroundf(dy * (d2 / len));
                if (x0 >= 0 && x0 < clip_r && x1 >= 0 && x1 < clip_r &&
                    y0 >= MAP_TOP && y0 < FOOTER_Y0 && y1 >= MAP_TOP && y1 < FOOTER_Y0) {
                    pk_pfd_draw_line(fb, x0, y0, x1, y1, col_ring);
                }
            }
        }
    }

    if (sx < -24 || sx >= clip_r + 24 || sy < MAP_TOP - 24 || sy >= FOOTER_Y0 + 24)
        return;

    /* Concentric highlight ring around target. */
    for (int dy = -20; dy <= 20; ++dy) {
        for (int dx = -20; dx <= 20; ++dx) {
            const int d2 = dx * dx + dy * dy;
            const bool outer = (d2 >= 18 * 18 && d2 <= 20 * 20);
            const bool inner = (d2 >= 13 * 13 && d2 <= 15 * 15);
            if (!outer && !inner) continue;
            const int px = sx + dx, py = sy + dy;
            if (px < 0 || px >= clip_r || py < MAP_TOP || py >= FOOTER_Y0) continue;
            fb[py * PK_DISPLAY_W + px] = inner ? col_halo : col_ring;
        }
    }

    if (tcode[0]) {
        const int lw = pk_aa_text_width(tcode, PK_AA_S);
        int lx = sx - lw / 2;
        int ly = sy - 24 - PK_AA_S_H - 4;
        if (lx < 6) lx = 6;
        if (lx + lw > clip_r - 8) lx = clip_r - 8 - lw;
        if (ly < MAP_TOP + 6) ly = sy + 24;
        if (lx >= 4 && lx + lw < clip_r - 2 && ly >= MAP_TOP + 2 && ly + PK_AA_S_H < FOOTER_Y0 - 2) {
            pk_pfd_fill_round_rect(fb, lx - 6, ly - 2, lx + lw + 6, ly + PK_AA_S_H + 2, 5,
                                   day ? pk_rgb565(250, 248, 245) : pk_rgb565(20, 26, 36));
            pk_gfx_draw_round_rect_border(fb, lx - 6, ly - 2, lx + lw + 6, ly + PK_AA_S_H + 2, 5, 1,
                                          col_ring);
            pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, lx, ly, tcode, col_ring, PK_AA_S);
        }
    }
}

static void draw_v3_toast(uint16_t *fb, int64_t now_us)
{
    if (now_us >= s_map_toast_until_us || !s_map_toast_msg[0]) return;
    const int tw = pk_aa_text_width(s_map_toast_msg, PK_AA_S);
    const int pw = tw + 28;
    const int px0 = (PK_DISPLAY_W - pw) / 2;
    const int px1 = px0 + pw;
    const int py0 = MAP_TOP + 10;
    const int py1 = py0 + 34;
    const uint16_t bg  = pk_rgb565(18, 28, 40);
    const uint16_t bdr = s_map_toast_err ? pk_rgb565(255, 92, 92) : pk_rgb565(56, 212, 168);
    const uint16_t ink = s_map_toast_err ? pk_rgb565(255, 190, 190) : pk_rgb565(220, 252, 240);
    pk_pfd_fill_round_rect(fb, px0, py0, px1, py1, 10, bg);
    pk_gfx_draw_round_rect_border(fb, px0, py0, px1, py1, 10, 1, bdr);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, px0 + 14, py0 + (34 - PK_AA_S_H) / 2,
               s_map_toast_msg, ink, PK_AA_S);
}

static void draw_chrome_v3(uint16_t *fb, double meters_per_px, float map_rot_deg,
                           bool own_hdg_valid, float own_rot_deg)
{
    if (pk_map_sheet_is_expanded()) return;

    const bool day = pk_ui_theme_is_day();
    const uint16_t bg_pill   = day ? pk_rgb565(246, 248, 252) : pk_rgb565(19, 27, 38);
    const uint16_t bg_down   = day ? pk_rgb565(220, 232, 246) : pk_rgb565(44, 62, 86);
    const uint16_t bdr_pill  = day ? pk_rgb565(180, 196, 214) : pk_rgb565(48, 66, 90);
    const uint16_t col_div   = day ? pk_rgb565(204, 216, 230) : pk_rgb565(36, 52, 72);
    const uint16_t ink_pri   = day ? pk_rgb565(20,  34,  52)  : pk_rgb565(232, 240, 250);
    const uint16_t ink_muted = day ? pk_rgb565(88, 104, 122)  : pk_rgb565(146, 164, 188);
    const uint16_t col_acc   = day ? pk_rgb565(12, 132, 212)  : pk_rgb565(56, 189, 248);
    const uint16_t col_amber = day ? pk_rgb565(214, 132,  0)  : pk_rgb565(255, 196, 68);
    const uint16_t col_chip_on = day ? pk_rgb565(222, 240, 255) : pk_rgb565(24, 52, 78);
    const uint16_t col_chip_off = day ? pk_rgb565(236, 241, 246) : pk_rgb565(24, 34, 48);

    v3_hud_geom_t g;
    v3_compute_hud_geom(&g, own_hdg_valid);

    const bool hdg_up = (pk_map_orient_get() == PK_MAP_HEADING_UP);
    const bool zh = (pk_i18n_get_lang() == PK_LANG_ZH);

    /* 1. Top-Left Unified Compass + HDG + Orient Mode Pill */
    pk_pfd_fill_round_rect(fb, g.cmp_x0, g.cmp_y0, g.cmp_x1, g.cmp_y1, 12,
                           s_btn_down == 4 ? bg_down : bg_pill);
    pk_gfx_draw_round_rect_border(fb, g.cmp_x0, g.cmp_y0, g.cmp_x1, g.cmp_y1, 12, 1,
                                  hdg_up ? col_amber : bdr_pill);
    {
        /* Rotating mini North arrow + N */
        const int cx = g.cmp_x0 + 19, cy = (g.cmp_y0 + g.cmp_y1) / 2;
        const float ang = -map_rot_deg * (float)M_PI / 180.0f;
        const float dx = sinf(ang), dy = -cosf(ang);
        const int tipx  = cx + (int)lroundf(dx * 8.0f), tipy  = cy + (int)lroundf(dy * 8.0f);
        const int tailx = cx - (int)lroundf(dx * 4.0f), taily = cy - (int)lroundf(dy * 4.0f);
        const int wx = (int)lroundf(-dy * 4.0f), wy = (int)lroundf(dx * 4.0f);
        pk_pfd_draw_triangle(fb, tipx, tipy, tailx + wx, taily + wy, tailx - wx, taily - wy,
                             col_amber);
        pk_pfd_fill_rect(fb, g.cmp_x0 + 36, g.cmp_y0 + 7, g.cmp_x0 + 37, g.cmp_y1 - 7, col_div);

        const char *mlbl = hdg_up
            ? (zh ? pk_i18n_text(PK_TR_MAP_ORIENT_HDG_UP) : "HDG")
            : (zh ? pk_i18n_text(PK_TR_MAP_ORIENT_NORTH_UP) : "N-UP");
        char cbuf[32];
        if (own_hdg_valid) {
            int hdg_i = ((int)lroundf(own_rot_deg) % 360 + 360) % 360;
            if (hdg_i == 0) hdg_i = 360;
            snprintf(cbuf, sizeof(cbuf), "HDG %03d %s", hdg_i, mlbl);
        } else {
            snprintf(cbuf, sizeof(cbuf), "%s", mlbl);
        }
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, g.cmp_x0 + 44,
                   g.cmp_y0 + ((g.cmp_y1 - g.cmp_y0) - PK_AA_S_H) / 2,
                   cbuf, hdg_up ? col_amber : ink_pri, PK_AA_S);
    }

    /* 2. Top-Right Search Pill + Zoom Badge */
    {
        const bool srch_active = pk_map_sheet_is_open();
        pk_pfd_fill_round_rect(fb, g.srch_x0, g.srch_y0, g.srch_x1, g.srch_y1, 11,
                               s_btn_down == 3 ? bg_down : bg_pill);
        pk_gfx_draw_round_rect_border(fb, g.srch_x0, g.srch_y0, g.srch_x1, g.srch_y1, 11, 1,
                                      srch_active ? col_acc : bdr_pill);
        draw_mini_search_icon(fb, g.srch_x0 + 18, (g.srch_y0 + g.srch_y1) / 2,
                              srch_active ? col_acc : ink_pri);
        const char *slbl = zh ? "搜索" : "Find";
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, g.srch_x0 + 34,
                   g.srch_y0 + ((g.srch_y1 - g.srch_y0) - PK_AA_S_H) / 2,
                   slbl, srch_active ? col_acc : ink_pri, PK_AA_S);

        char zbuf[8];
        snprintf(zbuf, sizeof(zbuf), "Z%u", s_zoom);
        pk_pfd_fill_round_rect(fb, g.zoom_x0, g.zoom_y0, g.zoom_x1, g.zoom_y1, 11, bg_pill);
        pk_gfx_draw_round_rect_border(fb, g.zoom_x0, g.zoom_y0, g.zoom_x1, g.zoom_y1, 11, 1, bdr_pill);
        const int zw = pk_aa_text_width(zbuf, PK_AA_S);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H,
                   g.zoom_x0 + ((g.zoom_x1 - g.zoom_x0) - zw) / 2,
                   g.zoom_y0 + ((g.zoom_y1 - g.zoom_y0) - PK_AA_S_H) / 2,
                   zbuf, col_acc, PK_AA_S);
    }

    /* 3. Right Dock — Capsule 1 (Lamp + Layers) */
    pk_pfd_fill_round_rect(fb, g.dock_x0, g.cap1_y0, g.dock_x1, g.cap1_y1, 14, bg_pill);
    if (s_btn_down == 6)
        pk_pfd_fill_round_rect(fb, g.dock_x0 + 2, g.cap1_y0 + 2, g.dock_x1 - 2, g.cap1_mid - 1, 12, bg_down);
    else if (s_btn_down == 7 || s_layer_pop_open)
        pk_pfd_fill_round_rect(fb, g.dock_x0 + 2, g.cap1_mid + 1, g.dock_x1 - 2, g.cap1_y1 - 2, 12,
                               s_layer_pop_open ? col_chip_on : bg_down);
    pk_pfd_fill_rect(fb, g.dock_x0 + 8, g.cap1_mid, g.dock_x1 - 8, g.cap1_mid + 1, col_div);
    pk_gfx_draw_round_rect_border(fb, g.dock_x0, g.cap1_y0, g.dock_x1, g.cap1_y1, 14, 1,
                                  s_layer_pop_open ? col_acc : bdr_pill);
    draw_lamp_icon(fb, (g.dock_x0 + g.dock_x1) / 2, (g.cap1_y0 + g.cap1_mid) / 2,
                   !pk_tile_loader_is_night());
    draw_layers_icon(fb, (g.dock_x0 + g.dock_x1) / 2, (g.cap1_mid + g.cap1_y1) / 2,
                     s_layer_pop_open ? col_acc : ink_pri);

    /* 4. Right Dock — Capsule 2 (Zoom + / -) */
    pk_pfd_fill_round_rect(fb, g.dock_x0, g.cap2_y0, g.dock_x1, g.cap2_y1, 14, bg_pill);
    if (s_btn_down == 1)
        pk_pfd_fill_round_rect(fb, g.dock_x0 + 2, g.cap2_y0 + 2, g.dock_x1 - 2, g.cap2_mid - 1, 12, bg_down);
    else if (s_btn_down == 2)
        pk_pfd_fill_round_rect(fb, g.dock_x0 + 2, g.cap2_mid + 1, g.dock_x1 - 2, g.cap2_y1 - 2, 12, bg_down);
    pk_pfd_fill_rect(fb, g.dock_x0 + 8, g.cap2_mid, g.dock_x1 - 8, g.cap2_mid + 1, col_div);
    pk_gfx_draw_round_rect_border(fb, g.dock_x0, g.cap2_y0, g.dock_x1, g.cap2_y1, 14, 1, bdr_pill);
    {
        const int cw = pk_aa_cell_w(PK_AA_L);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H,
                   (g.dock_x0 + g.dock_x1 - cw) / 2,
                   (g.cap2_y0 + g.cap2_mid - PK_AA_L_H) / 2,
                   "+", s_zoom < MAP_ZOOM_MAX ? ink_pri : ink_muted, PK_AA_L);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H,
                   (g.dock_x0 + g.dock_x1 - cw) / 2,
                   (g.cap2_mid + g.cap2_y1 - PK_AA_L_H) / 2,
                   "-", s_zoom > MAP_ZOOM_MIN ? ink_pri : ink_muted, PK_AA_L);
    }

    /* 5. Floating Quick Layer Popover */
    if (s_layer_pop_open) {
        bool v_apt = true, v_nav = true, v_fix = true;
        pk_aero_layer_get_visible(&v_apt, &v_nav, &v_fix);
        const bool v_fps = pk_fps_overlay_get();

        pk_pfd_fill_round_rect(fb, g.pop_x0, g.pop_y0, g.pop_x1, g.pop_y1, 12, bg_pill);
        pk_gfx_draw_round_rect_border(fb, g.pop_x0, g.pop_y0, g.pop_x1, g.pop_y1, 12, 1, col_acc);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, g.pop_x0 + 12, g.pop_y0 + 8,
                   zh ? "地图显示" : "LAYERS", ink_pri, PK_AA_S);
        const int xw = pk_aa_text_width("X", PK_AA_S);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H,
                   (g.pop_close_x0 + g.pop_close_x1 - xw) / 2, g.pop_y0 + 8,
                   "X", ink_muted, PK_AA_S);
        pk_pfd_fill_rect(fb, g.pop_x0 + 8, g.pop_y0 + 30, g.pop_x1 - 8, g.pop_y0 + 31, col_div);

        const char *clbls[6] = {
            zh ? "机场"   : "APT",
            zh ? "导航台" : "NAV",
            zh ? "航路点" : "FIX",
            "ADS-B",
            zh ? "航迹"   : "TRK",
            "FPS",
        };
        const bool cvals[6] = { v_apt, v_nav, v_fix, s_show_adsb, s_show_trail, v_fps };
        for (int i = 0; i < 6; ++i) {
            int cx0, cy0, cx1, cy1;
            v3_pop_chip_rect(&g, i, &cx0, &cy0, &cx1, &cy1);
            const bool on = cvals[i];
            pk_pfd_fill_round_rect(fb, cx0, cy0, cx1, cy1, 9, on ? col_chip_on : col_chip_off);
            pk_gfx_draw_round_rect_border(fb, cx0, cy0, cx1, cy1, 9, 1, on ? col_acc : bdr_pill);
            const int tw = pk_aa_text_width(clbls[i], PK_AA_S);
            pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H,
                       cx0 + ((cx1 - cx0) - tw) / 2, cy0 + 8,
                       clbls[i], on ? col_acc : ink_muted, PK_AA_S);
            const char *st = on ? "ON" : "OFF";
            const int sw = pk_aa_text_width(st, PK_AA_XS);
            pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H,
                       cx0 + ((cx1 - cx0) - sw) / 2, cy1 - PK_AA_XS_H - 5,
                       st, on ? ink_pri : ink_muted, PK_AA_XS);
        }
    }

    /* 6. Bottom-Left Contextual Pills (Recenter + Resume Target) */
    if (g.has_rc) {
        const char *rcl = pk_i18n_text(PK_TR_MAP_RECENTER);
        pk_pfd_fill_round_rect(fb, g.rc_x0, g.rc_y0, g.rc_x1, g.rc_y1, 11,
                               s_btn_down == 0 ? bg_down : bg_pill);
        pk_gfx_draw_round_rect_border(fb, g.rc_x0, g.rc_y0, g.rc_x1, g.rc_y1, 11, 1, col_acc);
        const int rw = pk_aa_text_width(rcl, PK_AA_S);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H,
                   g.rc_x0 + ((g.rc_x1 - g.rc_x0) - rw) / 2,
                   g.rc_y0 + ((g.rc_y1 - g.rc_y0) - PK_AA_S_H) / 2,
                   rcl, col_acc, PK_AA_S);
    }
    if (g.has_res) {
        const int xdiv = g.res_x1 - 32;
        pk_pfd_fill_round_rect(fb, g.res_x0, g.res_y0, g.res_x1, g.res_y1, 11,
                               s_btn_down == 5 ? bg_down : bg_pill);
        pk_gfx_draw_round_rect_border(fb, g.res_x0, g.res_y0, g.res_x1, g.res_y1, 11, 1, col_amber);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H,
                   g.res_x0 + 12,
                   g.res_y0 + ((g.res_y1 - g.res_y0) - PK_AA_S_H) / 2,
                   g.res_lbl, col_amber, PK_AA_S);
        pk_pfd_fill_rect(fb, xdiv, g.res_y0 + 7, xdiv + 1, g.res_y1 - 7, col_div);
        const int xw = pk_aa_text_width("X", PK_AA_XS);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H,
                   xdiv + (32 - xw) / 2,
                   g.res_y0 + ((g.res_y1 - g.res_y0) - PK_AA_XS_H) / 2,
                   "X", ink_muted, PK_AA_XS);
    }

    /* 7. Bottom Scale & Attribution Footer (clipped cleanly to visible map width) */
    const int bar_w = pk_map_sheet_left_x();
    pk_pfd_darken_rect(fb, 0, FOOTER_Y0, bar_w, PK_DISPLAY_H, 170);
    const char *attr = pk_i18n_text(PK_TR_MAP_ATTRIBUTION);
    const int aw = pk_aa_text_width(attr, PK_AA_XS);
    if (bar_w - aw > 150) {
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, bar_w - 8 - aw,
                   FOOTER_Y0 + (FOOTER_H - PK_AA_XS_H) / 2, attr,
                   pk_rgb565(225, 230, 238), PK_AA_XS);
    }
    if (meters_per_px > 0.0) {
        static const double kNm[] = { 0.1, 0.2, 0.5, 1, 2, 5, 10, 20, 50, 100, 200, 500, 1000 };
        double nm = kNm[0], bar_px = 0;
        for (size_t i = 0; i < sizeof(kNm) / sizeof(kNm[0]); i++) {
            double px = kNm[i] * 1852.0 / meters_per_px;
            nm = kNm[i]; bar_px = px;
            if (px >= 50.0) break;
        }
        if (bar_px > 4 && bar_px < bar_w / 2) {
            int bx0 = 8, by = FOOTER_Y0 + FOOTER_H / 2;
            pk_pfd_fill_rect(fb, bx0, by - 1, bx0 + (int)bar_px, by + 1,
                             pk_rgb565(225, 230, 238));
            char sbuf[16];
            if (nm < 1.0) snprintf(sbuf, sizeof(sbuf), "%.1fNM", nm);
            else          snprintf(sbuf, sizeof(sbuf), "%dNM", (int)nm);
            pk_font_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, bx0 + (int)bar_px + 6,
                         by - 3, sbuf, pk_rgb565(225, 230, 238), 1);
        }
    }
}
#endif /* MAP_V3_UX */

/* ── 顶栏 / 底部铬层 ── */
static void draw_chrome(uint16_t *fb, double meters_per_px, float map_rot_deg,
                        bool own_hdg_valid, float own_rot_deg, size_t n_aircraft)
{
    (void)n_aircraft;
#if MAP_V3_UX
    draw_chrome_v3(fb, meters_per_px, map_rot_deg, own_hdg_valid, own_rot_deg);
    return;
#else
    draw_north_ind(fb, 34, MAP_TOP + 34, map_rot_deg);

    if (own_hdg_valid) {
        int hdg_i = ((int)lroundf(own_rot_deg) % 360 + 360) % 360;
        if (hdg_i == 0) hdg_i = 360;
        char hbuf[16];
        snprintf(hbuf, sizeof(hbuf), "HDG %03d", hdg_i);
        const int hw = pk_aa_text_width(hbuf, PK_AA_S);
        const int hpw = hw + 18;
        const int hx0 = 62, hx1 = hx0 + hpw;
        const int hy0 = MAP_TOP + 20, hy1 = hy0 + 28;
        const bool hdg_up = (pk_map_orient_get() == PK_MAP_HEADING_UP);
        pk_pfd_fill_round_rect(fb, hx0, hy0, hx1, hy1, 7, pk_rgb565(0x15, 0x1D, 0x28));
        pk_gfx_draw_round_rect_border(fb, hx0, hy0, hx1, hy1, 7, 1,
                                      hdg_up ? pk_rgb565(255, 200, 90)
                                             : pk_rgb565(0x2C, 0x3C, 0x52));
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, hx0 + 9, hy0 + (28 - PK_AA_S_H) / 2,
                   hbuf, hdg_up ? pk_rgb565(255, 200, 90) : pk_rgb565(225, 235, 248),
                   PK_AA_S);
    }

    /* UI v2: Global 48 px Header owns y=0..48. Place compact Zoom badge cleanly
     * inside top-right of the map viewport (clear of Global Header). */
    char zbuf[8];
    snprintf(zbuf, sizeof(zbuf), "Z%u", s_zoom);
    const int zw = pk_aa_text_width(zbuf, PK_AA_S);
    const int pw = zw + 18;
    const int px1 = PK_DISPLAY_W - 12, px0 = px1 - pw;
    const int py0 = MAP_TOP + 8, py1 = py0 + 28;
    pk_pfd_fill_round_rect(fb, px0, py0, px1, py1, 7, pk_rgb565(0x15, 0x1D, 0x28));
    pk_gfx_draw_round_rect_border(fb, px0, py0, px1, py1, 7, 1, pk_rgb565(0x2C, 0x3C, 0x52));
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, px0 + 9, py0 + (28 - PK_AA_S_H) / 2,
              zbuf, pk_rgb565(0x38, 0xBD, 0xF8), PK_AA_S);

    /* 底部铬层：署名 + 比例尺，压一层暗底保证在任何底图颜色上可读——
     * FlightMate 把署名画成黑底黑字看不见的教训，这里必须是实际可见色。 */
    pk_pfd_darken_rect(fb, 0, FOOTER_Y0, PK_DISPLAY_W, PK_DISPLAY_H, 170);
    const char *attr = pk_i18n_text(PK_TR_MAP_ATTRIBUTION);
    const int aw = pk_aa_text_width(attr, PK_AA_XS);
    pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, PK_DISPLAY_W - 8 - aw,
              FOOTER_Y0 + (FOOTER_H - PK_AA_XS_H) / 2, attr,
              pk_rgb565(225, 230, 238), PK_AA_XS);

    /* 比例尺：从一组"整数好读"的 NM 值里挑一个像素长度落在 [50,150] 的。 */
    if (meters_per_px > 0.0) {
        static const double kNm[] = { 0.1, 0.2, 0.5, 1, 2, 5, 10, 20, 50, 100, 200, 500, 1000 };
        double nm = kNm[0];
        double bar_px = 0;
        for (size_t i = 0; i < sizeof(kNm) / sizeof(kNm[0]); i++) {
            double px = kNm[i] * 1852.0 / meters_per_px;
            nm = kNm[i];
            bar_px = px;
            if (px >= 50.0) break;
        }
        if (bar_px > 4 && bar_px < PK_DISPLAY_W / 2) {
            int bx0 = 8, by = FOOTER_Y0 + FOOTER_H / 2;
            pk_pfd_fill_rect(fb, bx0, by - 1, bx0 + (int)bar_px, by + 1,
                            pk_rgb565(225, 230, 238));
            char sbuf[16];
            if (nm < 1.0) snprintf(sbuf, sizeof(sbuf), "%.1fNM", nm);
            else          snprintf(sbuf, sizeof(sbuf), "%dNM", (int)nm);
            pk_font_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, bx0 + (int)bar_px + 6,
                        by - 3, sbuf, pk_rgb565(225, 230, 238), 1);
        }
    }

    int search_y, zin_y, zout_y, rc_y, orient_y;
    btn_layout(&search_y, &zin_y, &zout_y, &rc_y, &orient_y);
#if PK_MAP_STORE_VECTOR
    {
        const int theme_y = search_y - BTN_D - 10;
        if (theme_y >= MAP_TOP + 38) {
            draw_btn_plate(fb, BTN_THEME_X, theme_y, s_btn_down == 6);
            draw_lamp_icon(fb, BTN_THEME_X + BTN_D / 2, theme_y + BTN_D / 2,
                           !pk_tile_loader_is_night());
        }
    }
#endif
    draw_btn_plate(fb, BTN_SEARCH_X, search_y, s_btn_down == 3);
    draw_search_icon(fb, BTN_SEARCH_X + BTN_D / 2, search_y + BTN_D / 2);
    draw_btn_plate(fb, BTN_ZIN_X, zin_y, s_btn_down == 1);
    draw_btn_plate(fb, BTN_ZOUT_X, zout_y, s_btn_down == 2);
    {
        const uint16_t ink = pk_rgb565(225, 235, 248);
        const int cw = pk_aa_cell_w(PK_AA_L);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H,
                  BTN_ZIN_X + (BTN_D - cw) / 2, zin_y + (BTN_D - PK_AA_L_H) / 2,
                  "+", ink, PK_AA_L);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H,
                  BTN_ZOUT_X + (BTN_D - cw) / 2, zout_y + (BTN_D - PK_AA_L_H) / 2,
                  "-", ink, PK_AA_L);
    }

    /* 朝向切换：图标而非文字，与交通页同一套。"HDG UP"/"N UP" 这类缩写要先读
     * 再想它什么意思；导航箭头与指南针是通用符号，扫一眼就懂。图标含义是
     * **当前朝向**（不是"点了会变成什么"），与交通页保持一致。 */
    draw_btn_plate(fb, BTN_ORIENT_X, orient_y, s_btn_down == 4);
    {
        const pk_icon_id_t oid = (pk_map_orient_get() == PK_MAP_HEADING_UP)
                                   ? PK_ICON_NAV_HDG : PK_ICON_NAV_NORTH;
        const uint8_t *oic = pk_icon_bitmap
                           + (size_t)oid * (((size_t)PK_ICON_W * PK_ICON_H + 1) / 2);
        pk_aa_blit_4bpp(fb, PK_DISPLAY_W, PK_DISPLAY_H,
                        BTN_ORIENT_X + (BTN_D - PK_ICON_W) / 2,
                        orient_y + (BTN_D - PK_ICON_H) / 2,
                        oic, PK_ICON_W, PK_ICON_H, pk_rgb565(225, 235, 248));
    }

    /* 收起的 sheet 才画返回钮。没有就一格地方都不占——地图上每一枚常驻控件
     * 都在和地形抢像素。 */
    if (pk_map_page_sheet_collapsed()) {
        const int by = sheet_btn_y();
        draw_btn_plate(fb, BTN_SHEET_X, by, s_btn_down == 5);
        draw_sheet_back_icon(fb, BTN_SHEET_X + BTN_D / 2, by + BTN_D / 2);
    }

    if (!s_follow) {
        draw_btn_plate(fb, BTN_RECENTER_X, rc_y, s_btn_down == 0);
        const char *lbl = pk_i18n_text(PK_TR_MAP_RECENTER);
        const int lw = pk_aa_text_width(lbl, PK_AA_S);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H,
                  BTN_RECENTER_X + (BTN_D - lw) / 2,
                  rc_y + (BTN_D - PK_AA_S_H) / 2,
                  lbl, pk_rgb565(225, 235, 248), PK_AA_S);
    }
#endif /* !MAP_V3_UX */
}

/* ── 目标标签：简化版防遮挡——按距屏幕中心（约=本机）近→远的顺序占位，
 * 与已占用矩形相撞就只画符号、不画标签。不做 traffic_page 那套 14 槽位/
 * 帧间记忆的完整解法（那套是为雷达上密集扎堆调的），地图上目标本来就按
 * 地理位置分散，这条更轻量的规则已经能保证"标签之间不重叠"这条底线。 ── */
#define MAP_LBL_MAX  AIRCRAFT_TABLE_CAPACITY
/* 与航空叠加层共用同一个占位池，所以矩形类型也共用一个（定义在
 * pk_aero_layer.h）——两个图层各画各的标签、共享一份"这块已经被占了"。 */
typedef pk_aero_rect_t rect_t;

static bool rect_overlap(const rect_t *a, const rect_t *b)
{
    return a->x0 < b->x1 && b->x0 < a->x1 && a->y0 < b->y1 && b->y0 < a->y1;
}

#if PK_MAP_STORE_VECTOR
static void render_base_labels(uint16_t *fb, unsigned zoom, double cwx, double cwy,
                               double cos_r, double sin_r, const rect_t *occupied, int count)
{
    static EXT_RAM_BSS_ATTR pk_mvt_label_t labels[PK_MVT_LABEL_VIEW_LIMIT];
    static const uint8_t ink[2][3][3] = {
        {{0x31,0x48,0x4A},{0x59,0x66,0x5B},{0x53,0x67,0x76}},
        {{0xDA,0xE8,0xE3},{0xA4,0xB2,0xAB},{0xB0,0xBF,0xC4}},
    };
    const double hw = PK_DISPLAY_W / 2.0, hh = (PK_DISPLAY_H - MAP_TOP) / 2.0;
    double hx = fabs(cos_r) * hw + fabs(sin_r) * hh;
    double hy = fabs(sin_r) * hw + fabs(cos_r) * hh;
    unsigned n = pk_tile_loader_map_labels(zoom, floor((cwx-hx)/TILE_PX),
        floor((cwy-hy)/TILE_PX), floor((cwx+hx)/TILE_PX), floor((cwy+hy)/TILE_PX),
        labels, PK_MVT_LABEL_VIEW_LIMIT);
    enum { DISPLAY_LIMIT = 24 };
    rect_t bounds[DISPLAY_LIMIT];
    unsigned shown[DISPLAY_LIMIT], placed = 0;
    bool night = pk_tile_loader_is_night();
    uint16_t halo = night ? pk_rgb565(0x19,0x28,0x30) : pk_rgb565(0xF8,0xF6,0xE8);
    for (unsigned i = 0; i < n && placed < DISPLAY_LIMIT; ++i) {
        const pk_mvt_label_t *label = &labels[i];
        int sx, sy;
        world_to_screen_rot((double)label->tile_x*TILE_PX + label->x,
                            (double)label->tile_y*TILE_PX + label->y,
                            cwx, cwy, cos_r, sin_r, &sx, &sy);
        pk_aa_size_t size = label->color == 0 && zoom >= 8 ? PK_AA_S : PK_AA_XS;
        int w = pk_aa_text_width(label->text, size), h = pk_aa_cell_h(size);
        int x = sx - w/2, y = sy - h/2;
        rect_t r = {x-3, y-2, x+w+3, y+h+2};
        if (r.x0 < 0 || r.y0 < MAP_TOP || r.x1 > PK_DISPLAY_W || r.y1 > PK_DISPLAY_H)
            continue;
        bool blocked = false;
        for (int j = 0; j < count && !blocked; ++j) blocked = rect_overlap(&r, &occupied[j]);
        for (unsigned j = 0; j < placed && !blocked; ++j)
            blocked = rect_overlap(&r, &bounds[j]) || strcmp(label->text, labels[shown[j]].text) == 0;
        if (blocked) continue;
        bounds[placed] = r;
        shown[placed++] = i;
        /* 4-cardinal halo (5 renders instead of 9: ~45% faster label drawing
         * while keeping crisp contrast on both Day and Night maps). */
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, x - 1, y,     label->text, halo, size);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, x + 1, y,     label->text, halo, size);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, x,     y - 1, label->text, halo, size);
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, x,     y + 1, label->text, halo, size);
        const uint8_t *rgb = ink[night][label->color];
        pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, x, y, label->text,
                   pk_rgb565(rgb[0],rgb[1],rgb[2]), size);
    }
}
#endif

#if PK_MAP_STORE_VECTOR
static void draw_map_ownship(uint16_t *fb, int x, int y, unsigned zoom, float map_rot,
                              bool night, bool historical, bool have_hdg, float own_hdg_deg)
{
    float radius = pk_map_ownship_radius(zoom);
    uint16_t fill = historical ? (night ? pk_rgb565(193, 199, 206) : pk_rgb565(89, 98, 113))
                               : (night ? pk_rgb565(141, 212, 247) : pk_rgb565(18, 94, 130));
    uint16_t outline = night ? pk_rgb565(21, 35, 49) : pk_rgb565(255, 255, 255);
    /* Prefer observed ground track when moving; fall back to live IMU/ADSB
     * true heading when stationary so ownship always shows real direction. */
    const bool show_dir = s_own_marker.have_track || (!historical && have_hdg);
    const float dir_deg = s_own_marker.have_track ? s_own_marker.track : own_hdg_deg;
    if (!show_dir) {
        if (historical) {
            for (int i = 0; i < 8; ++i)
                pk_pfd_draw_arc_aa(fb, x, y, radius / 2, i * 45, i * 45 + 22.5f, 1.5f, fill);
        } else {
            int r = (int)ceilf(radius / 3 + 1);
            for (int dy = -r; dy <= r; ++dy) {
                for (int dx = -r; dx <= r; ++dx) {
                    float d = sqrtf(dx * dx + dy * dy);
                    float coverage = radius / 3 + 1.25f - d;
                    if (coverage > 0)
                        pk_pfd_blend_pixel(fb, x + dx, y + dy, outline,
                                           (uint8_t)(fminf(coverage, 1) * 255));
                    coverage = radius / 3 - .25f - d;
                    if (coverage > 0)
                        pk_pfd_blend_pixel(fb, x + dx, y + dy, fill,
                                           (uint8_t)(fminf(coverage, 1) * 255));
                }
            }
        }
    } else {
        static const float shape[][2] = {
            {0, -.90f}, {.23f, -.10f}, {.82f, .35f}, {.82f, .55f},
            {.18f, .40f}, {.18f, .65f}, {.37f, .80f}, {-.37f, .80f},
            {-.18f, .65f}, {-.18f, .40f}, {-.82f, .55f}, {-.82f, .35f}, {-.23f, -.10f},
        };
        enum { SIDES = sizeof(shape) / sizeof(shape[0]) };
        float px[SIDES], py[SIDES];
        float angle = (dir_deg - map_rot) * (float)(M_PI / 180);
        float c = cosf(angle) * radius, s = sinf(angle) * radius;
        for (unsigned i = 0; i < SIDES; ++i) {
            px[i] = x + shape[i][0] * c - shape[i][1] * s;
            py[i] = y + shape[i][0] * s + shape[i][1] * c;
        }
        if (!historical) {
            int r = (int)ceilf(radius);
            for (int row = y - r; row <= y + r; ++row) {
                float cuts[SIDES];
                unsigned n = 0;
                for (unsigned i = 0; i < SIDES; ++i) {
                    unsigned j = (i + 1) % SIDES;
                    if ((py[i] > row) == (py[j] > row)) continue;
                    float cross = px[i] + (row - py[i]) * (px[j] - px[i]) / (py[j] - py[i]);
                    unsigned k = n++;
                    while (k > 0 && cuts[k - 1] > cross) {
                        cuts[k] = cuts[k - 1];
                        --k;
                    }
                    cuts[k] = cross;
                }
                for (unsigned i = 1; i < n; i += 2)
                    pk_pfd_fill_rect(fb, (int)ceilf(cuts[i - 1]), row,
                                     (int)ceilf(cuts[i]), row + 1, fill);
            }
        }
        float phase = 0;
        for (unsigned i = 0; i < SIDES; ++i) {
            unsigned j = (i + 1) % SIDES;
            if (!historical) {
                pk_pfd_draw_line_aa(fb, px[i], py[i], px[j], py[j], 1.5f, outline);
                continue;
            }
            float dx = px[j] - px[i], dy = py[j] - py[i];
            float len = sqrtf(dx * dx + dy * dy);
            for (float offset = 0; offset < len;) {
                bool on = phase < 4;
                float step = fminf(len - offset, (on ? 4.0f : 6.5f) - phase);
                if (on) {
                    float a = offset / len, b = (offset + step) / len;
                    pk_pfd_draw_line_aa(fb, px[i] + a * dx, py[i] + a * dy,
                                        px[i] + b * dx, py[i] + b * dy, 1.8f, fill);
                }
                offset += step;
                phase += step;
                if (phase >= 6.5f) phase = 0;
            }
        }
    }
    if (historical && s_own_fix_utc > 0) {
        struct tm utc;
        if (gmtime_r(&s_own_fix_utc, &utc)) {
            char stamp[8];
            if (strftime(stamp, sizeof(stamp), "%H:%MZ", &utc)) {
                int tx = x - pk_aa_text_width(stamp, PK_AA_XS) / 2;
                int ty = y + (int)ceilf(radius) + 2;
                pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, tx + 1, ty + 1, stamp,
                           outline, PK_AA_XS);
                pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, tx, ty, stamp,
                           fill, PK_AA_XS);
            }
        }
    }
}
#endif

#if PK_MAP_STORE_VECTOR && defined(ESP_PLATFORM)
/* Screen-level 800x432 RGB565 base-map compositing cache (675 KiB in 64-byte
 * aligned PSRAM) copied via ESP32-P4 AXI-GDMA (separate hardware engine from
 * display.c's async PPA SRM). Avoids per-frame multi-tile scatter blitting
 * (North-Up), 345,600-pixel rotated scanline sampling (Heading-Up), and CPU
 * L2 write-allocate traffic whenever viewport, theme, and commit_gen match. */
#define MAP_BASE_BYTES ((size_t)PK_DISPLAY_W * (PK_DISPLAY_H - MAP_TOP) * sizeof(uint16_t))

typedef struct {
    uint8_t  zoom;
    uint8_t  day;
    uint8_t  scanning;
    uint8_t  pad;
    int32_t  cwx_i;
    int32_t  cwy_i;
    int32_t  rot_q4;
    uint32_t commit_gen;
} map_base_key_t;

static uint16_t              *s_base_fb;
static int64_t                s_base_alloc_try_us;
static bool                   s_base_valid;
static bool                   s_base_complete;
static map_base_key_t         s_base_key;
static int64_t                s_base_retry_us;
static async_memcpy_handle_t  s_base_dma;
static SemaphoreHandle_t      s_base_dma_done;
static bool                   s_base_dma_tried;

static bool IRAM_ATTR map_base_dma_cb(async_memcpy_handle_t mcp,
                                      async_memcpy_event_t *event,
                                      void *cb_args)
{
    (void)mcp; (void)event;
    BaseType_t woken = pdFALSE;
    xSemaphoreGiveFromISR((SemaphoreHandle_t)cb_args, &woken);
    return woken == pdTRUE;
}

static void map_base_fast_copy(void *dst, const void *src, size_t len)
{
    if (!s_base_dma_tried) {
        s_base_dma_tried = true;
        s_base_dma_done = xSemaphoreCreateBinary();
        if (s_base_dma_done) {
            const async_memcpy_config_t cfg = {
                .backlog = 1,
                .weight = 0,
                .dma_burst_size = 32,
                .flags = 0,
            };
            if (esp_async_memcpy_install_gdma_axi(&cfg, &s_base_dma) != ESP_OK) {
                s_base_dma = NULL;
            }
        }
    }
    if (s_base_dma && s_base_dma_done) {
        if (esp_async_memcpy(s_base_dma, dst, (void *)src, len,
                             map_base_dma_cb, s_base_dma_done) == ESP_OK) {
            if (xSemaphoreTake(s_base_dma_done, pdMS_TO_TICKS(100)) == pdTRUE) {
                return;
            }
        }
    }
    memcpy(dst, src, len);
}
#endif

/* ── 渲染 ─────────────────────────────────────────────────────────── */
void pk_map_page_render(uint16_t *fb)
{
    const bool sd_mounted = pk_sdcard_is_mounted();
    if (!sd_mounted || (pk_tile_loader_pack_count() == 0 && !pk_tile_loader_is_scanning())) {
#if PK_MAP_STORE_VECTOR && defined(ESP_PLATFORM)
        s_base_valid = false;
#endif
        draw_no_data_state(fb, sd_mounted);
        /* 主渲染路径整段没走：命中快照与抽屉不重建就会滞留上一幅地图的
         * 几何——无数据页上点飞机会命中看不见的幽灵。一并清掉。 */
        s_n_ac_hits   = 0;
        s_drawer_icao = 0;
        return;
    }

    bool day = false;
#if PK_MAP_STORE_VECTOR
    day = !pk_tile_loader_is_night();
#endif
    const uint16_t col_bg = day ? pk_rgb565(226, 232, 232) : pk_rgb565(18, 21, 26);

    int64_t now_us = esp_timer_get_time();
    const int64_t t_perf0 = now_us;
    uint32_t now_ms = (uint32_t)(now_us / 1000);

    aircraft_t own = {0};
    pk_own_src_t src;
    bool own_valid = pk_own_ship_resolve(
        now_us, (int64_t)CONFIG_PK_OWN_STALE_AGE_MS * 1000LL, &own, &src);
#if PK_MAP_STORE_VECTOR
    int64_t last_fix_us = s_own_marker.fix_us;
    pk_map_ownship_observe(&s_own_marker, own_valid, src, &own);
    if (last_fix_us != s_own_marker.fix_us) s_own_fix_utc = 0;
    if (own_valid && !s_own_fix_utc && s_own_marker.fix_us > 0 &&
        s_own_marker.fix_us <= now_us && pk_clock_is_synced()) {
        struct timeval wall;
        if (gettimeofday(&wall, NULL) == 0) {
            int64_t fix_epoch_us = (int64_t)wall.tv_sec * 1000000 + wall.tv_usec -
                                   (now_us - s_own_marker.fix_us);
            s_own_fix_utc = fix_epoch_us / 1000000;
        }
    }
#else
    if (own_valid) {
        s_have_last_own = true;
        s_last_own_lat = own.lat;
        s_last_own_lon = own.lon;
    }
#endif

#if MAP_V3_UX
    v3_ensure_host();
    s_last_ref_lat = own_valid ? own.lat : s_center_lat;
    s_last_ref_lon = own_valid ? own.lon : s_center_lon;
#endif
    if (s_follow && own_valid) {
        s_center_lat = own.lat;
        s_center_lon = own.lon;
    }

    double cwx, cwy;
    lonlat_to_world(s_center_lon, s_center_lat, s_zoom, &cwx, &cwy);

    /* 告知航空叠加层当前视图（只存值+置 dirty，查库在它自己的后台任务里）。 */
    pk_aero_layer_notify_view(s_center_lat, s_center_lon, s_zoom);

    /*
     * 地图旋转角。north-up 恒 0；heading-up 且拿到本机航向时 = 航向（否则也是
     * 0，见下）。这份计算原来贴在本机符号那一段（只为了那一个符号服务），
     * 现在提到最前面，因为**底图**也要用它——旋转与否决定接下来走 north-up
     * 快路径还是 render_tiles_heading_up()。
     *
     * own_valid==false 时 own_rot_deg 保持 0.0f，map_rot_deg 也就跟着是 0：
     * 丢失本机当前定位时地图自动退回 north-up（没有航向数据，"转成什么角度"
     * 无从谈起），与既有的"拿不到航向就朝北"降级逻辑是同一条原则，不是
     * 新增的特例。
     *
     * IMU 这一路要加磁偏角转真北（mag_var.h：东偏为正，真=磁+偏）——ADS-B
     * 地面航迹与 GPS track 本来就是真北，只有 IMU yaw 是磁北，直接拿磁航向
     * 当地图旋转角会让"正上方"偏掉一个磁偏角（国内 3~10°，高纬更多），而且
     * 屏幕上完全看不出错，这条换算不能省。
     */
    float own_rot_deg = 0.0f;
    bool own_hdg_valid = false;
    {
        pk_imu_sample_t imu;
        bool imu_ok = pk_imu_sample_get(&imu) && imu.valid;
        float hdg = 0.0f;
        pk_hdg_src_t hsrc = PK_HDG_SRC_NONE;
        /* Resolve heading unconditionally (same as traffic_page.c) so BNO085
         * IMU drives Heading-Up map rotation and compass even indoors before
         * GPS acquires a fix. */
        if (pk_own_heading_resolve(own_valid, src, &own,
                                   imu_ok, imu_ok ? imu.yaw_deg : 0.0f,
                                   &hdg, &hsrc)) {
            if (hsrc == PK_HDG_SRC_IMU) {
                const double mag_lat = own_valid ? own.lat : s_center_lat;
                const double mag_lon = own_valid ? own.lon : s_center_lon;
                hdg += pk_mag_var_lookup(mag_lat, mag_lon);
            }
            own_rot_deg = hdg;
            own_hdg_valid = true;
        }
    }
    const float map_rot_deg = (pk_map_orient_get() == PK_MAP_NORTH_UP || !own_hdg_valid)
                                  ? 0.0f : own_rot_deg;
    s_map_rot_deg = map_rot_deg;   /* touch_up() 命中测试要用同一份，见其声明处注释 */
#if MAP_V3_UX
    s_last_own_hdg_valid = own_hdg_valid;
    if (s_pf_valid) {
        s_pf_valid = false;
        v3_focus_target(s_pf_lat, s_pf_lon, s_pf_min_zoom, s_pf_side_open);
        lonlat_to_world(s_center_lon, s_center_lat, s_zoom, &cwx, &cwy);
    }
#endif
    const double rot_rad = (double)map_rot_deg * M_PI / 180.0;
    const double cos_r = cos(rot_rad), sin_r = sin(rot_rad);

    /* 告知窗口模块当前视口范围（W1.5，2026-08-04）：把屏上可见的格钉进窗口
     * 不卸载，这样 pk_aero_layer 走 pk_win_nearest 时视口内的格一定在窗口里，
     * 不会因窗口只跟本机椭圆而漏掉用户拖到的远处。
     *
     * 取四角的 lon/lat min/max。屏幕角→世界坐标走 world_to_screen_rot 的逆
     * （绕视口中心反向旋转，与正变换互为转置，见 heading-up 扫描线那段注释）：
     *   wdx = sdx·cos − sdy·sin；wdy = sdx·sin + sdy·cos
     * 其中 sdx=±PK_DISPLAY_W/2、sdy=±(PK_DISPLAY_H−MAP_TOP)/2 是屏幕角相对
     * 视口中心 (MCX,MCY) 的偏移，视口中心对应世界 (cwx,cwy)。
     *   north-up（cos=1,sin=0）退化为轴对齐四角，bbox 精确；
     *   heading-up 时四角围成旋转可见矩形，其 lon/lat 外接框 ⊃ 实际可见区域，
     * 钉的格只会多不会少（墨卡托下 lon 只看 wx、lat 只看 wy，四角 min/max 即
     * 整条边的 min/max）。
     *   注：不能像旧写法那样只取对角两角 + 第三角——lat 只依赖 wy，对角两角
     * 的 wy 一北一南，但赋值时 min/max 名字写反，第三角校正又只修了 min_lat，
     * max_lat 永远卡在南边，bbox 退化成零纬度高度（host 回归见
     * firmware/test/test_pk_map_viewport_bbox.c，镜像本段几何）。 */
    {
        const double hw = (double)(PK_DISPLAY_W / 2);
        const double hh = (double)((PK_DISPLAY_H - MAP_TOP) / 2);
        double min_lat = 1e9, max_lat = -1e9, min_lon = 1e9, max_lon = -1e9;
#if PK_MAP_STORE_VECTOR
        int32_t left = INT32_MAX, top = INT32_MAX, right = INT32_MIN, bottom = INT32_MIN;
#endif
        for (int ix = -1; ix <= 1; ix += 2) {
            for (int iy = -1; iy <= 1; iy += 2) {
                const double sdx = ix * hw, sdy = iy * hh;
                const double wdx = sdx * cos_r - sdy * sin_r;
                const double wdy = sdx * sin_r + sdy * cos_r;
                double lon, lat;
                world_to_lonlat(cwx + wdx, cwy + wdy, s_zoom, &lon, &lat);
#if PK_MAP_STORE_VECTOR
                int32_t x = (int32_t)floor((cwx + wdx) / TILE_PX);
                int32_t y = (int32_t)floor((cwy + wdy) / TILE_PX);
                if (x < left) left = x;
                if (x > right) right = x;
                if (y < top) top = y;
                if (y > bottom) bottom = y;
#endif
                if (lat < min_lat) min_lat = lat;
                if (lat > max_lat) max_lat = lat;
                if (lon < min_lon) min_lon = lon;
                if (lon > max_lon) max_lon = lon;
            }
        }
#if PK_MAP_STORE_VECTOR
        /* Keep one tile around the rotated viewport so work survives small
         * movements and can satisfy the next nearby view. */
        pk_tile_loader_set_viewport(s_zoom, left - 1, top - 1, right + 1, bottom + 1);
#endif
        pk_win_set_viewport(min_lat, min_lon, max_lat, max_lon);
    }

    /* ── 底图：可见范围内的瓦片 blit（含缺瓦片占位）──
     * map_rot_deg==0（north-up，或 heading-up 但暂时没有航向数据）时走原来的
     * 轴对齐 blit（memcpy 级，逐瓦片而不是逐像素）；否则走旋转扫描线，见
     * render_tiles_heading_up() 的耗时与算法注释。 */
    const int32_t ntiles = (int32_t)1 << s_zoom;
    const int64_t t_tiles0 = esp_timer_get_time();
#if PK_MAP_STORE_VECTOR && defined(ESP_PLATFORM)
    if (!s_base_fb && (now_us - s_base_alloc_try_us >= 1000000LL)) {
        s_base_alloc_try_us = now_us;
        /* Wait until pk_actdb.bin (8.2 MiB) finishes loading & shrinking its
         * string table (free PSRAM < 6 MiB, then rebounds to ~3.4 MiB), or 30 s
         * after boot if no aircraft DB is present, and keep >= 1.5 MiB headroom. */
        const size_t free_psram = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
        if ((free_psram < 6u * 1024u * 1024u || now_us >= 30000000LL) &&
            free_psram >= MAP_BASE_BYTES + 1536u * 1024u) {
            s_base_fb = heap_caps_aligned_alloc(64, MAP_BASE_BYTES,
                                                MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        }
    }
    const map_base_key_t base_key = {
        .zoom       = (uint8_t)s_zoom,
        .day        = day ? 1u : 0u,
        .scanning   = pk_tile_loader_is_scanning() ? 1u : 0u,
        .pad        = 0u,
        .cwx_i      = (int32_t)lround(cwx),
        .cwy_i      = (int32_t)lround(cwy),
        .rot_q4     = (map_rot_deg == 0.0f) ? 0 : (int32_t)lroundf(map_rot_deg * 4.0f),
        .commit_gen = pk_tile_loader_commit_gen(),
    };
    bool base_cache_hit = false;
    if (s_base_fb && s_base_valid &&
        memcmp(&s_base_key, &base_key, sizeof(base_key)) == 0) {
        if (s_base_complete ||
            (now_us - s_base_retry_us < 300000) ||
            pk_tile_loader_pending() > 0) {
            map_base_fast_copy(fb + (size_t)MAP_TOP * PK_DISPLAY_W, s_base_fb, MAP_BASE_BYTES);
            base_cache_hit = true;
        }
    }
    bool base_complete = false;
    if (!base_cache_hit) {
#endif
    if (map_rot_deg == 0.0f) {
        double world_left  = cwx - MCX;
        double world_right = cwx + (PK_DISPLAY_W - MCX);
        double world_top    = cwy - (MCY - MAP_TOP);
        double world_bottom = cwy + (PK_DISPLAY_H - MCY);
        int32_t tx0 = (int32_t)floor(world_left  / TILE_PX);
        int32_t tx1 = (int32_t)floor(world_right / TILE_PX);
        int32_t ty0 = (int32_t)floor(world_top    / TILE_PX);
        int32_t ty1 = (int32_t)floor(world_bottom / TILE_PX);

        /* Skip redundant 691 KB full-screen col_bg fill when opaque tiles cover
         * the entire viewport (z >= 2); only fill if out-of-world borders show. */
        if (tx0 < 0 || tx1 >= ntiles || ty0 < 0 || ty1 >= ntiles) {
            pk_pfd_fill_rect(fb, 0, MAP_TOP, PK_DISPLAY_W, PK_DISPLAY_H, col_bg);
        }

#if PK_MAP_STORE_VECTOR
        /* Single-lock North-Up grid blit: resolves exact hits + 4-level ancestor
         * fallbacks under ONE s_lock and blits via aligned 32-bit row copy. */
        const int gw = (int)(tx1 - tx0 + 1);
        const int gh = (int)(ty1 - ty0 + 1);
        if (gw > 0 && gh > 0 && gw * gh <= 64) {
            static EXT_RAM_BSS_ATTR pk_tile_grid_entry_t s_nu_grid[64];
            pk_tile_loader_lock_grid((uint8_t)s_zoom, tx0, ty0, gw, gh, now_ms, s_nu_grid);
            for (int gy = 0; gy < gh; gy++) {
                const int32_t ty = ty0 + gy;
                if (ty < 0 || ty >= ntiles) continue;
                const int dst_y0 = MCY + (int)lround((double)ty * TILE_PX - cwy);
                for (int gx = 0; gx < gw; gx++) {
                    const int32_t tx = tx0 + gx;
                    if (tx < 0 || tx >= ntiles) continue;
                    const pk_tile_grid_entry_t *e = &s_nu_grid[gy * gw + gx];
                    if (e->data) {
                        const int dst_x0 = MCX + (int)lround((double)tx * TILE_PX - cwx);
                        pk_tile_loader_blit_grid_entry(e, fb, dst_x0, dst_y0);
                    }
                }
            }
            pk_tile_loader_unlock_grid();
#if defined(ESP_PLATFORM)
            base_complete = true;
#endif
            for (int gy = 0; gy < gh; gy++) {
                const int32_t ty = ty0 + gy;
                if (ty < 0 || ty >= ntiles) continue;
                const int dst_y0 = MCY + (int)lround((double)ty * TILE_PX - cwy);
                for (int gx = 0; gx < gw; gx++) {
                    const int32_t tx = tx0 + gx;
                    if (tx < 0 || tx >= ntiles) continue;
                    const pk_tile_grid_entry_t *e = &s_nu_grid[gy * gw + gx];
#if defined(ESP_PLATFORM)
                    if (!e->exact_hit && !e->negative) base_complete = false;
#endif
                    if (!e->data) {
                        const int dst_x0 = MCX + (int)lround((double)tx * TILE_PX - cwx);
                        draw_missing_tile(fb, dst_x0, dst_y0, (uint8_t)s_zoom,
                                          (uint32_t)tx, (uint32_t)ty, col_bg, day);
                    }
                }
            }
            request_grid_tiles_prioritized((uint8_t)s_zoom, tx0, ty0, gw, gh,
                                           s_nu_grid, cwx, cwy, now_us);
        }
#else
        for (int32_t ty = ty0; ty <= ty1; ty++) {
            if (ty < 0 || ty >= ntiles) continue;
            for (int32_t tx = tx0; tx <= tx1; tx++) {
                if (tx < 0 || tx >= ntiles) continue;
                int dst_x0 = MCX + (int)lround((double)tx * TILE_PX - cwx);
                int dst_y0 = MCY + (int)lround((double)ty * TILE_PX - cwy);

                bool blitted = false, neg = false;
                pk_map_route_result_t route;
                bool found = pk_tile_loader_route((uint8_t)s_zoom, (uint32_t)tx, (uint32_t)ty, &route);
                if (found) {
                    blitted = pk_tile_loader_try_blit(&route, (uint32_t)tx, (uint32_t)ty,
                                                      fb, dst_x0, dst_y0, now_ms, &neg);
                    if (!blitted && !neg) pk_tile_loader_request(&route);
                }
                if (!blitted) {
                    /* 真瓦片还没到：先拿缓存里的上级瓦片放大顶上，画面不留空洞；
                     * 一级都找不到才退回网格占位。 */
                    if (!pk_tile_loader_try_blit_ancestor((uint8_t)s_zoom, (uint32_t)tx,
                                                          (uint32_t)ty, fb, dst_x0, dst_y0,
                                                          now_ms, 4))
                        draw_missing_tile(fb, dst_x0, dst_y0, (uint8_t)s_zoom,
                                          (uint32_t)tx, (uint32_t)ty, col_bg, day);
                }
            }
        }
#endif
    } else {
        bool hu_done = render_tiles_heading_up(fb, cwx, cwy, s_zoom, cos_r, sin_r, now_ms, now_us, col_bg);
#if PK_MAP_STORE_VECTOR && defined(ESP_PLATFORM)
        base_complete = hu_done;
#else
        (void)hu_done;
#endif
    }
#if PK_MAP_STORE_VECTOR && defined(ESP_PLATFORM)
        if (s_base_fb) {
            map_base_fast_copy(s_base_fb, fb + (size_t)MAP_TOP * PK_DISPLAY_W, MAP_BASE_BYTES);
            s_base_key      = base_key;
            s_base_complete = base_complete;
            s_base_valid    = true;
            s_base_retry_us = now_us;
        }
    }
#endif
    const int64_t t_tiles1 = esp_timer_get_time();

#if !PK_MAP_STORE_VECTOR
    /* 越级放大提示：视口中心那格如果是 overzoom，弱化提示一下（spec §交互）。
     * V5 矢量模式在目标 zoom 直接矢量重栅格化，route.scale 恒为 1，跳过此路由查询。 */
    {
        pk_map_route_result_t center_route;
        int32_t ctx = (int32_t)floor(cwx / TILE_PX), cty = (int32_t)floor(cwy / TILE_PX);
        if (ctx >= 0 && ctx < ntiles && cty >= 0 && cty < ntiles &&
            pk_tile_loader_route((uint8_t)s_zoom, (uint32_t)ctx, (uint32_t)cty, &center_route) &&
            center_route.scale > 1) {
            char buf[24];
            snprintf(buf, sizeof(buf), pk_i18n_text(PK_TR_MAP_OVERZOOM_FMT),
                    (int)center_route.scale);
            const int w = pk_aa_text_width(buf, PK_AA_XS);
            pk_pfd_darken_rect(fb, PK_DISPLAY_W / 2 - w / 2 - 6, MAP_TOP + 4,
                               PK_DISPLAY_W / 2 + w / 2 + 6, MAP_TOP + 4 + PK_AA_XS_H + 6, 150);
            pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, PK_DISPLAY_W / 2 - w / 2,
                      MAP_TOP + 7, buf, pk_rgb565(255, 176, 0), PK_AA_XS);
        }
    }
#endif

    /* ── ADS-B 目标叠加（own_valid 时才有意义算相对位置；无本机位置也照样
     * 能把目标画在地图上——目标的经纬度与本机是否已知无关）── */
    /*
     * 本页两块大静态数组（快照工作区 7168 B + 标签占位池 4112 B）**全部放
     * PSRAM**，让 map_page 在内部 .bss 里的占用降到 0。
     *
     * 起因是一次很不直观的链接期观察（2026-08-02）：本项目开启了
     * -Wl,--enable-non-contiguous-regions，.dram0.bss 会被拆到高低两段内部
     * RAM 里，而**哪个目标文件落在哪一段是按链接顺序贪心决定的**。给 libmain.a
     * 加一个新目标文件（search_page.c.obj，自身内部 .bss 只有 26 B）就足以让
     * map_page.c.obj 整个 11280 B 从高段翻到低段，把"调度器启动前可用内部堆"
     * 从 66160 B 压到 64384 B —— 低于 check_early_heap.py 的 66000 B 门槛，
     * 开机会在 vApplicationGetTimerTaskMemory 断言上 boot loop。
     *
     * 也就是说：只要这两块还在内部 .bss 里，本页就是一颗随链接顺序抖动的地雷，
     * 下一个往 main 加文件的人会莫名其妙地把机器搞成 boot loop。挪进 PSRAM
     * 之后这条依赖彻底消失（实测余量回到 66160 B 之上）。
     *
     * 访问模式支持这么做：s_scratch 每帧被 aircraft_state_snapshot 整块写一次
     * 再线性读一遍；s_occ 是几十条矩形的顺序比较。都没有随机小访存，PSRAM
     * 带宽绰绰有余，且 pfd.c:119 对同一个快照数组早就是这么做的。
     */
    static EXT_RAM_BSS_ATTR aircraft_t s_scratch[AIRCRAFT_TABLE_CAPACITY];
    size_t n = aircraft_state_snapshot(s_scratch, AIRCRAFT_TABLE_CAPACITY,
                                       now_us, AIRCRAFT_STALE_AGE_US);
    static EXT_RAM_BSS_ATTR rect_t s_occ[MAP_LBL_MAX + 1 + PK_AERO_LAYER_OCC_MAX];
    int nocc = 0;
    /* 航空叠加层分两趟夹住 ADS-B：符号垫在飞机之下，标签排在呼号之后
     * （交通信息优先于机场位置，见 pk_aero_layer.h）。 */
    pk_aero_layer_render_symbols(fb, s_center_lat, s_center_lon, s_zoom, map_rot_deg);
#if !MAP_V3_UX
    const uint16_t col_lbl = pk_rgb565(207, 211, 220);
    /* ── 空中目标威胁色板（与 PFD 交通叠加/交通页同源同值）────────────
     * ±1000 ft 内琥珀（同高度=威胁）、高于本机青、低于蓝灰、无高度中性灰。
     * 判据统一走 pk_traffic_own_press_alt（三页→四页共用，见 traffic_geom.h）：
     * 没绑定本机或本机无气压高度时**全部**空中目标退灰——按编造的高度
     * 分档配色等于编造威胁等级。地面目标的独立绿见下（它不进威胁色板）。 */
    const uint16_t COL_TGT_LEVEL = pk_rgb565(255, 176,   0);  /* ±1000 ft 内 */
    const uint16_t COL_TGT_ABOVE = pk_rgb565(  0, 210, 235);  /* 高于本机     */
    const uint16_t COL_TGT_BELOW = pk_rgb565( 95, 150, 190);  /* 低于本机     */
    const uint16_t COL_TGT_NOALT = pk_rgb565(150, 155, 165);  /* 无高度数据   */
#endif
    pk_baro_state_t baro;
    const bool baro_ok = pk_baro_get(&baro);
    pk_gps_state_t gnss;
    const bool gnss_ok = pk_gps_get(&gnss) && gnss.have_fix && gnss.have_altitude;
    const int own_palt = pk_traffic_own_press_alt(
        own_valid && src == PK_OWN_SRC_BOUND_ADSB,
        own.have_altitude, own.altitude_ft,
        baro_ok, baro.pressure_pa, baro.alt_ft,
        gnss_ok, gnss.altitude_ft);
    /*
     * 地面目标独立色相（阶段 4d）：土黄偏黄绿，不进威胁色板（本机没有气压
     * 高度，参与威胁配色本身就是编造信息，见 pfd_draw.h pk_pfd_draw_aircraft_outline
     * 头注）。色值是量出来的，不是随手取的——底图 aviation-dark 样式的道路
     * 是 (150,115,74)（HSV 32°/51%/59%，实测像素，见 sim/capture.py
     * ui-4.3-map-ground），威胁琥珀是 (255,176,0)（35°）；两者都挤在
     * 30°~40° 的橙区。选 (150,190,70)（80°/63%/75%）偏黄绿而非偏橙，与
     * 道路拉开约 48°、与威胁琥珀拉开约 45°，公路密集区实测仍能一眼分辨
     * （见截图 ui-4.3-map-ground.png 肉眼核对结论）。再加一圈深色描边把
     * 符号从路网线条上"抬起来"，双保险。 */
#if !MAP_V3_UX
    const uint16_t COL_GROUND      = pk_rgb565(150, 190, 70);
    const uint16_t COL_GROUND_HALO = pk_rgb565(22, 20, 8);

    const uint8_t MAP_SALIENCY_DIM_PCT = 75;
    const pk_flight_phase_t own_phase = pk_own_sampler_get_phase();
    const bool own_on_ground = pk_flight_phase_is_ground_family(own_phase);
    const bool own_airborne  = (own_phase == PK_PHASE_AIRBORNE);
#endif

    s_n_ac_hits = 0;   /* 命中快照每帧整批重建（见定义处注释） */

#if MAP_V3_UX
    v3_observe_ac_trails(s_scratch, n, own_valid, own.icao24, now_us);
    uint32_t v3_sel_icao = 0;
    pk_map_sheet_selected_target(NULL, NULL, NULL, 0, &v3_sel_icao);
    if (s_show_adsb) {
        v3_draw_ac_trails(fb, s_scratch, n, cwx, cwy, cos_r, sin_r, v3_sel_icao, day);
    }
    const uint16_t v3_col_level  = day ? pk_rgb565(217,  91,   0) : pk_rgb565(255, 184,   0);
    const uint16_t v3_col_above  = day ? pk_rgb565(  0, 119, 182) : pk_rgb565( 34, 211, 238);
    const uint16_t v3_col_below  = day ? pk_rgb565( 29,  78, 216) : pk_rgb565( 96, 165, 250);
    const uint16_t v3_col_noalt  = day ? pk_rgb565(154,  82,   8) : pk_rgb565(255, 208, 132);
    const uint16_t v3_col_gnd    = day ? pk_rgb565( 63, 125,  32) : pk_rgb565(163, 230,  53);
    const uint16_t v3_col_halo   = day ? pk_rgb565(255, 255, 255) : pk_rgb565( 11,  16,  23);
    const uint16_t v3_col_sel    = day ? pk_rgb565(0x9F, 0x36, 0x7C) : pk_rgb565(0xFF, 0xAB, 0xEF);
    const uint16_t v3_lbl_bg     = day ? pk_rgb565(250, 249, 244) : pk_rgb565( 16,  22,  32);
    const uint16_t v3_lbl_bdr    = day ? pk_rgb565(164, 176, 186) : pk_rgb565( 52,  70,  92);
    const uint16_t v3_lbl_fg     = day ? pk_rgb565( 20,  36,  48) : pk_rgb565(236, 244, 252);
    const int v3_clip_r = pk_map_sheet_left_x();
    if (s_show_adsb)
#endif
    for (size_t i = 0; i < n && i < MAP_LBL_MAX; i++) {
        aircraft_t *a = &s_scratch[i];
        if (!a->have_position) continue;
        if (own_valid && own.icao24 != 0 && a->icao24 == own.icao24) continue;
        double wx, wy;
        lonlat_to_world(a->lon, a->lat, s_zoom, &wx, &wy);
        int sx, sy;
        world_to_screen_rot(wx, wy, cwx, cwy, cos_r, sin_r, &sx, &sy);
        if (sx < -20 || sx > PK_DISPLAY_W + 20 || sy < MAP_TOP - 20 || sy > PK_DISPLAY_H + 20)
            continue;

        /* 发布命中快照：屏内过滤与本机剔除都已完成，坐标与本帧绘制同源。 */
        if (s_n_ac_hits < (int)(sizeof(s_ac_hits) / sizeof(s_ac_hits[0]))) {
            s_ac_hits[s_n_ac_hits].icao = a->icao24;
            s_ac_hits[s_n_ac_hits].x    = (int16_t)sx;
            s_ac_hits[s_n_ac_hits].y    = (int16_t)sy;
            s_n_ac_hits++;
        }

        const float rot = a->have_heading ? (float)a->heading_deg - map_rot_deg : 0.0f;
#if MAP_V3_UX
        if (sx >= v3_clip_r + 20) continue;
        const bool is_sel = (v3_sel_icao != 0 && a->icao24 == v3_sel_icao);
        if (a->on_ground) {
            pk_pfd_draw_aircraft_outline(fb, sx, sy, rot, is_sel ? 14 : 12, v3_col_halo);
            pk_pfd_draw_aircraft_outline(fb, sx, sy, rot, is_sel ? 12 : 10,
                                         is_sel ? v3_col_sel : v3_col_gnd);
        } else {
            uint16_t acol = v3_col_noalt;
            if (own_palt != PK_ALT_UNAVAIL && a->have_altitude) {
                const int diff = a->altitude_ft - own_palt;
                acol = (diff > -1000 && diff < 1000) ? v3_col_level
                     : (diff >= 1000)                ? v3_col_above
                                                     : v3_col_below;
            }
            if (is_sel) acol = v3_col_sel;
            /* High-contrast outer halo + vivid core (matches APP V3.0). */
            pk_pfd_draw_aircraft(fb, sx, sy, rot, is_sel ? 15 : 13, v3_col_halo);
            pk_pfd_draw_aircraft(fb, sx, sy, rot, is_sel ? 12 : 10, acol);
        }

        char cs[14], tag[26];
        bool decoded_iata = false;
        if (a->have_callsign) {
            const char *fnum = NULL;
            const pk_airline_t *al = pk_airline_from_callsign(a->callsign, &fnum);
            if (al && al->iata2 && al->iata2[0] && fnum && fnum[0]) {
                snprintf(cs, sizeof(cs), "%s%s", al->iata2, fnum);
                decoded_iata = true;
            }
        }
        if (!decoded_iata) {
            pk_callsign_display(a->have_callsign, a->callsign,
                                pk_aircraft_registration(a->icao24), a->icao24,
                                cs, sizeof(cs));
        }
        if (a->have_altitude && own_palt != PK_ALT_UNAVAIL) {
            int d100 = (int)lroundf((float)(a->altitude_ft - own_palt) / 100.0f);
            snprintf(tag, sizeof(tag), "%s %+03d", cs, d100);
        } else if (a->have_altitude) {
            snprintf(tag, sizeof(tag), "%s %03d", cs, (a->altitude_ft + 50) / 100);
        } else {
            snprintf(tag, sizeof(tag), "%s", cs);
        }

        const int lw = pk_aa_text_width(tag, PK_AA_XS);
        rect_t r = { sx + 13, sy - PK_AA_XS_H / 2 - 2, sx + 13 + lw + 8, sy + PK_AA_XS_H / 2 + 2 };
        bool clash = false;
        if (!is_sel) {
            for (int j = 0; j < nocc && !clash; j++) if (rect_overlap(&r, &s_occ[j])) clash = true;
        }
        if (!clash && r.x1 < v3_clip_r - 2 && r.y0 >= MAP_TOP + 2 && r.y1 < FOOTER_Y0 - 2) {
            if (nocc < (int)(sizeof(s_occ) / sizeof(s_occ[0]))) s_occ[nocc++] = r;
            pk_pfd_fill_round_rect(fb, r.x0, r.y0, r.x1, r.y1, 4, v3_lbl_bg);
            pk_gfx_draw_round_rect_border(fb, r.x0, r.y0, r.x1, r.y1, 4, 1,
                                          is_sel ? v3_col_sel : v3_lbl_bdr);
            pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, r.x0 + 4, sy - PK_AA_XS_H / 2,
                       tag, is_sel ? v3_col_sel : v3_lbl_fg, PK_AA_XS);
        }
#else
        uint8_t sal_pct = 100;
        if (own_on_ground && !a->on_ground) sal_pct = MAP_SALIENCY_DIM_PCT; /* 本机在地面：压暗空中目标 */
        else if (own_airborne && a->on_ground) sal_pct = MAP_SALIENCY_DIM_PCT; /* 本机在空中：压暗地面目标 */

        /* 地面目标画空心剪影——与空中实心目标一眼可辨（阶段 4c，见
         * pfd_draw.h pk_pfd_draw_aircraft_outline 头注）。阶段 4d 起颜色也
         * 独立成一套（COL_GROUND），不再借用空中目标的青色。 */
        if (a->on_ground) {
            const uint16_t gcol = pk_pfd_scale_rgb565(COL_GROUND, sal_pct);
            const uint16_t hcol = pk_pfd_scale_rgb565(COL_GROUND_HALO, sal_pct);
            pk_pfd_draw_aircraft_outline(fb, sx, sy, rot, 11, hcol);
            pk_pfd_draw_aircraft_outline(fb, sx, sy, rot, 9, gcol);
        } else {
            /* 空中目标按相对高度分档，色值与语义同 PFD 交通叠加（该层头注：
             * 扫描时先看到的是符号不是数字）。无高度/基准不可用 → 中性灰。 */
            uint16_t acol = COL_TGT_NOALT;
            if (own_palt != PK_ALT_UNAVAIL && a->have_altitude) {
                const int diff = a->altitude_ft - own_palt;
                acol = (diff > -1000 && diff < 1000) ? COL_TGT_LEVEL
                     : (diff >= 1000)                ? COL_TGT_ABOVE
                                                     : COL_TGT_BELOW;
            }
            acol = pk_pfd_scale_rgb565(acol, sal_pct);
            pk_pfd_draw_aircraft(fb, sx, sy, rot, 9, acol);
        }

        char cs[10];
        pk_callsign_display(a->have_callsign, a->callsign,
                            pk_aircraft_registration(a->icao24), a->icao24,
                            cs, sizeof(cs));

        const int lw = pk_aa_text_width(cs, PK_AA_XS);
        rect_t r = { sx + 10, sy - PK_AA_XS_H / 2 - 1, sx + 10 + lw + 2, sy + PK_AA_XS_H / 2 + 1 };
        bool clash = false;
        for (int j = 0; j < nocc && !clash; j++) if (rect_overlap(&r, &s_occ[j])) clash = true;
        if (!clash) {
            if (nocc < (int)(sizeof(s_occ) / sizeof(s_occ[0]))) s_occ[nocc++] = r;
            pk_pfd_darken_rect(fb, r.x0 - 2, r.y0, r.x1, r.y1, 120);
            /* 标签颜色跟着符号一起压暗——符号暗、标签亮的组合看着像"标签更
             * 重要"，与显著性想传达的信息相反。 */
            pk_aa_puts(fb, PK_DISPLAY_W, PK_DISPLAY_H, sx + 10, sy - PK_AA_XS_H / 2,
                      cs, pk_pfd_scale_rgb565(col_lbl, sal_pct), PK_AA_XS);
        }
#endif
    }
    pk_aero_layer_render_labels(fb, s_center_lat, s_center_lon, s_zoom,
                                s_occ, &nocc, (int)(sizeof(s_occ) / sizeof(s_occ[0])),
                                map_rot_deg);
    pk_fpl_map_render_route(fb, s_center_lat, s_center_lon, s_zoom, map_rot_deg,
                            own_valid, own.lat, own.lon,
                            s_occ, &nocc, (int)(sizeof(s_occ) / sizeof(s_occ[0])));
    const int64_t t_lbl0 = esp_timer_get_time();
#if PK_MAP_STORE_VECTOR
    render_base_labels(fb, s_zoom, cwx, cwy, cos_r, sin_r, s_occ, nocc);
#endif
    const int64_t t_lbl1 = esp_timer_get_time();

    /* ── 本机航迹线（飞行段，GPS 驱动，不依赖 ADS-B 绑定）──────────────
     * 从 pk_own_sampler 的 ring 取全量点，按相位自适应降采样挑点画（飞行 15s/
     * 地面 60s），避免长轨迹每帧重画上千段拖帧。用 pk_pfd_draw_line（整数
     * Bresenham），禁用 AA 版——AA 画线在地图热路径上是性能陷阱（见 :362 注释）。
     * 轨迹画在本机符号之下、ADS-B 目标之上。 */
#if MAP_V3_UX
    if (s_show_trail)
#endif
    {
        /* Garmin 风格航迹紫：高饱和品红紫，在深色底图上醒目，与 ADS-B 亮青
         * (0,210,235)、FIX 偏蓝紫 (160,110,235) 色相区分。Garmin Pilot/G3X 的
         * 飞行轨迹即用此色系。 */
        const uint16_t TRAIL_COL = pk_rgb565(220, 40, 210);
        uint32_t tn, tstart;
        const pk_own_trail_point_t *tr = pk_own_sampler_get_trail(&tn, &tstart);
        if (tr && tn >= 2) {
            int prev_sx = -1, prev_sy = -1;
            uint32_t last_drawn_ts = 0;
            /* 可视区外扩 4px（3px 粗线 + 1px 余量），线段两端都在外扩框外且
             * 不穿过它时整段跳过——pk_pfd_draw_line 虽逐点裁剪（put_pixel 有
             * 边界检查），但屏外长线段会白跑完整条 Bresenham 循环，地图缩小时
             * 大部分轨迹在屏外，这是掉帧主因。 */
            const int clip_x0 = -4, clip_x1 = PK_DISPLAY_W + 4;
            const int clip_y0 = -4, clip_y1 = PK_DISPLAY_H + 4;
            for (uint32_t i = 0; i < tn; i++) {
                /* 循环缓冲：从最老点 tstart 起按下标掩码绕一圈。ring 满回绕后线性
                 * 遍历会把最新点与最老点连成一条横穿地图的直线（CAP=2048≈34min
                 * 1Hz 写满）。降采样跳过未到间隔的中间点（首尾点必画，轨迹连到
                 * 当前位置）；continue 在投影之前——跳过的点不做昂贵的 lonlat_to_world。 */
                const pk_own_trail_point_t *p =
                    &tr[(tstart + i) & (PK_OWN_TRAIL_CAP - 1)];
                const bool ground = pk_flight_phase_is_ground_family(
                                        (pk_flight_phase_t)p->phase);
                const uint32_t interval = ground ? 60000u : 15000u;
                if (i > 0 && i < tn - 1 && p->ts_1k - last_drawn_ts < interval)
                    continue;
                double wx, wy;
                lonlat_to_world((double)p->lon_e7 / 1e7, (double)p->lat_e7 / 1e7,
                                s_zoom, &wx, &wy);
                int sx, sy;
                world_to_screen_rot(wx, wy, cwx, cwy, cos_r, sin_r, &sx, &sy);
                if (prev_sx >= 0) {
                    /* 屏外整段剔除：两端同在外扩框一侧（且线段不穿过）→ 跳过。
                     * 这是廉价的包围盒测试，不画屏外的 3 遍 draw_line。 */
                    const bool p_out_x = (prev_sx < clip_x0 && sx < clip_x0) ||
                                         (prev_sx >= clip_x1 && sx >= clip_x1);
                    const bool p_out_y = (prev_sy < clip_y0 && sy < clip_y0) ||
                                         (prev_sy >= clip_y1 && sy >= clip_y1);
                    if (!p_out_x && !p_out_y) {
                        /* 3 px 粗线：对角偏移画三遍（照 :386 手柄图标的粗线范例）。
                         * 不用 draw_line_aa 的 width 参数——AA 在地图热路径是性能陷阱。 */
                        for (int k = -1; k <= 1; ++k)
                            pk_pfd_draw_line(fb, prev_sx + k, prev_sy + k,
                                             sx + k, sy + k, TRAIL_COL);
                    }
                }
                prev_sx = sx; prev_sy = sy;
                last_drawn_ts = p->ts_1k;
            }
        }
    }


#if PK_MAP_STORE_VECTOR
    bool have_own_px = false;
    int own_px = 0, own_py = 0;
    if (s_own_marker.have_fix) {
        double owx, owy;
        int ox, oy;
        lonlat_to_world(s_own_marker.lon, s_own_marker.lat, s_zoom, &owx, &owy);
        world_to_screen_rot(owx, owy, cwx, cwy, cos_r, sin_r, &ox, &oy);
        have_own_px = true;
        own_px = ox;
        own_py = oy;
        if (ox >= 0 && ox < PK_DISPLAY_W && oy >= MAP_TOP && oy < PK_DISPLAY_H)
            draw_map_ownship(fb, ox, oy, s_zoom, map_rot_deg,
                              pk_tile_loader_is_night(), !own_valid,
                              own_hdg_valid, own_rot_deg);
    }
#if MAP_V3_UX
    draw_v3_target_highlight(fb, cwx, cwy, cos_r, sin_r,
                             have_own_px, own_px, own_py, s_scratch, n, day);
#else
    (void)have_own_px; (void)own_px; (void)own_py;
#endif
#else
    /* ── 本机符号：跟随模式画在视口中心；手动平移模式画在它真实的地理投影位置
     * （可能滚出视口之外，此时自然不画——离开可见范围本来就不该出现）。
     * GPS 无 fix：灰显于上次已知位置；从未有过位置则整个不画（同 traffic 页的
     * "无本机符号"降级逻辑，画一个我不知道在哪的"我在这"就是说谎）。
     *
     * 图标旋转角 = own_rot_deg − map_rot_deg：north-up 时 map_rot_deg=0，与
     * 原来行为一致；heading-up 时两者相等，画出来恒为 0（机头指屏幕正上方）
     * ——这正是 heading-up 这个名字的字面意思。 ── */
    if (own_valid) {
        int ox, oy;
        if (s_follow) { ox = MCX; oy = MCY; }
        else {
            double owx, owy;
            lonlat_to_world(own.lon, own.lat, s_zoom, &owx, &owy);
            world_to_screen_rot(owx, owy, cwx, cwy, cos_r, sin_r, &ox, &oy);
        }
        if (ox >= 0 && ox < PK_DISPLAY_W && oy >= MAP_TOP && oy < PK_DISPLAY_H) {
            const uint8_t *ac = pk_icon_bitmap
                              + (size_t)PK_ICON_OWNSHIP * (((size_t)PK_ICON_W * PK_ICON_H + 1) / 2);
            pk_aa_blit_4bpp_rot(fb, PK_DISPLAY_W, PK_DISPLAY_H, ox, oy, ac, PK_ICON_W, PK_ICON_H,
                               own_rot_deg - map_rot_deg, pk_rgb565(255, 255, 255));
        }
    } else if (s_have_last_own) {
        double owx, owy;
        lonlat_to_world(s_last_own_lon, s_last_own_lat, s_zoom, &owx, &owy);
        int ox, oy;
        world_to_screen_rot(owx, owy, cwx, cwy, cos_r, sin_r, &ox, &oy);
        if (ox >= 0 && ox < PK_DISPLAY_W && oy >= MAP_TOP && oy < PK_DISPLAY_H) {
            const uint8_t *ac = pk_icon_bitmap
                              + (size_t)PK_ICON_OWNSHIP * (((size_t)PK_ICON_W * PK_ICON_H + 1) / 2);
            /* 陈旧位置：位置本身已经不可信，航向更不可信（可能是几分钟前的），
             * 保持朝北而不是画一个会误导的角度——本分支 own_valid 恒 false，
             * map_rot_deg 因此也恒为 0（见上面的计算），0.0f 与"指向真北"
             * 完全等价，不用额外写 -map_rot_deg。 */
            pk_aa_blit_4bpp_rot(fb, PK_DISPLAY_W, PK_DISPLAY_H, ox, oy, ac, PK_ICON_W, PK_ICON_H,
                               0.0f, pk_rgb565(140, 148, 158));
        }
    }

#endif

    /* ── 搜索 PIN：画在所有地理符号之上、UI 铬层之下。它是"我刚查的就是
     * 这个"的唯一凭据，被交通目标压住就白放了。 ── */
    if (s_pin_valid) {
        double pwx, pwy;
        lonlat_to_world(s_pin_lon, s_pin_lat, s_zoom, &pwx, &pwy);
        int px, py;
        world_to_screen_rot(pwx, pwy, cwx, cwy, cos_r, sin_r, &px, &py);
        /* 余量给足：PIN 主体在落点上方 37 px，标签还要再高一截，
         * 落点刚滚出下沿时上半截仍该露出来。 */
        if (px > -40 && px < PK_DISPLAY_W + 40 &&
            py > MAP_TOP - 8 && py < PK_DISPLAY_H + 60)
            draw_search_pin(fb, px, py, s_pin_label);
    }

    /* ── 比例尺基准：中心纬度的米/像素（Web Mercator 随纬度变形，用当前
     * 中心点的纬度算，跟屏幕中心那一列最准）── */
    double mpp = 156543.03392 * cos(s_center_lat * M_PI / 180.0) / (double)(1u << s_zoom);

    /* ── 拔卡提示留给 pk_tile_loader.c 的 toast（pfd.c 统一叠加），本页
     * 不重复画——两处都画会互相压。 ── */

    const int64_t t_chr0 = esp_timer_get_time();
    draw_chrome(fb, mpp, map_rot_deg, own_hdg_valid, own_rot_deg, n);
    pk_fpl_map_render_banner(fb);
    const int64_t t_chr1 = esp_timer_get_time();
    {
        static int64_t s_last_perf_us;
        static uint32_t s_perf_frames;
        s_perf_frames++;
        if (t_chr1 - s_last_perf_us >= 2000000) {
            const float fps = (s_last_perf_us > 0)
                ? ((float)s_perf_frames * 1000000.0f / (float)(t_chr1 - s_last_perf_us))
                : 0.0f;
            s_last_perf_us = t_chr1;
            s_perf_frames = 0;
            ESP_LOGD("map_page", "MAP_PERF z=%u rot=%.0f fps=%.1f tiles=%dms aero+adsb=%dms lbl=%dms chrome=%dms tot=%dms",
                     (unsigned)s_zoom, (double)map_rot_deg, (double)fps,
                     (int)((t_tiles1 - t_tiles0) / 1000),
                     (int)((t_lbl0 - t_tiles1) / 1000),
                     (int)((t_lbl1 - t_lbl0) / 1000),
                     (int)((t_chr1 - t_chr0) / 1000),
                     (int)((t_chr1 - t_perf0) / 1000));
        }
    }

#if MAP_V3_UX
    pk_map_sheet_render(fb, s_last_ref_lat, s_last_ref_lon, true,
                        s_scratch, n, own_palt, now_us);
    draw_v3_toast(fb, now_us);
#else
    /* ── 飞机详情抽屉：盖在整幅铬层之上（含 footer 与底部按钮列——那些
     * 按钮 y≥266，全在抽屉底下；抽屉开着时按下去的也是抽屉，见 touch 的
     * 抽屉分支）。与 ADS-B 列表页共用同一实现（adsb_drawer.c）。
     *
     * 目标按 ICAO 每帧从本帧快照重查：飞机过期/滚出 60 s 窗口时抽屉自然
     * 收起——与列表页"目标不在快照里就收抽屉"同一条规矩。绑定成本机后
     * 目标仍在快照里（地图绘制剔掉本机，但那只是画不画，不是查不到），
     * 抽屉照常讲它，绑定按钮翻成绿底「取消绑定」。 ── */
    if (s_drawer_icao) {
        const aircraft_t *d = NULL;
        for (size_t i = 0; i < n; ++i)
            if (s_scratch[i].icao24 == s_drawer_icao) { d = &s_scratch[i]; break; }
        if (d) {
            const int64_t dsec = (now_us - d->last_seen_us) / 1000000;
            int age = (int)dsec;
            if (age < 0)   age = 0;
            if (age > 99)  age = 99;   /* 与列表行 age_s 同一口径 */
            pk_adsb_drawer_render(fb, d, age);
        } else {
            s_drawer_icao = 0;   /* 讲的飞机没了：收起，不留一屏死信息 */
        }
    }
#endif
    pk_fpl_drawer_render(fb);
}

/* ── 触摸 ─────────────────────────────────────────────────────────── */
bool pk_map_page_touch(int x, int y)
{
    /* FAB 是浮在页面之上的 LVGL 控件，落在它身上的按下必须**不吃**、返回 false
     * 让给 LVGL——touch_gt911 的分发是 `eaten = (mode==MAP && 本函数())` 的短路
     * 契约，本函数以前无论点哪儿都返回 true，等于把 FAB 的点击全吞了（2026-08-01
     * 实测：点过缩放后发现 dock FAB 点不动）。
     *
     * 只在"还没拿到这次按压"时让路：已经在拖地图的过程中手指划过 FAB，那次
     * 拖动仍归本页面，不能中途易主。 */
    if (!s_press_active) {
        int fx, fy, fw, fh;
        if (pk_ui_nav_fab_rect(&fx, &fy, &fw, &fh) &&
            x >= fx && x < fx + fw && y >= fy && y < fy + fh)
            return false;
    }

    /* 飞行计划航腿抽屉与顶部导航条（V4/V5 共用，最高触控优先级） */
    if (s_press_active && s_press_fpl_drawer) {
        (void)pk_fpl_drawer_touch_move(x, y);
        return true;
    }
    if (!s_press_active) {
        if (pk_fpl_drawer_is_open()) {
            pk_gps_state_t gps = {0};
            const bool gok = pk_gps_get(&gps) && gps.have_fix;
            (void)pk_fpl_drawer_touch_down(x, y, gok, gps.lat, gps.lon);
            s_press_fpl_drawer = true;
            s_press_active     = true;
            return true;
        }
        if (pk_fpl_map_banner_hit(x, y)) {
            pk_fpl_map_banner_tap(x, y);
            s_btn_down     = 8;
            s_press_active = true;
            return true;
        }
    }

#if MAP_V3_UX
    v3_ensure_host();
    if (s_press_active && pk_map_sheet_owns_press()) {
        pk_map_sheet_touch_move(x, y);
        return true;
    }

    if (!s_press_active) {
        if (pk_map_sheet_touch_down(x, y)) {
            s_press_active = true;
            s_press_moved  = false;
            return true;
        }
        v3_hud_geom_t g;
        v3_compute_hud_geom(&g, s_last_own_hdg_valid);

        if (s_layer_pop_open) {
            if (v3_in_rect(x, y, g.pop_close_x0 - 4, g.pop_close_y0 - 4,
                           g.pop_close_x1 + 4, g.pop_close_y1 + 4)) {
                s_layer_pop_open = false;
                s_btn_down = 7;
                s_press_active = true;
                return true;
            }
            for (int i = 0; i < 6; ++i) {
                int cx0, cy0, cx1, cy1;
                v3_pop_chip_rect(&g, i, &cx0, &cy0, &cx1, &cy1);
                if (v3_in_rect(x, y, cx0, cy0, cx1, cy1)) {
                    bool v_apt = true, v_nav = true, v_fix = true;
                    pk_aero_layer_get_visible(&v_apt, &v_nav, &v_fix);
                    switch (i) {
                    case 0: pk_aero_layer_set_visible(!v_apt, v_nav, v_fix); break;
                    case 1: pk_aero_layer_set_visible(v_apt, !v_nav, v_fix); break;
                    case 2: pk_aero_layer_set_visible(v_apt, v_nav, !v_fix); break;
                    case 3: s_show_adsb  = !s_show_adsb;  break;
                    case 4: s_show_trail = !s_show_trail; break;
                    case 5: pk_fps_overlay_set(!pk_fps_overlay_get()); break;
                    default: break;
                    }
                    s_btn_down = 7;
                    s_press_active = true;
                    return true;
                }
            }
            if (!v3_in_rect(x, y, g.pop_x0, g.pop_y0, g.pop_x1, g.pop_y1)) {
                s_layer_pop_open = false;
            }
            s_btn_down = 7;
            s_press_active = true;
            return true;
        }

        /* Top-Left Compass / Orient Pill */
        if (v3_in_rect(x, y, g.cmp_x0 - 4, g.cmp_y0 - 4, g.cmp_x1 + 4, g.cmp_y1 + 4)) {
            s_btn_down = 4;
            s_press_active = true;
            pk_map_orient_set(pk_map_orient_get() == PK_MAP_HEADING_UP
                                  ? PK_MAP_NORTH_UP : PK_MAP_HEADING_UP);
            return true;
        }
        /* Top-Right Search Pill */
        if (v3_in_rect(x, y, g.srch_x0 - 4, g.srch_y0 - 4, g.srch_x1 + 4, g.srch_y1 + 4)) {
            s_btn_down = 3;
            s_press_active = true;
            s_layer_pop_open = false;
            if (pk_map_sheet_is_open()) pk_map_sheet_close(false);
            else                        pk_map_sheet_open_search(s_last_ref_lat, s_last_ref_lon);
            return true;
        }
        /* Right Dock Capsule 1: Lamp / Layers */
        if (v3_in_rect(x, y, g.dock_x0 - 6, g.cap1_y0 - 4, g.dock_x1 + 6, g.cap1_mid)) {
            s_btn_down = 6;
            s_press_active = true;
            pk_shell_set_day_theme(pk_tile_loader_is_night());
            return true;
        }
        if (v3_in_rect(x, y, g.dock_x0 - 6, g.cap1_mid, g.dock_x1 + 6, g.cap1_y1 + 4)) {
            s_btn_down = 7;
            s_press_active = true;
            s_layer_pop_open = !s_layer_pop_open;
            return true;
        }
        /* Right Dock Capsule 2: Zoom + / - */
        if (v3_in_rect(x, y, g.dock_x0 - 6, g.cap2_y0 - 4, g.dock_x1 + 6, g.cap2_mid)) {
            s_btn_down = 1;
            s_press_active = true;
            if (s_zoom < MAP_ZOOM_MAX) { s_zoom++; pk_tile_loader_bump_view(); }
            return true;
        }
        if (v3_in_rect(x, y, g.dock_x0 - 6, g.cap2_mid, g.dock_x1 + 6, g.cap2_y1 + 4)) {
            s_btn_down = 2;
            s_press_active = true;
            if (s_zoom > MAP_ZOOM_MIN) { s_zoom--; pk_tile_loader_bump_view(); }
            return true;
        }
        /* Bottom-Left Recenter Pill */
        if (g.has_rc &&
            v3_in_rect(x, y, g.rc_x0 - 4, g.rc_y0 - 4, g.rc_x1 + 4, g.rc_y1 + 4)) {
            s_btn_down = 0;
            s_press_active = true;
            s_follow = true;
            pk_tile_loader_bump_view();
            return true;
        }
        /* Bottom-Left Resume Target Pill (left body restores sheet; right 'X' clears selection) */
        if (g.has_res &&
            v3_in_rect(x, y, g.res_x0 - 4, g.res_y0 - 4, g.res_x1 + 4, g.res_y1 + 4)) {
            s_btn_down = 5;
            s_press_active = true;
            s_layer_pop_open = false;
            if (x >= g.res_x1 - 34) {
                pk_map_sheet_close(true);
                s_pin_valid = false;
            } else {
                pk_map_sheet_restore();
            }
            return true;
        }

        s_press_active = true;
        s_press_moved  = false;
        s_press_lx = x;
        s_press_ly = y;
        return true;
    }

    if (s_btn_down >= 0) return true;

    {
        const int dx = x - s_press_lx;
        const int dy = y - s_press_ly;
        if (!s_press_moved) {
            if (dx >= -6 && dx <= 6 && dy >= -6 && dy <= 6) return true;
            s_press_moved = true;
        }
        if (dx != 0 || dy != 0) {
            const double rad = (double)s_map_rot_deg * M_PI / 180.0;
            const double cr = cos(rad), sr = sin(rad);
            double wx, wy;
            lonlat_to_world(s_center_lon, s_center_lat, s_zoom, &wx, &wy);
            wx -= ((double)dx * cr - (double)dy * sr);
            wy -= ((double)dx * sr + (double)dy * cr);
            world_to_lonlat(wx, wy, s_zoom, &s_center_lon, &s_center_lat);
            s_follow = false;
            s_press_lx = x;
            s_press_ly = y;
        }
    }
    return true;
#else
    if (!s_press_active) {
        /* 抽屉开着时，抽屉那一片（y≥250，含被它盖住的按钮列与 footer）整块
         * 归抽屉：不平移地图、不判飞机/机场命中，松手时只有绑定按钮有动作。
         * FAB 在上面那道闸门里已经放行过了——抽屉再大也不能挡住切页的路。
         * 按下那一刻归属就定死，与 pk_touch_arbiter 同一条规矩。 */
        if (s_drawer_icao && y >= PK_ADSB_DRAWER_TOP) {
            s_press_drawer = true;
            s_press_active = true;
            s_press_moved  = false;
            s_press_lx = x;
            s_press_ly = y;
            return true;
        }
        int search_y, zin_y, zout_y, rc_y, orient_y;
        btn_layout(&search_y, &zin_y, &zout_y, &rc_y, &orient_y);
#if PK_MAP_STORE_VECTOR
        {
            const int theme_y = search_y - BTN_D - 10;
            if (theme_y >= MAP_TOP + 38 && hit_btn(x, y, BTN_THEME_X, theme_y)) {
                s_btn_down = 6;
                s_press_active = true;
                pk_shell_set_day_theme(pk_tile_loader_is_night());
                return true;
            }
        }
#endif
        /* 命中按钮同样要把这次按压标记为 active：触摸驱动在手指按住期间会
         * 持续上报，不置位的话每一帧都重新走一遍这里——一次点击涨好几级
         * zoom（2026-08-01 实测）。s_btn_down 之后充当"本次按压已归属
         * 某个按钮"的凭据，下面的重复上报据此直接吃掉。 */
        /* 搜索钮。与下面几个一样必须置 s_press_active——触摸驱动在手指按住
         * 期间持续上报，不置位就会每帧重开一次搜索页（历史 bug 8cf64ec 的
         * 教训，那次是一次点击涨好几级 zoom）。 */
        if (hit_btn(x, y, BTN_SEARCH_X, search_y)) {
            s_btn_down = 3;
            s_press_active = true;
            pk_map_page_on_search();
            return true;
        }
        /*
         * 「回结果列表」。判在最前面是因为它离顶栏最近，与别的按钮不相交，
         * 次序其实无所谓；置 s_press_active 的理由与上面逐字相同（触摸驱动
         * 按住期间持续上报，不置位就会每帧恢复一次）。
         *
         * **不做右滑手势**：本页的拖动就是平移地图，一次右滑与"我要往东看"
         * 逐帧同形，只能靠起手位置或速度阈值去猜。猜错的代价是不对称的——
         * 猜成返回会把用户正在看的视口整个换掉，而多点一下按钮只是多点一下。
         * 二级页面那套 LV_DIR_RIGHT 在这里用不上：那些页底下没有一个会吃掉
         * 全屏拖动的画布。
         */
        if (pk_map_page_sheet_collapsed() &&
            hit_btn(x, y, BTN_SHEET_X, sheet_btn_y())) {
            s_btn_down = 5;
            s_press_active = true;
            pk_map_page_on_sheet_restore();
            return true;
        }
        if (hit_btn(x, y, BTN_ZIN_X, zin_y)) {
            s_btn_down = 1;
            if (s_zoom < MAP_ZOOM_MAX) { s_zoom++; pk_tile_loader_bump_view(); }
            s_press_active = true;
            return true;
        }
        if (hit_btn(x, y, BTN_ZOUT_X, zout_y)) {
            s_btn_down = 2;
            if (s_zoom > MAP_ZOOM_MIN) { s_zoom--; pk_tile_loader_bump_view(); }
            s_press_active = true;
            return true;
        }
        /* 朝向切换：在两种投影间来回切，与交通页左下角那枚同一行为
         * （traffic_page.c 的 BTN_ORI 分支）；左上角指北针/HDG 读数块同样支持点击切换。
         * 必须置 s_press_active=true，否则手指按下期间每帧重复翻转。 */
        {
            const int ndx = x - 34, ndy = y - (MAP_TOP + 34);
            const bool hit_north_ind = (ndx * ndx + ndy * ndy) <= 28 * 28 ||
                                       (x >= 56 && x <= 165 && y >= MAP_TOP + 12 && y <= MAP_TOP + 56);
            if (hit_btn(x, y, BTN_ORIENT_X, orient_y) || hit_north_ind) {
                s_btn_down = 4;
                s_press_active = true;
                pk_map_orient_set(pk_map_orient_get() == PK_MAP_HEADING_UP
                                      ? PK_MAP_NORTH_UP : PK_MAP_HEADING_UP);
                return true;
            }
        }
        if (!s_follow && hit_btn(x, y, BTN_RECENTER_X, rc_y)) {
            s_btn_down = 0;
            s_follow = true;
            pk_tile_loader_bump_view();
            s_press_active = true;
            return true;
        }
        s_press_active = true;
        s_press_moved  = false;
        s_press_lx = x;
        s_press_ly = y;
        return true;
    }

    /* 本次按压归某个按钮所有：一次按压只算一次，手指赖在按钮上也不拖地图。
     * 松手由 pk_map_page_touch_up() 清 s_btn_down/s_press_active。 */
    if (s_btn_down >= 0) return true;

    /* 归抽屉的按压：不拖地图（拖了地图，抽屉底下的飞机就跑了，等于边看
     * 详情边把详情的对象拖走）。累计位移超 12 px 记一次"动过"——列表页
     * s_moved 的同一阈值，斜着滑一下的手不应该当成点在绑定钮上。锚点不
     * 跟手更新，判的是"有没有一直按在原处"。 */
    if (s_press_drawer) {
        const int ddx = x - s_press_lx, ddy = y - s_press_ly;
        if (ddx < -12 || ddx > 12 || ddy < -12 || ddy > 12)
            s_press_moved = true;
        return true;
    }

    const int dx = x - s_press_lx;
    const int dy = y - s_press_ly;
    if (dx != 0 || dy != 0) {
        double wx, wy;
        lonlat_to_world(s_center_lon, s_center_lat, s_zoom, &wx, &wy);
        wx -= dx;
        wy -= dy;
        world_to_lonlat(wx, wy, s_zoom, &s_center_lon, &s_center_lat);
        s_follow = false;
        s_press_moved = true;
        s_press_lx = x;
        s_press_ly = y;
    }
    return true;
#endif /* MAP_V3_UX */
}

void pk_map_page_touch_up(void)
{
    if (s_press_fpl_drawer) {
        pk_fpl_drawer_touch_up();
        s_press_fpl_drawer = false;
        s_press_active     = false;
        s_press_moved      = false;
        s_btn_down         = -1;
        return;
    }
#if MAP_V3_UX
    if (pk_map_sheet_owns_press()) {
        pk_map_sheet_touch_up();
    } else if (s_press_active && s_btn_down < 0 && !s_press_moved) {
        uint32_t ac = s_show_adsb ? pk_map_page_hit_aircraft(s_press_lx, s_press_ly) : 0;
        if (ac == 0 && s_show_adsb && s_show_trail) {
            ac = v3_hit_ac_trail(s_press_lx, s_press_ly);
        }
        if (ac != 0) {
            s_layer_pop_open = false;
            uint32_t cur_icao = 0;
            pk_map_sheet_selected_target(NULL, NULL, NULL, 0, &cur_icao);
            if (cur_icao == ac && pk_map_sheet_is_open()) {
                pk_map_sheet_close(true);
            } else {
                pk_map_sheet_open_adsb(ac);
            }
        } else {
            pk_aero_layer_hit_t hit;
            if (pk_aero_layer_hit_test(s_press_lx, s_press_ly, s_center_lat,
                                       s_center_lon, s_zoom, s_map_rot_deg, &hit)) {
                s_layer_pop_open = false;
                if (hit.kind == PK_AERO_LAYER_KIND_AIRPORT) {
                    pk_map_sheet_open_airport(hit.idx, s_last_ref_lat, s_last_ref_lon, false);
                } else {
                    pk_map_sheet_open_navaid(hit.kind == PK_AERO_LAYER_KIND_FIX,
                                             hit.idx, s_last_ref_lat, s_last_ref_lon, false);
                }
            } else if (pk_map_sheet_is_open()) {
                pk_map_sheet_close(false);
            } else {
                pk_map_sheet_close(true);
                s_pin_valid = false;
            }
        }
    }
    s_press_active = false;
    s_press_moved  = false;
    s_btn_down     = -1;
    s_press_drawer = false;
    return;
#else
    /*
     * 一次「落在地图上、没按到按钮、也没拖动过」的点击有两种去处：
     *
     *   ① 点中了某个航空要素   → 机场进详情页，导航台/FIX 落一枚 PIN；
     *   ② 点在空白处           → 清掉 PIN。
     *
     * 判定顺序不能反：先问命中，没命中才当空白。判据里的"没拖动过"是必须的
     * ——平移途中手指自然会停一下，把那当成点击就成了"一拖就弹详情"。
     *
     * 命中测试放在 touch_up 而不是 touch：**按压归属完全不受影响**。按下那
     * 一刻这里照旧返回 true（地图区归本页），FAB / 三枚按钮 / 拖动平移的分支
     * 一行都没动——map_page.c 那两处历史 bug（FAB 被吞、按住每帧重复触发）
     * 的闸门（s_press_active / s_btn_down）都在 touch() 里，这里够不着。
     */
    const bool tap = s_press_active && s_btn_down < 0 && !s_press_moved;

    /* 归抽屉的按压：松手只结算绑定按钮，抽屉其余区域吃掉这一下。
     * s_drawer_icao 为 0 时跳过：按压期间目标过期/掉卡会被 render 收掉
     * 抽屉，这一下不能再对"0 号目标"做绑定动作（bind_activate(0) 在
     * own!=0 时等于把本机绑成 0）。 */
    if (s_press_drawer) {
        if (tap && s_drawer_icao != 0 &&
            pk_adsb_drawer_bind_hit(s_press_lx, s_press_ly))
            pk_adsb_drawer_bind_activate(s_drawer_icao);
    } else if (tap) {
        /* ① 先问飞机：目标是移动的、符号只有 9 px，命中窗口比静止的机场小
         * 得多——排后面的话，密集区里想点飞机永远会被旁边的机场/航路点抢走
         * （aero 层那条"先机场后导航台"的同一条理由，方向相反：移动的、
         * 转瞬即逝的优先）。命中坐标用渲染趟刚发布的快照（同一帧的投影），
         * 看得见的就是点得中的。
         *
         * 点中飞机 = 原地开关详情抽屉（同架收起 / 别架换讲，与列表行点击
         * 同一条判定）。2026-10-03 之前这里跳 ADS-B 列表页，且 return 跳过
         * 了底下的清理——触摸驱动每次松手都会无条件调本函数，残留的按压态
         * 每次松手都用旧坐标重新命中那架飞机，把任何一次导航点击都拽回
         * 列表页，只有重启能解（8c3fbce6 引入）。两个问题一起在此了断：
         * 不跳页、不提前 return。 */
        const uint32_t ac = pk_map_page_hit_aircraft(s_press_lx, s_press_ly);
        if (ac != 0) {
            s_drawer_icao = pk_adsb_drawer_tap_target(s_drawer_icao, ac);
        } else if (s_drawer_icao) {
            /* 抽屉开着时点空地图 = 收抽屉。不再级联进机场详情/落 PIN：
             * 一下只做一件事，收抽屉之后那一想点的位置再点一下就是。 */
            s_drawer_icao = 0;
        } else {
            pk_aero_layer_hit_t hit;
            /* 投影参数（含旋转角 s_map_rot_deg）用本页当前的视图状态，与刚画完
             * 的那一帧完全一致——看得见的就是点得中的。 */
            if (pk_aero_layer_hit_test(s_press_lx, s_press_ly, s_center_lat,
                                       s_center_lon, s_zoom, s_map_rot_deg, &hit)) {
                if (hit.kind == PK_AERO_LAYER_KIND_AIRPORT) {
                    pk_map_page_on_apt_detail(hit.idx);
                } else {
                    /* 导航台 / FIX 没有详情可看（数据包里只有 ident+坐标+频率），
                     * 但"这个三角是什么"是个真实的问题——落一枚带 ident 的 PIN
                     * 就地回答它，与搜索结果点导航台落到的是同一个终态。 */
                    pk_map_page_set_pin(hit.lat, hit.lon, hit.code);
                }
            } else {
                /* PIN 的清除时机必须是用户能想到的动作，而不是某个定时器：定时
                 * 消失会让人以为"刚才那个机场没找到"。另一条清除路径是再搜一次
                 * （set_pin 直接覆盖）。 */
                s_pin_valid = false;
            }
        }
    }
    /* 清理一律执行到底，任何分支都不许提前 return：touch_gt911.c 的
     * touch_release_all() 每次松手都会无条件调到这里，留下的任何残留按压态
     * 会在下一次松手时被当成一次没发生过的点击重新结算（上面的注释就是
     * 那次事故）。 */
    s_press_active = false;
    s_press_moved  = false;
    s_btn_down     = -1;
    s_press_drawer = false;
#endif /* MAP_V3_UX */
}

/* ── 搜索页的两个入口（见 map_page.h）───────────────────────────── */

void pk_map_page_goto(double lat, double lon, int zoom)
{
    if (zoom < MAP_ZOOM_MIN) zoom = MAP_ZOOM_MIN;
    if (zoom > MAP_ZOOM_MAX) zoom = MAP_ZOOM_MAX;
    s_zoom       = (uint8_t)zoom;
    s_center_lat = lat;
    s_center_lon = lon;
    /* 关跟随是这个函数的重点：不关的话，下一帧本机位置一到就把视口拽回去，
     * 用户看到的是"跳过去又弹回来"。回中钮此时会重新出现，是回去的路。 */
    s_follow     = false;
    pk_tile_loader_bump_view();
    pk_aero_layer_notify_view(s_center_lat, s_center_lon, s_zoom);
}

void pk_map_page_focus_with_sheet(double lat, double lon, int min_zoom, bool side_open)
{
#if MAP_V3_UX
    v3_ensure_host();
    v3_focus_target(lat, lon, min_zoom, side_open);
    s_pf_lat       = lat;
    s_pf_lon       = lon;
    s_pf_min_zoom  = min_zoom;
    s_pf_side_open = side_open;
    s_pf_valid     = true;
#else
    (void)side_open;
    pk_map_page_goto(lat, lon, min_zoom);
#endif
}

void pk_map_page_set_pin(double lat, double lon, const char *label)
{
    s_pin_lat   = lat;
    s_pin_lon   = lon;
    s_pin_valid = true;
    snprintf(s_pin_label, sizeof(s_pin_label), "%s", label ? label : "");
}

void pk_map_page_clear_pin(void)
{
    s_pin_valid = false;
}

/* 弱符号默认实现：模拟器与 host 单测不必把搜索页链进来（同 pk_ui_nav.c 的
 * 各个 on_* 回调）。固件侧由 pfd.c 提供强符号。 */
__attribute__((weak)) void pk_map_page_on_search(void)
{
}

#ifdef PK_SIM_BUILD
void pk_map_page_sim_tap_sheet_back(void)
{
    const int by = sheet_btn_y();
    pk_map_page_touch(BTN_SHEET_X + BTN_D / 2, by + BTN_D / 2);
    pk_map_page_touch_up();
}
#endif

/* 默认「没有收起的 sheet」：不链模态栈的构建里那枚返回钮就从不出现，
 * 而不是画一枚点了没反应的按钮。 */
__attribute__((weak)) bool pk_map_page_sheet_collapsed(void)
{
    return false;
}

__attribute__((weak)) void pk_map_page_on_sheet_restore(void)
{
}

__attribute__((weak)) void pk_map_page_on_apt_detail(uint32_t apt_idx)
{
    (void)apt_idx;
}
