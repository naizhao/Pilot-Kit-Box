// PILOT KIT v5.2 — C99 H10 SMA C-SLOT END REINFORCEMENT, 2026-11-12.
// H10 moves each SMA end interface 1.0 mm toward the center: back wall1.95,
// wing width2.60, engagement2.35, original .25 mating clearances retained.
// The H09 front frame, both armor parts, SD door and spacers stay unchanged.
// Retained H09 history: the two +0.55 mm rear-corner webs and a lower/right
// rotated rigid T key with matching base receiver and front-frame retaining cap.
// H08: socket diameter 6.0 mm; claw wall remains 1.0 mm, support height 3.0 mm.
// The fixed SD hinge receives local root reinforcement; hinge datums retained.
// Inherits the H07 four upper-edge locators described below.
// Based exactly on the user's pilot-kit-c99-h06-full-ab-review.zip.
// Four rigid inward tongues support the previously unsupported Z+ edge.
// End stops belong to the fixed front frame; middle stops belong to the SD door.
// Stops have open sides/bottoms: no new hook, blind socket or spring is added.
// Middle stops engage with the SD door CLOSED and release as that door opens.
// H06 housing/stack datums and existing SMA lower locators are retained.
// H09 modified local base/frame/right-armor interfaces; H10 retains those fixes.

// PILOT KIT v5.2 — C99 H06 GEOMETRY REVIEW, 2026-11-06.
// User-directed local changes: two SMA-panel locating tongues + central base key,
// spread two SD journals toward opposite ends, close the display/P4 H1 USB port.
// Calibrated housing, PCB, glass, battery, post and SMA datums stay at H05.
// H06 retained a 5.6 mm spacer socket; H08 now adopts the 6.0 mm socket formally.
// H06 did not adopt the +0.55 mm rail-web proposal; H09 adopts it below.
// See 3d-case/v5/README.md for print variants and part descriptions.

// PILOT KIT C99 / H05 SHARED COMPARISON BASELINE — RECONSTRUCTED REVIEW.
// This is a new candidate rebuilt from recovered v5.2.9 C95 source and
// recorded C99/H05 dimensions; it is NOT a byte-identical recovered H05 file.
// All H05 mechanism dimensions are review candidates, not human-approved production settings.
// Expansion board 100 x 79: only antenna-side blank board and case rear grow 4 mm.
// Component references remain at the old board rear Y72; actual PCB rear is Y76.
// Core132 x95 x29.15; armor144 x99 x35.15. Screen, posts, battery, USB, switch,
// LED and SMA calibration retain the recovered datums; H08 updates spacer fit.
// Original C95 T-key interfaces are retained; H09 adds a third, front-facing right key.
// Equivalence to unrecovered later armor variants is not assumed.
// No low SD catch tray or tray rails are present in this common baseline.
// H05 uses two rigid printed ears/journals captured between front shell and RF panel.
// Original left cam/beam remains: this is not an all-rigid latch design.
// Mechanism fit, real printing, strength and RF performance require review and physical testing.
// All selectors below derive from this one standalone source. No slicer settings are embedded.

part = "h05_review"; // [h05_review,h05_frame_assembly,h05_lid_assembly,h05_rf_assembly,h05_upper_seats,h05_bridge,h05_ears,assembly,side_guards_exploded,left_snap_section,right_snap_section,exploded,fit,section,battery_section,rf_panel_inside,sma_section,plate_1,plate_2,plate_3,base,frontplate,left_guard,right_guard,guards,sd_lid,rf_panel,spacers]
preview_hardware = true; // 仅assembly/exploded/fit参考；所有plate和单件输出都不调用硬件
show_external_envelopes = false; // Ø15/Ø30仅径向示意截面，不表达未知轴向长度。
sma_section_port=2; // [0:GPS,1:AM,2:UAT,3:ADS-B]
sma_section_thickness = .6; // 仅观察用轴向薄剖片，不改变打印实体。
show_service_clearance = false;
show_rf_keepout = false;
engrave_rf_labels = true;
sd_face_style = "brand"; // [brand,grooves,plain]
sd_logo_variant = "print"; // [print,exact]
sd_brand_depth = .6; // 0.6 mm = 3 layers when the layer height is 0.2 mm.
sd_logo_width=12.0;
sd_wordmark_width = 19.66;
rf_label_size=3.0; rf_label_depth=.6; rf_label_y=88.5;
rf_label_font="Liberation Sans:style=Bold";
// 爆炸位移为装配坐标增量；前壳与整叠屏/PCB子装配一起移动。
explode_front=[0,-12,28]; explode_left=[-34,0,0]; explode_right=[34,0,0];
explode_rf=[0,24,34]; explode_sd_relative=[0,0,20];
color_rear=[.30,.32,.34]; color_front=[.40,.42,.44];
color_armor=[.065,.072,.080]; color_sd=[.13,.23,.32]; color_rf=[.22,.24,.26];
$fn = 64;
eps = .02;

// 基准沿用 V5：X+ 为 USB 侧，Y+ 为 SD / 天线端，Z+ 为玻璃方向。
case_x0=-17; case_y0=-6.5; case_l=132; case_w=95; case_h=29.15;
case_x1=case_x0+case_l; case_y1=case_y0+case_w;
case_corner_cut=7; wall=2.2; floor_t=2.4; split_z=24.15;
roof_bottom_z=26.95; lid_t=case_h-roof_bottom_z; glass_recess=0; grip_depth=.45;
armor_x0=-23; armor_x1=121; armor_y0=-8.5; armor_y1=90.5; armor_corner=9.5;
armor_mid_inner=-12.8; armor_end_inner=-9; armor_mid_top=32.15;
armor_waist_x=-18.2; armor_panel_x=-20.2; armor_io_x=-20.6;
armor_supports_required=true;

// [背缘Y, 侧腹Y, 前缘Y, 外X, 前Z, 内X, 外斜宽, 内斜宽, 内斜降]
// Facet source coordinates below preserve the previously selected red-line design.
// armor_y() shortens only its middle Y span; upper_z() follows the restored glass height.
// Both end bevels, the inner folded feet and recessed middle faces remain separate facets.
armor_fold_sections_source=[
 [-8.5, -8.5, -8.5, -15.5, 39.4, -9.0,  1.8, 1.6, 1.2], // 底端横平收尾
 [-4.5, -4.5, -4.5, -18.5, 41.2, -9.0,  2.4, 2.2, 1.8], // 底脚斜切底边
 [-0.5, -0.5, -0.5, -23.0, 42.0, -9.0,  3.0, 2.4, 2.0], // 下包角竖直段起点 + 内折脚拐点
 [ 6.5,  6.5,  4.5, -23.0, 40.5, -9.0,  3.0, 2.4, 1.6], // 下包角竖直段中段（内折脚斜收起点）
 [12.5, 12.5, 11.0, -23.0, 39.2, -12.8, 3.0, 0.8, 0.65],// 下包角竖直段终点（内缘汇入直棱-12.8）
 [19.0, 19.0, 17.5, -20.2, 39.0, -12.8, 1.6, 0.8, 0.65],// 斜切过渡入中段直梁
 [27.0, 27.0, 27.0, -20.2, 39.0, -12.8, 1.6, 0.8, 0.65],// 中段直梁（全段内缘与外缘平行笔直）
 [66.0, 66.0, 66.0, -20.2, 39.0, -12.8, 1.6, 0.8, 0.65],// 中段直梁上端
 [78.0, 77.5, 70.0, -20.2, 39.0, -12.8, 1.6, 0.8, 0.65],// 上斜坡起点（内缘依然保持笔直-12.8）
 [86.5, 85.0, 78.5, -23.0, 42.0, -12.8, 3.0, 1.6, 1.4], // 上包角竖直外脊段起点（内缘开始斜切向顶角）
 [96.0, 96.0, 96.0, -23.0, 42.0, -9.0,  3.0, 2.6, 2.2], // 上包角竖直外脊段终点
 [102.7,102.7,102.7,-16.5, 42.0, -9.0,  2.4, 2.2, 1.8], // 上包角外侧斜折肩终点（准备转入顶部横边）
 [105.5,105.5,105.5,-13.5, 39.4, -9.0,  1.8, 1.6, 1.2]  // 顶部横平收口棱
];

// Compact only the decorative mid-run; keep both end-facet shapes.
function armor_y(y)=y<=27 ? y : y<66 ? 27+(y-27)*24/39 : y-15;
function upper_z(z)=z+(case_h-36);
function armor_xy(poly)=[for(p=poly) [p[0],armor_y(p[1])]];
armor_fold_sections=[for(a=armor_fold_sections_source)
    [armor_y(a[0]),armor_y(a[1]),armor_y(a[2]),a[3],upper_z(a[4]),a[5],a[6],a[7],a[8]]];

// Recess floor Z30.75 is 1.6 mm above the restored shell top29.15; side floor X-18.2 retains the functional skin.
armor_front_recess_floor=30.75; armor_front_recess_mouth=32.2;
armor_upper_recess_depth=.8; // 垂直Z下沉0.8；按真实主面和内斜面连续生成，当前主面接点Y59.5。
armor_side_recess_floor=-18.2; armor_side_recess_mouth=-20.45;

// 红线修正：中段正面两个凹槽向内侧（X+，即 X > -12.8）完全敞开切穿，只保留上斜边、外侧直底边、下斜边三道折线！
armor_front_pockets_source=[
 [[-16.8,30.2], [-11.0,28.2], [-11.0,43.8], [-16.8,41.8]],
 [[-16.8,48.2], [-11.0,46.2], [-11.0,61.8], [-16.8,59.8]]
];
armor_front_pocket_floors_source=[
 [[-15.8,31.2], [-11.0,29.5], [-11.0,42.5], [-15.8,40.8]],
 [[-15.8,49.2], [-11.0,47.5], [-11.0,60.5], [-15.8,58.8]]
];

armor_front_pockets=[for(p=armor_front_pockets_source) armor_xy(p)];
armor_front_pocket_floors=[for(p=armor_front_pocket_floors_source) armor_xy(p)];

frame_top=35.15; // GPS外包络余量检查保留该变量名，不存在整体frame实体。
guard_top=35.15; guard_cap_z=29.15; guard_bottom=4; guard_inner_inset=1.75;
// 侧向开口凹位统一裁切完整合并几何的外缘，不使用整圈上沿内缩。
skirt_z0=18.65; step_inset=0; shell_top_inset=0;
guard_gap=.25; guard_wall=1.8; guard_beam_t=1.2; guard_beam_l=16;
guard_beam_z=14; guard_bottom_slot=1.0; guard_top_slot=.7;
guard_hook_top=16; guard_hook_shoulder=-12.9; guard_hook_tip=-11.8;
guard_left_tips=[24,64]; guard_right_tips=[66,83];
guard_hook_yw=2.6; guard_relief_y=82.6; guard_relief_x=-12.45; guard_relief_top=27.15;
guard_guides=[[10,7],[65,19.15]]; // [Y起点,Z起点]，4宽×2高，沿X直插；右前导舌在USB井以下。
case_mounts=[[-12,1.5],[110,1.5],[-12,75.5],[110,75.5]];
case_boss_d=7; case_pilot_d=2.2; case_pilot_z0=18.15;
case_screw_l=8; head_seat_z=27.55; case_head_d=5.2; case_head_depth=1.6;
show_plate=false; // %平台只供预览，绝不导出
// Restored flush glass: seat28.15 / top29.15; upper shell follows this datum.
fit=.25;
glass_x0=-8.2; glass_y0=-3.44; glass_l=114.4; glass_w=66.88; glass_t=1; glass_r=2.5;
glass_z=28.15; glass_support=1.2; // 仅几何承托初值，黑边/胶层按实物校准
screen_z=20.9; screen_t=1.6; screen_l=102.5; screen_w=60;
pcb_x0=1.25; pcb_y0=-3; pcb_l=100; pcb_w=79; pcb_z=12.3; pcb_t=1.6;
pcb_y1=pcb_y0+pcb_w; pcb_component_y1=72; stack_h=7;
mounts=[[5.25,5],[97.25,5],[5.25,55],[97.25,55]];
boss_d=7; screw_d=2.9;
pillar_len=3.8; spacer_h=3.0; spacer_d=8; spacer_socket_d=6.0;
spacer_clip_h=2.2; spacer_clip_slot=.7; brass_d=5.5;
// H08 adopts the 6.0 mm socket in ALL four formal 3MF spacer instances.
// Calibrated support height remains 3.0 mm; upper OD grows to 8.0 mm.

speaker_size=[26,26,4.3]; speaker_xy=[90,34]; speaker_recess=1.2; speaker_z=1.5;

battery_size=[65,54,9.5]; battery_xy=[42.6,25];
battery_recess=speaker_recess; // 电池槽深与喇叭槽深共用，当前均为1.2mm。
battery_fit=.3; battery_corner_r=.8; battery_tape_t=.3;
// Battery 955465: existing65x54x9.5 envelope and1.2mm recess stay unchanged.
// Rail height is measured above surrounding floor Z2.4, not above the recessed floor.
battery_rail_enabled=true;
battery_rail_h=4.5;       // Top Z6.9 with current floor_t=2.4.
battery_rail_t=1.2;       // Nominal3 x0.4mm extrusion widths; slicer may vary paths.
battery_wire_gap_w=6.0;  // Opening length measured along Y on the right (X+) rail.
battery_wire_gap_offset=0; // Y+ distance from lower-right arc/straight tangent; default0.
battery_floor_z=floor_t-battery_recess;
battery_z=battery_floor_z+battery_tape_t;
battery_pcb_gap=pcb_z-(battery_z+battery_size[2]);
battery_rt1_gap=pcb_z-.45-(battery_z+battery_size[2]);

// Keep the current four port positions, removable panel, wings and load-bearing C rails.
rf_y=case_y1-wall; // Panel inner plane86.3; the bearing shoulder is farther inward.
sma_original_panel_t=1.8; sma_original_mount_inset=4;
sma_mount_target_stack_t=sma_original_panel_t+sma_original_mount_inset; // Original5.8mm target stack.
sma_outer_nut_t=1.77; // User-measured external nut axial thickness; AF/diameter are not known.
sma_mount_effective_t=sma_mount_target_stack_t-sma_outer_nut_t; // PLASTIC thickness4.03mm.
sma_mount_inset=sma_mount_effective_t-wall; // Current2.2mm panel =>1.83mm additional inward thickness.
sma_nut_af=8; sma_nut_fit=.3; sma_nut_depth=2.2; // Fit is TOTAL across-flats allowance, not per side.
sma_nut_socket_af=sma_nut_af+sma_nut_fit;
sma_nut_socket_d=sma_nut_socket_af/cos(30);
sma_mount_boss_d=sma_nut_socket_d+2; // Exact original circumscribed diameter11.5840; $fn=6.
sma_mount_boss_zr=sma_mount_boss_d*cos(30)/2; // Original orientation: horizontal top/bottom hex flats.
sma_hex_wall_min=(sma_mount_boss_d-sma_nut_socket_d)*cos(30)/2; // .8660mm at flats, not1mm.
sma_bearing_y=rf_y-sma_mount_inset; //84.47, pocket's closed shoulder.
sma_socket_y=sma_bearing_y-sma_nut_depth; //82.27, inward-facing pocket mouth.
// Approved C option. Every mount/hole/preview uses the per-port Z array.
sma_zs=[18,9,9,9];
sma_xs=[-1,28,57,94]; sma_labels=["GPS","AM","UAT","ADS-B"];
sma_external_ds=[30,15,15,15]; // radial references only, not measured antenna lengths
sma_hole_d=6.6; sma_shaft_preview_d=6.3;
sma_metal_l=14; sma_engagement_l=5;
sma_projection=sma_engagement_l+sma_outer_nut_t; // 6.77 outside mounting face
sma_tip_y=case_y1+sma_projection;
sma_metal_rear_y=sma_tip_y-sma_metal_l; // C99: 81.27; derived from the 14 mm metal length and 6.77 mm exposure
sma_total_length_options=[30,24];
sma_sleeve_lengths=[for(v=sma_total_length_options) v-sma_metal_l]; // flexible tail/sleeve datums
coax_d=1.13; // supplied 1.13 +/- 0.01 drawing; never the 9.5 mm washer diameter
show_flexible_coax=false; // optional short illustrative bends; not a final routed harness

// H10 changes the two end interfaces only; never scale the panel or move ports.
h10_end_inset=1.0;
panel_x0=-8.4+h10_end_inset; panel_x1=106.4-h10_end_inset;
panel_z0=floor_t; panel_z1=split_z;
rf_wing_x0=-11+h10_end_inset; rf_wing_x1=109-h10_end_inset; rf_wing_y0=rf_y-1.2;
rf_rail_left=[-12.2,-8.65+h10_end_inset]; rf_rail_right=[106.65-h10_end_inset,110.2];
// This is the already-printed H09 frame's clamp. Do not derive it from H10 wings.
rf_frame_clamp_x0=-11.25; rf_frame_clamp_x1=109.25;
assert(abs((rf_wing_x0-.25-rf_rail_left[0])-1.95)<.000001);
assert(abs((rf_wing_x1-rf_wing_x0)-118)<.000001);
assert(abs((panel_x1-panel_x0)-112.8)<.000001);
assert(abs((panel_x0-rf_wing_x0)-2.6)<.000001);
assert(abs((rf_rail_left[1]-rf_wing_x0)-2.35)<.000001);
assert(abs((panel_x0-rf_rail_left[1])-.25)<.000001);

// Calibrated USB/SD centers and all opening sizes retained; approved SW3/LED relocation below.
io_inner_x=106.45; io_outer_x=108.25;
h1_y=glass_y0+41.25; h1_z=19.8; usb_w=11.5; usb_h=7;
j4_y=15; j4_z=15.5; // 原文件暂定连接器，仍需实际插头复核
sw3_y=25; sw3_z=14.85; // Approved relocation; tongue and bump now share this axis.
led_ys=[35,31]; led_z=14.5; // D8 power / D9 charging; both board LEDs also move X +0.30 mm.
sd_x=50.8; sd_z=19.8;
service_x0=30.8; service_y0=65.15; service_l=40; service_w=23.35;
sd_tab_xs=[35.8,61.8]; sd_tab_w=4; sd_tab_projection=.8;
sd_beam_x0=43.8; sd_beam_l=16; sd_beam_t=1.2;
sd_hook_x=56.8; sd_hook_w=2.6; sd_hook_top=28.22; // Adopted repair: old 27.85; new detent base top, center remains 27.50.
service_r=2; service_gap=.25;
sd_groove_l=18; sd_groove_w=1.8; sd_groove_depth=.5;
sd_grab_w=7; sd_grab_d=2.6;
shoulder_groove_l=24; shoulder_groove_w=4.2; shoulder_groove_depth=.6;
// Independent of armor_y(): decorative compaction must not move these into the glass pocket.
shoulder_groove_y0=71.4;
front_edge_chamfer=.65;

// Approved v5.2.7 root reinforcement; all existing dimensions above remain unchanged.
sd_root_ramp_run=1.2;
rf_root_ramp_run=1.2;

// Adopted SD cam/root dimensions; identifiers retained for source compatibility.
sd_review_detent_center_z=roof_bottom_z+.55; // 27.50, same old wedge center
sd_review_detent_half_z=.72; // 45-degree flank with the original .72 depth
sd_review_detent_low_z=roof_bottom_z; // 26.95: no tip below the existing lid underside / receiver floor
sd_review_outer_tab_run=sd_tab_projection+.05; // .85, derived from existing tongue/root positions

// -------- Authorized v5.2.9 repair geometry --------
// v5.2.9: rigid armor T keys, inserted from above and trapped by the closed front shell.
armor_key_left_ys=[22,61];
armor_key_right_ys=[56,66]; // H09 retains both original keys.
h09_right_lower_key_x=107.5;
h09_right_lower_key_y_offset=8.5; // rotated old X root -17 => Y -8.5
h09_rear_web_growth=.55;
armor_key_root_x=-17;
armor_key_head_x0=-12.7;
armor_key_head_x1=-10.3;
armor_key_neck_w=4;
armor_key_head_w=8;
armor_key_root_z=10;
armor_key_top_z=split_z-fit;
armor_key_wall_t=1.4;
armor_key_floor_z=armor_key_root_z-fit;
armor_receiver_z0=floor_t-eps; // Grow seats continuously from the original floor; no suspended ledge.
armor_receiver_x0=case_x0+guard_inner_inset+guard_gap-eps;
armor_receiver_x1=armor_key_head_x1+fit+armor_key_wall_t;
armor_receiver_half_y=armor_key_head_w/2+fit+armor_key_wall_t;

front_root_rib_run=1.2;
floor_vent_xs=[14,28,42,56,70,84];
floor_vent_width=4;
floor_vent_y0=55.5;
floor_vent_length=6;
floor_vent_radius=1;
// Retained SD access datums; old catch cartridge and its rails are removed.
sd_finger_front_y=64.45;
sd_latch_side_y=79.0;
sd_thumb_d=18;
sd_card_exit_y=62.5; // Existing connector reference end, not a moved socket.
sd_card_eject=5; // User-measured protrusion after ejection.
sd_thumb_y=73.52;
sd_thumb_z=sd_z+sqrt(pow(sd_thumb_d/2,2)-pow(sd_thumb_y-(sd_card_exit_y+sd_card_eject),2));


// -------- Frozen calibration and the reconstructed C99 review configuration --------
assert(abs(armor_y1-armor_y0-99)<.00001 && abs(case_y1-case_y0-95)<.00001,
       "99 mm includes the retained 2 mm armor extensions at both Y ends");
assert(abs(case_h-29.15)<.00001 && abs(glass_z-28.15)<.00001,
       "Restore the calibrated flush glass, not the old 36 mm raised shell");
assert(abs(screen_z-20.9)<.00001 && abs(pcb_z-12.3)<.00001 && abs(pcb_z-floor_t-9.9)<.00001,
       "Screen, expansion board and fixed support heights must retain the physical calibration");
assert(abs(screen_z-(pcb_z+pcb_t)-stack_h)<.00001 && stack_h==7,
       "HAT board-to-board free gap remains 7 mm");
assert(abs(glass_z+glass_t-case_h)<.00001 && abs(glass_z-screen_z-7.25)<.00001,
       "Calibrated screen/glass chain changed");
assert(abs((glass_x0+glass_l/2)-(case_x0+case_x1)/2)<.00001 &&
       abs((glass_x0+glass_l/2)-(pcb_x0+pcb_l/2)+2.25)<.00001,
       "Keep the manually centered glass and the -2.25 mm PCB/glass bias");
assert(abs(roof_bottom_z-(glass_z-glass_support))<.00001 && abs(lid_t-2.2)<.00001);
assert(pcb_x0>case_x0+wall && pcb_x0+pcb_l<case_x1-wall && pcb_y0>case_y0+wall);
assert(sma_zs==[18,9,9,9] && sma_labels==["GPS","AM","UAT","ADS-B"]);
assert(abs(sma_mount_effective_t-4.03)<.00001 && abs(sma_mount_inset-1.83)<.00001 &&
       abs(sma_mount_effective_t+sma_outer_nut_t-5.8)<.00001,
       "Keep the measured 1.77 mm external nut in the mounting stack");
assert(sma_nut_af>sma_hole_d && sma_hex_wall_min>0 && sma_shaft_preview_d<sma_hole_d);
for(i=[0:3]) {
    assert(sma_zs[i]-sma_mount_boss_zr>panel_z0 && sma_zs[i]+sma_mount_boss_zr<panel_z1,
           "SMA antirotation boss must stay inside the RF panel");
    assert(sma_xs[i]-sma_mount_boss_d/2>panel_x0 && sma_xs[i]+sma_mount_boss_d/2<panel_x1);
}
assert(sma_metal_rear_y>pcb_y1,"Metal rear datum reaches the board edge");
assert(sma_zs[2]+sma_mount_boss_zr<sd_z-1.75,
       "The UAT boss overlaps the calibrated straight SD slot projection");
assert(sma_section_port>=0 && sma_section_port<4 && floor(sma_section_port)==sma_section_port);
assert(battery_recess==1.2 && speaker_recess==1.2 && abs(battery_z-1.5)<.00001);
assert(battery_pcb_gap>0 && battery_rt1_gap>0 && battery_floor_z>=1.2);
assert(battery_fit>=.3 && battery_corner_r>0 && battery_fit>=battery_corner_r*(1-1/sqrt(2)));
assert(battery_rail_h==4.5 && abs(floor_t+battery_rail_h-6.9)<.00001);
assert(spacer_h==3 && spacer_socket_d==6.0 && spacer_clip_h==2.2 && spacer_clip_slot==.7,
       "H08 spacer: 6.0 mm socket, unchanged support height and claw geometry");
assert(guard_bottom_slot>=.9 && guard_beam_t==1.2 && guard_beam_l==16);
assert(head_seat_z-case_screw_l>case_pilot_z0+1);
assert(armor_end_inner<=glass_x0-fit && armor_mid_inner<armor_end_inner);
for(a=armor_fold_sections) assert(a[4]-a[8]>=armor_front_recess_floor-.00001);
assert(abs(service_y0+service_w-case_y1)<eps && sd_latch_side_y+sd_hook_w+.3<case_y1,
       "Open rear SD access and the relocated side detent must retain their designed bounds");
assert(lid_t-sd_brand_depth>=1.5 && sd_brand_depth==.6 && wall-rf_label_depth>=1.5);
assert(sd_face_style=="brand" || sd_face_style=="grooves" || sd_face_style=="plain");
echo(str("C99 H10 geometry review: armor 144 x 99; core 132 x 95 x ",case_h,
         "; glass seat=",glass_z," PCB bottom=",pcb_z," SMA Z=",sma_zs));
echo(str("SMA metal rear Y=",sma_metal_rear_y," / PCB rear Y=",pcb_y1,
         "; metal axial gap=",sma_metal_rear_y-pcb_y1,
         "; sleeve and coax flexible, no rigid tail collision assumption"));

assert(sd_root_ramp_run==1.2 && rf_root_ramp_run==1.2,
       "Keep the user-approved 1.2 mm root ramps");
assert(abs(rf_y-rf_wing_y0-rf_root_ramp_run)<.00001,
       "Approved RF ramp must keep its 45 degree cross-section");
echo("SD: C99 H06 review 40x23.35 cap; no catch tray; two rigid hinge ears; retained left cam; centered 0.6-deep logo");
assert(abs(sd_hook_top-(sd_review_detent_center_z+sd_review_detent_half_z))<.000001);
assert(abs(sd_review_detent_low_z-roof_bottom_z)<.000001);
assert(abs(sd_review_outer_tab_run-.85)<.000001);

// Legacy inactive helper definitions below are retained for editing history.
// The active v5.2.9 armor modules use only rigid T keys and matching open-top receivers.
// Historical C95 rear-corner latch and matching receiver geometry:
// Retains the existing 16 mm beam, 1.2 mm beam thickness and full carrier width.
// Rear right carrier tip = 83, root = 67. Front right tip = 66 remains unchanged.
// A separate corner hook is placed forward on that carrier so it clears RF wings.

c95_rear_tip = 83;
c95_rear_hook_offset = 4.75;
c95_rear_hook_y0 = c95_rear_tip - c95_rear_hook_offset; // 78.25
c95_rear_hook_y1 = c95_rear_hook_y0 + guard_hook_yw;    // 80.85

// The grey side-wall inner face along the 45 degree rear corner. This is
// derived from the actual outline plus guard recess/gap and support-wall offsets.
// For case_x0=-17, case_y1=84.5, corner=7, inset=1.75, gap=.25, wall=1.8:
// inner_x(y) = y - 89.12598846298.
function c95_corner_inner_x(y) =
    y + case_x0 - (case_y1 - case_corner_cut)
      + sqrt(2) * (guard_inner_inset + guard_gap + guard_wall);

// Preserve the original contact offsets relative to the grey wall inner face:
// straight wall face -13.2; shoulder -12.9 = +.3; tip -11.8 = +1.4.
function c95_hook_shoulder_x(y) = c95_corner_inner_x(y) + .3;
function c95_hook_tip_x(y) = c95_corner_inner_x(y) + 1.4;

module c95_y_loft(ends) {
    // ends contains two equally sized X/Z contours at their actual Y coordinates.
    n = len(ends[0]);
    polyhedron(
        points=concat(ends[0],ends[1]),
        faces=concat(
            [for(j=[1:n-2]) [0,j,j+1]],
            [for(j=[1:n-2]) [n,n+j+1,n+j]],
            [for(j=[0:n-1]) each [
                [j,n+j,n+(j+1)%n],
                [j,n+(j+1)%n,(j+1)%n]
            ]]
        ),convexity=8);
}

module c95_left_rear_corner_hook() {
    y0 = c95_rear_hook_y0;
    y1 = c95_rear_hook_y1;
    // Full-width carrier is unchanged. This trapezoid extends only the bridge
    // to reach the receding grey wall; it overlaps the carrier by .1 mm.
    c95_y_loft([for(y=[y0,y1]) [
        [-15.35,y,guard_beam_z],
        [c95_hook_shoulder_x(y)+.02,y,guard_beam_z],
        [c95_hook_shoulder_x(y)+.02,y,guard_beam_z+guard_beam_t],
        [-15.35,y,guard_beam_z+guard_beam_t]
    ]]);
    // Exact original wedge heights and engagement offsets, sheared along Y.
    c95_y_loft([for(y=[y0,y1]) [
        [c95_hook_shoulder_x(y)-.02,y,guard_beam_z],
        [c95_hook_tip_x(y),y,guard_beam_z],
        [c95_hook_tip_x(y),y,guard_beam_z+.9],
        [c95_hook_shoulder_x(y),y,guard_beam_z+2.0],
        [c95_hook_shoulder_x(y)-.02,y,guard_beam_z+2.0]
    ]]);
}

module c95_left_rear_corner_receiver_cut() {
    y0 = c95_rear_hook_y0-.25;
    y1 = c95_rear_hook_y1+.25;
    x1 = c95_hook_tip_x(c95_rear_hook_y1)+.5;
    // Same Z opening as the original receiver. Extended in X through the
    // rear C-rail, which otherwise blocks the longer corner hook bridge.
    translate([-21,y0,guard_beam_z-.9])
        cube([x1+21,y1-y0,2.4]);
    // Only the inboard portion above the opening is relieved for the hook head.
    // Its outside edge remains .1 inside the wall inner face, preserving the
    // grey-wall shoulder that catches the hook after its spring returns.
    // Upper and lower C-rail load-bearing regions remain continuous in Z.
    c95_y_loft([for(y=[y0,y1]) [
        [c95_corner_inner_x(y)+.1,y,guard_beam_z+1.5],
        [x1,y,guard_beam_z+1.5],
        [x1,y,guard_beam_z+2.25],
        [c95_corner_inner_x(y)+.1,y,guard_beam_z+2.25]
    ]]);
}

module c95_left_rear_corner_receiver_land() {
    // The old rear-relief cut and C-rail can otherwise leave a variable catch
    // setback. Add this to the BASE union before its receiver subtraction.
    // It restores the exact q(y) catch face only along this hook's span.
    // X=-12.2 anchors into the existing grey corner wall / left C-rail.
    // Rear Y80.85 remains .25 mm forward of the RF wing at Y81.10.
    c95_y_loft([for(y=[c95_rear_hook_y0,c95_rear_hook_y1]) [
        [rf_rail_left[0],y,guard_beam_z+1.45],
        [c95_corner_inner_x(y),y,guard_beam_z+1.45],
        [c95_corner_inner_x(y),y,guard_beam_z+3.5],
        [rf_rail_left[0],y,guard_beam_z+3.5]
    ]]);
}

module c95_left_rear_bridge_armor_relief() {
    // Subtract from the fixed armor blank BEFORE adding the carrier and hook.
    // The old flex-zone cut stops at X-14, but the corner armor functional spine
    // reaches inward of that. Without this cut the new bridge welds to that spine.
    x0=-15.55;
    x1=c95_hook_tip_x(c95_rear_hook_y1)+.5;
    translate([x0,c95_rear_hook_y0-.25,guard_beam_z-1])
        cube([x1-x0,guard_hook_yw+.5,5.4]);
}



// ---- Approved integral SW3 button: existing tongue plus square tapered bump ----
// Original tongue dimensions and axial contact datums are retained.
// The old module coordinates below use a local -Y root; pwr_button_pose() mirrors
// every printed window/tongue operation into the approved +Y-root placement.
wall_t = 1.8;
cav_x1 = io_inner_x;
box_x1 = io_outer_x;
led_window_d = 1.3;
led_rim = .7;
pwr_button_style = "integrated";
assert(pwr_button_style=="integrated", "This model uses only the approved integral tongue and bump");
pwr_button_arm_t = 1.2;       // 原弹条厚度，不因凸台另改。
pwr_button_tongue_l = 6.5;    // 原名义长度，不因新位置另改。
pwr_button_tongue_w = 4.0;    // 原舌高。
pwr_button_gap = 1.2;         // 原上、下及自由端活动缝。
pwr_button_win_margin = .75;
pwr_button_root_r = .6;

// Approved 2026-10-26: local square frustum, integral with the existing tongue.
// Height is measured from X108.25 I/O wall, NOT from the armor rim at X118.60.
pwr_button_bump_base = 4.0;
pwr_button_bump_top = 3.4;
pwr_button_bump_h = 1.0;
pwr_button_icon_od = 2.8;
pwr_button_icon_line = .6;
pwr_button_icon_depth = .6;

pl_shaft_d = 3.7;
pl_flange_d = 6.2; pl_flange_t = 1.0; // Original axial datum dependencies; no separate flange is added.
sw3_pcb = [97.882, 47]; // PCB-local X and rear-edge distance; KiCad origin is now (147.882,86).
sw3_btn_proud = 2.85;
sw3_btn_ctr_z = 0.95;
sw3_travel = .20;       // Supplied TS24CA footprint states 0.15 +/- 0.05 mm.
sw3_fit = .2;
sw3_guide = 1.2;        // Original datum dependency; not a new closed guide feature.
sw3_pocket_depth = 2.2;
sw3_bore_in = sw3_guide-sw3_pocket_depth;
sw3_nose_d = 1.2;
sw3_nose_fine_l = 1.6;
sw3_nose = sw3_nose_fine_l+sw3_pocket_depth;
sw3_key_x = pcb_x0+sw3_pcb[0]+sw3_btn_proud;
sw3_tip_x = cav_x1-sw3_bore_in-pl_flange_t-sw3_nose;
sw3_gap = sw3_tip_x-sw3_key_x;
sw3_gap_wc = sw3_tip_x-(sw3_key_x+sw3_fit);
sw3_gap_bc = sw3_tip_x-(sw3_key_x-sw3_fit);
assert(abs(io_outer_x-io_inner_x-wall_t)<.000001);
assert(abs(sw3_y-(pcb_component_y1-sw3_pcb[1]))<.000001 &&
       abs(sw3_z-(pcb_z+pcb_t+sw3_btn_ctr_z))<.000001,
       "SW3 nose must match the approved revised PCB placement");
assert(abs(sw3_tip_x-102.65)<.000001 && abs(sw3_key_x-101.982)<.000001,
       "Keep the original axial contact coordinates and resting gap");
assert(sw3_gap_wc>.1);
pwr_button_z = sw3_z; // Approved coaxial placement, formerly tongue Z11.6 / nose Z14.85.
pwr_button_root_y = sw3_y-(pwr_button_tongue_l-pwr_button_tongue_w/2); // LOCAL before mirroring.
pwr_button_pad_w = pwr_button_tongue_w-.04;
pwr_button_pad_t = pwr_button_arm_t;
pwr_button_pad_y0 = sw3_y-.1;
pwr_button_window_y1 = sw3_y+pwr_button_tongue_w/2+pwr_button_win_margin; // LOCAL before mirroring.
pwr_button_pad_y1 = pwr_button_window_y1-pwr_button_gap;
pwr_button_back_x = box_x1-pwr_button_pad_t;
pwr_button_win_z = [pwr_button_z-pwr_button_tongue_w/2-pwr_button_gap,
                    pwr_button_z+pwr_button_tongue_w/2+pwr_button_gap];
// Actual shell coordinates, after pwr_button_pose(). Use these for checks and echo.
pwr_button_actual_win_y = [2*sw3_y-pwr_button_window_y1,2*sw3_y-pwr_button_root_y];
pwr_button_fixed_root_y = 2*sw3_y-pwr_button_root_y;
pwr_button_free_y = 2*sw3_y-pwr_button_pad_y1;
pwr_button_led_ribs = [for(ly=led_ys)
    if(led_z+led_window_d/2>pwr_button_win_z[0] && led_z-led_window_d/2<pwr_button_win_z[1])
        max(pwr_button_actual_win_y[0]-ly,ly-pwr_button_actual_win_y[1])-led_window_d/2];
assert(len(pwr_button_led_ribs)==0 || min(pwr_button_led_ribs)>=led_rim,
       "Actual mirrored button window must keep the existing LED wall margin");
assert(pwr_button_gap>0 && pwr_button_gap<1.5 && pwr_button_win_margin>0);
assert(pwr_button_arm_t>0 && pwr_button_arm_t<wall_t);
assert(pwr_button_bump_base==4 && pwr_button_bump_top==3.4 && pwr_button_bump_h==1);
assert(pwr_button_icon_od==2.8 && pwr_button_icon_line==.6 && pwr_button_icon_depth==.6);
assert(sw3_y==25 && led_ys==[35,31] && pwr_button_z==sw3_z);
assert(abs(pwr_button_actual_win_y[0]-22.25)<.000001 && abs(pwr_button_actual_win_y[1]-29.5)<.000001);
assert(abs(pwr_button_win_z[0]-11.65)<.000001 && abs(pwr_button_win_z[1]-18.05)<.000001);
assert(sw3_y-pwr_button_bump_base/2-pwr_button_actual_win_y[0]>.7);
echo(str("v5.2.9 PWR: axis Y/Z=",sw3_y,"/",sw3_z,
         "; root Y=",pwr_button_fixed_root_y,"; window Y=",pwr_button_actual_win_y,
         "; window Z=",pwr_button_win_z,"; LED rib=",min(pwr_button_led_ribs),
         "; bump base/top/height=",pwr_button_bump_base,"/",pwr_button_bump_top,"/",pwr_button_bump_h,
         "; icon OD/line/depth=",pwr_button_icon_od,"/",pwr_button_icon_line,"/",pwr_button_icon_depth,
         "; rest gap=",sw3_gap,". Integral tongue; no new return/captive parts or hard stop."));

module pwr_button_pose() { translate([0,2*sw3_y,0]) mirror([0,1,0]) children(); }
module pwr_button_face_plane(x,l) {
    translate([x,sw3_y,sw3_z]) rotate([90,0,90]) linear_extrude(l) children();
}
module pwr_button_power_symbol() {
    ro=pwr_button_icon_od/2; ri=ro-pwr_button_icon_line; rm=(ro+ri)/2;
    union() {
        // Approved widened opening: nominal minimum end-to-stem clearance ~0.434 mm.
        polygon(concat([for(i=[0:64]) let(a=160+220*i/64) [ro*cos(a),ro*sin(a)]],
                       [for(i=[64:-1:0]) let(a=160+220*i/64) [ri*cos(a),ri*sin(a)]]));
        for(a=[160,380]) translate([rm*cos(a),rm*sin(a)]) circle(d=pwr_button_icon_line,$fn=32);
        hull() for(z=[.1,rm]) translate([0,z]) circle(d=pwr_button_icon_line,$fn=32);
    }
}
module pwr_button_bump(stroke=0) {
    translate([-stroke,0,0]) difference() {
        hull() {
            pwr_button_face_plane(io_outer_x-.01,.01) square(pwr_button_bump_base,center=true);
            pwr_button_face_plane(io_outer_x+pwr_button_bump_h-.01,.01) square(pwr_button_bump_top,center=true);
        }
        pwr_button_face_plane(io_outer_x+pwr_button_bump_h-pwr_button_icon_depth,pwr_button_icon_depth+.02)
            pwr_button_power_symbol();
    }
}

module rrect(l, w, r) { offset(r = r) offset(r = -r) square([l, w]); }
module pwr_button_window() {
    // 切去原墙，再补回中央实心薄舌；固定端整边埋入原墙0.3mm。
    translate([cav_x1-.01,pwr_button_root_y,pwr_button_z-pwr_button_tongue_w/2-pwr_button_gap])
        cube([wall_t+.02,pwr_button_window_y1-pwr_button_root_y,pwr_button_tongue_w+2*pwr_button_gap]);
}
module pwr_button_moving(stroke=0) {
    translate([-stroke,0,0]) {
        // 舌端与整片薄舌真实重叠；中央没有孔，也不再使用双长连接条。
        translate([pwr_button_back_x,sw3_y,pwr_button_z]) rotate([0,90,0]) rotate([0,0,90])
            linear_extrude(pwr_button_pad_t)
                translate([-.1,-pwr_button_pad_w/2])
                    rrect(pwr_button_pad_y1-sw3_y+.1,pwr_button_pad_w,.6);
        // 末端1.6mm保持φ1.2，避免扫到扩展板；粗颈与按压面重叠。
        translate([sw3_tip_x,sw3_y,sw3_z]) rotate([0,90,0])
            cylinder(d=sw3_nose_d,h=sw3_nose_fine_l+.01);
        // 保留原裁切公式；同轴后粗颈在窗口内完整通过，不新增小耳座。
        intersection() {
            translate([sw3_tip_x+sw3_nose_fine_l,sw3_y,sw3_z]) rotate([0,90,0])
                cylinder(d=pl_shaft_d,h=pwr_button_back_x-sw3_tip_x-sw3_nose_fine_l+.3);
            translate([sw3_tip_x,sw3_y-3,floor_t])
                cube([10,6,pwr_button_win_z[1]-.1-floor_t]);
        }
    }
}
function pwr_arm_u(y)=max(0,min(1,(y-pwr_button_root_y)/(sw3_y-pwr_button_root_y)));
function pwr_arm_dx(y,stroke)=stroke*pow(pwr_arm_u(y),2)*(3-2*pwr_arm_u(y));
function pwr_arm_half_w(y)=pwr_button_tongue_w/2+
    (y<=pwr_button_root_y ? pwr_button_root_r :
     y>=pwr_button_root_y+pwr_button_root_r ? 0 :
     pwr_button_root_r-sqrt(pow(pwr_button_root_r,2)-pow(y-pwr_button_root_y-pwr_button_root_r,2)));
module pwr_button_flexures(stroke=0) {
    // 连续实心截面、固定根部位移为零；三次曲线仅是几何包络，非材料仿真。
    ys=concat([pwr_button_root_y-.3],
        [for(i=[0:16]) pwr_button_root_y+pwr_button_root_r*i/16],
        [for(i=[1:32]) pwr_button_root_y+pwr_button_root_r+
            (sw3_y+.6-pwr_button_root_y-pwr_button_root_r)*i/32]);
    n=len(ys);
    pts=[for(y=ys) for(q=[[0,-1],[1,-1],[1,1],[0,1]])
        [box_x1-pwr_button_arm_t+q[0]*pwr_button_arm_t-pwr_arm_dx(y,stroke),
         y,pwr_button_z+q[1]*pwr_arm_half_w(y)]];
    faces=concat([[0,1,2,3]],
        [for(i=[0:n-2]) for(j=[0:3])
            [4*i+j,4*(i+1)+j,4*(i+1)+(j+1)%4,4*i+(j+1)%4]],
        [[4*(n-1)+3,4*(n-1)+2,4*(n-1)+1,4*(n-1)]]);
    polyhedron(points=pts,faces=[for(f=faces) [for(j=[len(f)-1:-1:0]) f[j]]],convexity=4);
}
// ---- End approved integral SW3 button ----

module rr2(l,w,r) { offset(r=r) offset(delta=-r) square([l,w]); }
module rr3(p,s,r) { translate(p) linear_extrude(s[2]) rr2(s[0],s[1],r); }
module outline(inset=0) {
    offset(delta=-inset) polygon([
        [case_x0+case_corner_cut,case_y0], [case_x1-case_corner_cut,case_y0],
        [case_x1,case_y0+case_corner_cut], [case_x1,case_y1-case_corner_cut],
        [case_x1-case_corner_cut,case_y1], [case_x0+case_corner_cut,case_y1],
        [case_x0,case_y1-case_corner_cut], [case_x0,case_y0+case_corner_cut]
    ]);
}
module envelope_outline(z0,h,inset=0) { translate([0,0,z0]) linear_extrude(h) outline(inset); }
module cy(d,h) { rotate([-90,0,0]) cylinder(d=d,h=h); }
module cx(d,h) { rotate([0,90,0]) cylinder(d=d,h=h); }
module x_slot(x,y,z,w,h,length,r=1.5) {
    translate([x,y-w/2,z-h/2]) rotate([90,0,90]) linear_extrude(length) rr2(w,h,min(r,min(w,h)/2-.01));
}
module io_recess() {
    x_slot(io_outer_x,28,17.75,42,20.2,armor_x1-io_outer_x+1,2.5);
}
module io_cuts() {
    // H06: remove P4/display USB H1 opening at Y37.81 / Z19.8.
    // Mapping is inferred from the glass-based H1 datum and display-PCB height;
    // the expansion-board J4 opening at Y15 / Z15.5 is retained below.
    x_slot(100,j4_y,j4_z,usb_w,usb_h,18,1.5);
    pwr_button_pose() pwr_button_window(); // Approved +Y-root placement.
    for(y=led_ys) translate([100,y,led_z]) cx(1.3,18);
}
module grey_top_clipper() {
    union() {
        envelope_outline(-.01,skirt_z0+.01);
        envelope_outline(skirt_z0-.02,case_h-skirt_z0+.04,step_inset);
    }
}
module io_wall() {
    intersection() {
        grey_top_clipper();
        union() {
            translate([io_inner_x,6.5,floor_t-.01]) cube([io_outer_x-io_inner_x,43,split_z-floor_t+.01]);
            translate([io_inner_x,6.5,floor_t-.01]) cube([case_x1-io_inner_x,2,split_z-floor_t+.01]);
            translate([io_inner_x,47.5,floor_t-.01]) cube([case_x1-io_inner_x,2,split_z-floor_t+.01]);
        }
    }
}
module lower_blank() {
    difference() {
        union() {
            envelope_outline(0,skirt_z0);
            envelope_outline(skirt_z0-.02,split_z-skirt_z0+.02,step_inset);
        }
        envelope_outline(floor_t,split_z-floor_t+.1,wall);
        translate([rf_rail_left[0],rf_y-.01,floor_t]) cube([rf_rail_right[1]-rf_rail_left[0],wall+.2,split_z-floor_t+.2]);
        io_recess();
    }
}
module pockets_and_mount_holes() {
    rr3([battery_xy[0]-battery_size[0]/2-battery_fit,battery_xy[1]-battery_size[1]/2-battery_fit,battery_floor_z],
        [battery_size[0]+2*battery_fit,battery_size[1]+2*battery_fit,battery_recess+.1],battery_corner_r);
    rr3([speaker_xy[0]-13-.3,speaker_xy[1]-13-.3,floor_t-speaker_recess],[26.6,26.6,speaker_recess+.1],.8);
    for(p=mounts) {
        translate([p[0],p[1],-.01]) cylinder(d=screw_d,h=pcb_z+.02);
        translate([p[0],p[1],-.01]) cylinder(d=5.6,h=1.41);
    }
    for(x=[-3.6,0,3.6]) for(y=[-7.2,-3.6,0,3.6,7.2]) translate([speaker_xy[0]+x,speaker_xy[1]+y,-.01]) cylinder(d=2,h=floor_t+.02);
}
// ---- 侧护边与灰壳的共同坐标；所有凹位对X侧插的完整扫掠敞开 ----
module mirror_lr() { translate([case_x0+case_x1,0,0]) mirror([1,0,0]) children(); }
module left_guard_sweep_xy(rear_relief=false) {
    difference() {
        translate([-60,case_y0-1]) square([51,case_w+2]);
        outline(guard_inner_inset);
        if(rear_relief) translate([guard_relief_x,guard_relief_y]) square([150,25]);
    }
}
module left_guard_recess_xy(rear_relief=false) { offset(delta=guard_gap) left_guard_sweep_xy(rear_relief); }
module side_recess_xy(rear_relief=false) {
    left_guard_recess_xy(rear_relief);
    mirror_lr() left_guard_recess_xy(rear_relief);
}
module side_guard_recesses() {
    translate([0,0,guard_bottom-guard_gap]) linear_extrude(guard_relief_top-guard_bottom+2*guard_gap) side_recess_xy(true);
    translate([0,0,guard_relief_top]) linear_extrude(case_h-guard_relief_top+.1) side_recess_xy(false);
}
module side_support_wall_xy(rear_relief=false) {
    intersection() {
        outline();
        difference() {
            offset(delta=guard_wall) side_recess_xy(rear_relief);
            side_recess_xy(rear_relief);
        }
    }
}
module side_support_walls(z0,z1) {
    if(z0<guard_relief_top) translate([0,0,z0]) linear_extrude(min(z1,guard_relief_top)-z0) side_support_wall_xy(true);
    if(z1>guard_relief_top) translate([0,0,max(z0,guard_relief_top)-.01]) linear_extrude(z1-max(z0,guard_relief_top)+.01) side_support_wall_xy(false);
}
module left_guard_receiver_cut(tip) {
    translate([-21,tip-3-.25,13.1]) cube([10,guard_hook_yw+.5,2.4]);
}
module guard_receiver_windows() {
    for(yc=armor_key_left_ys) armor_key_receiver_local(yc);
    for(yc=armor_key_right_ys) mirror_lr() armor_key_receiver_local(yc);
    h09_right_lower_key_pose() armor_key_receiver_local(0);
}
module left_guide_receiver_cut(g) {
    translate([-21,g[0]-.25,g[1]-.25]) cube([10,4.5,2.5]);
}
module guard_guide_receivers() {
    // Former lateral guide windows are closed; rigid T keys locate each armor.
    // H09 keeps the two right-side keys and adds the front-facing lower key.
}
module rf_c_rails() {
    intersection() {
        envelope_outline(floor_t,split_z-floor_t);
        difference() {
            union() {
                translate([rf_rail_left[0],rf_y-3.45,floor_t-.01]) cube([rf_rail_left[1]-rf_rail_left[0],5.65,split_z-floor_t+.01]);
                translate([rf_rail_right[0],rf_y-3.45,floor_t-.01]) cube([rf_rail_right[1]-rf_rail_right[0],5.65,split_z-floor_t+.01]);
            }
            translate([rf_wing_x0-.25,rf_wing_y0-.25,floor_t]) cube([3.2,1.9,split_z+1]);
            translate([panel_x1-.3,rf_wing_y0-.25,floor_t]) cube([3.15,1.9,split_z+1]);
        }
    }
}
module battery_rail() {
    if(battery_rail_enabled) {
        // Inner outline is exactly the existing battery recess:65.6x54.6,R0.8.
        ix=battery_xy[0]-battery_size[0]/2-battery_fit;
        iy=battery_xy[1]-battery_size[1]/2-battery_fit;
        il=battery_size[0]+2*battery_fit;
        iw=battery_size[1]+2*battery_fit;
        gap_y=iy+battery_corner_r+battery_wire_gap_offset;
        embed=.02;
        cut_eps=.03;
        assert(battery_rail_t>0 && battery_rail_h>0,
               "Battery rail thickness/height must be positive");
        assert(floor_t+battery_rail_h<pcb_z,
               "Battery rail reaches the PCB support plane");
        assert(battery_wire_gap_w>0 && battery_wire_gap_offset>=0 &&
               gap_y+battery_wire_gap_w<=iy+iw-battery_corner_r,
               "Battery wire gap must stay on the right straight rail");
        difference() {
            // Outward offset preserves1.2mm wall thickness around rounded corners.
            rr3([ix-battery_rail_t,iy-battery_rail_t,floor_t-embed],
                [il+2*battery_rail_t,iw+2*battery_rail_t,battery_rail_h+embed],
                battery_corner_r+battery_rail_t);
            // This cutter opens the entire rail height; the old shallow-pocket
            // cutter alone only reaches Z2.5 and must not form a solid pedestal.
            rr3([ix,iy,floor_t-cut_eps],
                [il,iw,battery_rail_h+2*cut_eps],battery_corner_r);
            // Right/lower exit = X+ USB side, near Y- screen end.
            // Default opening Y-1.5..4.5, X75.4..76.6, Z2.4..6.9.
            // Cut only the rail: no extra groove through the remaining base floor.
            translate([ix+il-cut_eps,gap_y,floor_t-cut_eps])
                cube([battery_rail_t+2*cut_eps,battery_wire_gap_w,
                      battery_rail_h+2*cut_eps]);
        }
    }
}

module base_shell_without_button() {
    difference() {
        union() {
            lower_blank();
            difference() { io_wall(); io_recess(); }
            for(p=mounts) translate([p[0],p[1],floor_t-.02]) cylinder(d=boss_d,h=pcb_z-floor_t+.02);
            for(p=case_mounts) intersection() { grey_top_clipper(); translate([p[0],p[1],floor_t-.02]) cylinder(d=case_boss_d,h=split_z-floor_t+.02); }
            rf_c_rails();
            armor_receiver_bodies();
            side_support_walls(floor_t,split_z);
            battery_rail();
        }
        pockets_and_mount_holes(); io_cuts(); io_recess();
        floor_vent_cuts();
        for(p=case_mounts) translate([p[0],p[1],case_pilot_z0]) cylinder(d=case_pilot_d,h=split_z-case_pilot_z0+.1);
        translate([rf_wing_x0-.25,rf_wing_y0-.25,floor_t]) cube([3.2,1.9,split_z+1]);
        translate([panel_x1-.3,rf_wing_y0-.25,floor_t]) cube([3.15,1.9,split_z+1]);
        side_guard_recesses(); guard_receiver_windows(); guard_guide_receivers();
    }
}

// H06 local SMA end-panel locating features, reviewed separately from core datums.
// The two side tongues belong to the SMA panel, NOT the screen/front frame.
h06_side_locator_xs=[13.5,75.5]; // gaps GPS/AM and UAT/ADS-B
h06_side_tongue_w=6;
h06_side_tongue_y0=83.9;
h06_side_tongue_z0=4.15;
h06_side_tongue_h=3.2;
h06_locator_fit=.25; // clearance per mating face, no change to existing fit
h06_receiver_wall=1.6;
h06_receiver_floor_top=3.9;
h06_receiver_top=7.6;
h06_receiver_root_run=1.6;
h06_center_locator_x=42.5; // AM/UAT gap; earlier central-support probe
h06_center_shoulder_w=10;
h06_center_key_w=6;
h06_center_shoulder_front_y=83.5;
h06_center_shoulder_rear_y=86.05;
h06_center_key_rear_y=86.85;
h06_center_top=7.4;
h06_center_key_chamfer=.6;


// H07: four independent top-edge load paths; all coordinates are assembly mm.
h07_upper_locator_xs=[13.5,36.5,65.5,91.5];
h07_upper_tongue_w=6.0;
h07_upper_tongue_y0=83.9;
h07_upper_tongue_z0=21.15;
h07_upper_tongue_z1=split_z; // 24.15, flush with the ORIGINAL panel top.
h07_upper_stop_w=6.5;
h07_upper_fit=.25;
h07_upper_stop_face_y=h07_upper_tongue_y0-h07_upper_fit; // 83.65
h07_upper_stop_t=1.6;
h07_upper_stop_y0=h07_upper_stop_face_y-h07_upper_stop_t; // 82.05
h07_upper_stop_z0=20.90;
h07_upper_root_run=1.6;

assert(h07_upper_tongue_z1==24.15 && h07_upper_tongue_z0==21.15);
assert(h07_upper_stop_w>=h07_upper_tongue_w+2*h07_upper_fit);
assert(h07_upper_stop_z0>=20.65+h07_upper_fit,
       "H07 receiver must clear the unchanged B-tray top");
assert(h07_upper_locator_xs[1]-h07_upper_stop_w/2>32.70,
       "Do not bridge the original SD-door flexure slot");
assert(h07_upper_locator_xs[2]+h07_upper_stop_w/2<70.35,
       "Keep the original SD hinge bridge clear");

module h07_upper_tongues() {
    // 0.02 mm positive root overlap, with the established panel inner surface.
    for(xc=h07_upper_locator_xs)
        translate([xc-h07_upper_tongue_w/2,h07_upper_tongue_y0,
                   h07_upper_tongue_z0])
            cube([h07_upper_tongue_w,rf_y+eps-h07_upper_tongue_y0,
                  h07_upper_tongue_z1-h07_upper_tongue_z0]);
}

module h07_upper_stop(xc) {
    // A broad flat compression face resists -Y panel pressure. Open sides and
    // bottom allow frame removal and SD rotation without trapped side cheeks.
    translate([xc-h07_upper_stop_w/2,h07_upper_stop_y0,h07_upper_stop_z0])
        cube([h07_upper_stop_w,h07_upper_stop_t,
              roof_bottom_z+eps-h07_upper_stop_z0]);
    // Nominal 1.6 x 1.6 mm root gusset embeds into the unchanged roof by eps.
    h06_x_prism(xc-h07_upper_stop_w/2,xc+h07_upper_stop_w/2,[
        [h07_upper_stop_y0-h07_upper_root_run,roof_bottom_z+eps],
        [h07_upper_stop_y0+eps,roof_bottom_z+eps],
        [h07_upper_stop_y0+eps,roof_bottom_z-h07_upper_root_run],
        [h07_upper_stop_y0,roof_bottom_z-h07_upper_root_run]
    ]);
}

module h07_frame_upper_stops() {
    for(i=[0,3]) h07_upper_stop(h07_upper_locator_xs[i]);
}
module h07_door_upper_stops() {
    for(i=[1,2]) h07_upper_stop(h07_upper_locator_xs[i]);
}

module base_body() {
    // Apply all shell cuts first, then add the posed tongue/nose and approved bump.
    // They remain one printable base component; the I/O recess must not erase them.
    union() {
        base_shell_without_button();
        h06_locator_base();
        h09_rear_corner_webs();
        h10_c_slot_corner_and_root_supports();
        pwr_button_pose() pwr_button_moving();
        pwr_button_pose() pwr_button_flexures();
        pwr_button_bump();
    }
}
module glass_cuts() {
    rr3([glass_x0-fit,glass_y0-fit,glass_z],[glass_l+2*fit,glass_w+2*fit,case_h-glass_z+.2],glass_r+fit);
    rr3([glass_x0+glass_support,glass_y0+glass_support,split_z-3],[glass_l-2*glass_support,glass_w-2*glass_support,case_h-split_z+3.2],max(.1,glass_r-glass_support));
}
module service_hole() {
    // Full rear edge is open when the cap is removed. A 1.21 mm nominal screen-side top rim remains.
    rr3([service_x0-service_gap,service_y0-service_gap,roof_bottom_z],
        [service_l+2*service_gap,service_w+2*service_gap,lid_t+.2],service_r+service_gap);
    // Below the roof, expose the ejected card edge without moving the glass seat or SD socket.
    translate([service_x0+1.25,sd_finger_front_y,split_z-3])
        cube([service_l-2.5,case_y1+1-sd_finger_front_y,roof_bottom_z-split_z+3.02]);
    // The upper throat flares below the retained top lip. Print-facing overhang is under 45 degrees.
    translate([service_x0+3.5,0,0]) rotate([90,0,90])
        linear_extrude(service_l-7)
            polygon([[sd_finger_front_y,roof_bottom_z-.02],
                     [service_y0-service_gap,case_h+.02],
                     [case_y1+1,case_h+.02],[case_y1+1,roof_bottom_z-.02]]);
    // Tiny rounded relief at the front throat matches the explicit 18 mm fingertip envelope.
    intersection() {
        sd_thumb_reference();
        translate([sd_x-9.1,sd_finger_front_y,roof_bottom_z-.02])
            cube([18.2,2,case_h-roof_bottom_z+.04]);
    }
}
module shoulder_surface_grooves() {
    // Center both shoulder ornaments on the SD lid; restore the continuous screen-side rim.
    for(x=[-3,81]) {
        rr3([x+.25,shoulder_groove_y0+.25,case_h-shoulder_groove_depth],
            [shoulder_groove_l-.5,shoulder_groove_w-.5,shoulder_groove_depth+.12],1.6);
        hull() {
            rr3([x+.25,shoulder_groove_y0+.25,case_h-.25],[shoulder_groove_l-.5,shoulder_groove_w-.5,.01],1.6);
            rr3([x,shoulder_groove_y0,case_h+.02],[shoulder_groove_l,shoulder_groove_w,.08],1.85);
        }
    }
}
module rf_label_cuts() {
    // On the actual exterior RF face; labels do not cut into the shortened SD lid.
    // User reading view: screen side (+Z) below, back side (-Z) above, +X to the right.
    // Rotate each label 180 degrees at its existing anchor; engraving still cuts inward along -Y.
    if(engrave_rf_labels) for(i=[0:3])
        translate([sma_xs[i],case_y1+.02,i==0?9:18])
            rotate([90,0,0]) mirror([0,1,0]) linear_extrude(rf_label_depth+.04)
                text(sma_labels[i],size=rf_label_size,font=rf_label_font,halign="center",valign="center");
}
module front_outer_chamfer_cut() {
    difference() {
        envelope_outline(case_h-front_edge_chamfer,front_edge_chamfer+.1);
        hull() {
            envelope_outline(case_h-front_edge_chamfer-.01,.01);
            envelope_outline(case_h+.02,.01,front_edge_chamfer+.03);
        }
    }
}
module frontplate_fastener_cuts() {
    for(p=case_mounts) {
        translate([p[0],p[1],split_z-.1]) cylinder(d=2.9,h=case_h-split_z+.2);
        translate([p[0],p[1],head_seat_z]) cylinder(d=case_head_d,h=case_h-head_seat_z+.2);
    }
}
// Adopted repair: 45-degree outside-tongue ramp in assembly Y/Z.
// The 0.02 downward overlap lies inside the original tongue. Nominal visible slope and tip stay.
// Nominal triangle ends at Y65.55/Z27.60. Extend its buried end to Y65.57/Z27.62
// inside the existing root and cover, avoiding a coincident edge at the old root Y65.55.
// This also closes the original CGAL-quantized root sliver (~0.0000153 mm in Y).
// x_clear / y_shift are used only by the matching receiver cutter.
module sd_outer_tab_print_ramps(x_clear=0,y_shift=0) {
    y0=service_y0-sd_tab_projection;
    y1=service_y0+.05+eps;
    z0=roof_bottom_z-.2;
    for(x=sd_tab_xs) translate([x-x_clear,y_shift,0]) rotate([90,0,90])
        linear_extrude(height=sd_tab_w+2*x_clear,convexity=8)
            polygon([[y0,z0-eps],[y1,z0-eps],
                     [y1,z0+(y1-y0)],[y0,z0]]);
}

// Adopted repair: reversible cam detent, not the old flat-shoulder retaining hook.
// Both 45-degree flanks are tied to the unchanged outer projection and center.
// Its bottom is clipped to Z26.95 because the original receiver floor is Z26.90;
// the untrimmed Z26.78 generating tip would intersect the backing ledge.
module sd_review_reversible_detent() {
    // Two 45-degree cam faces, printed from the continuous lid face; no flat projecting shelf.
    x0=service_x0+.02;zc=sd_review_detent_center_z;
    translate([0,sd_latch_side_y+sd_hook_w,0]) rotate([90,0,0])
        linear_extrude(sd_hook_w,convexity=8)
            polygon([[x0,roof_bottom_z],[x0-.17,roof_bottom_z],
                     [x0-.72,zc],[x0,zc+sd_review_detent_half_z]]);
}

module sd_fixed_receivers() {
    // Keep the original pocket extents and floors. Only relieve its roof for the new outer ramp.
    for(x=sd_tab_xs) translate([x-.25,service_y0-sd_tab_projection-.25,roof_bottom_z-1.5]) cube([sd_tab_w+.5,sd_tab_projection+1.75,1.5]);
    // Same .25 plan clearance, applied along the insertion direction; no slot-center relocation.
    sd_outer_tab_print_ramps(fit,-fit);
}
module sd_snap_receiver() {
    // Side-facing cam pocket; the rear edge stays accessible to the user's fingernail.
    translate([service_x0-1.35,sd_latch_side_y-.3,roof_bottom_z-.05])
        cube([1.65,sd_hook_w+.6,1.15]);
}
// Continue the calibrated lower I/O wall up to the existing front roof.
// The lower face stays at split_z: no intrusion below the established shell seam.
// eps only overlaps the existing roof, and is not additional external height.
module front_io_gap_closure() {
    translate([io_inner_x,6.5,split_z])
        cube([io_outer_x-io_inner_x,43,roof_bottom_z-split_z+eps]);
}

module h05_bezel_original() {
    difference() {
        intersection() {
            envelope_outline(split_z-2,case_h-split_z+2.1,shell_top_inset);
        union() {
            difference() {
                envelope_outline(split_z,case_h-split_z,shell_top_inset);
                envelope_outline(split_z-.01,roof_bottom_z-split_z+.01,wall);
            }
            difference() {
                envelope_outline(split_z-1.8,roof_bottom_z-split_z+1.82,wall+fit);
                envelope_outline(split_z-1.81,roof_bottom_z-split_z+1.85,wall+fit+1.2);
                translate([case_x0-1,rf_y-3.45-fit,split_z-2]) cube([case_l+2,3.45+fit+wall+.2,8]);
                translate([io_inner_x-.1,5.5,split_z-2]) cube([12,45,8]);
                translate([0,0,split_z-2.01]) linear_extrude(6)
                    offset(delta=guard_wall+fit) side_recess_xy(true);
            }
            side_support_walls(split_z,case_h);
            front_io_gap_closure();
            
            frontplate_root_reinforcement();
            armor_bezel_caps();
            for(p=case_mounts) translate([p[0],p[1],split_z]) cylinder(d=case_boss_d,h=case_h-split_z);
            rr3([service_x0-1.5,service_y0-1.5,roof_bottom_z-1.2],[service_l+3,service_w+3,1.22],service_r+1.5);
            translate([rf_frame_clamp_x0,rf_y-1.35,split_z]) cube([rf_frame_clamp_x1-rf_frame_clamp_x0,1.6,roof_bottom_z-split_z+eps]);
        }
        }
        glass_cuts(); service_hole(); shoulder_surface_grooves(); front_outer_chamfer_cut();
        io_recess(); io_cuts(); frontplate_fastener_cuts();
        sd_snap_receiver();
        
        side_guard_recesses();
    }
}
module sd_lid_fixed_tabs() {
    for(x=sd_tab_xs) {
        translate([x,service_y0-sd_tab_projection,roof_bottom_z-1.2]) cube([sd_tab_w,sd_tab_projection+1.0,1.0]);
        translate([x,service_y0+.05,roof_bottom_z-1.2]) cube([sd_tab_w,1.2,1.22]);
    }
}
// Approved v5.2.7: grow the rigid root inward; the fitting tongue is unchanged.
// Visible ramp: inward 1.2 x height 1.2 x original width 4 mm, 45 degrees.
// The 0.02 Boolean overlap uses existing eps and stays inside the original solids.
module sd_fixed_tab_root_ramps() {
    root_y = service_y0 + .05 + 1.2;
    root_z = roof_bottom_z - 1.2;
    for(x=sd_tab_xs) translate([x,0,0]) rotate([90,0,90])
      linear_extrude(height=sd_tab_w,convexity=8)
        polygon([
            [root_y-eps,root_z],
            [root_y,root_z],
            [root_y+sd_root_ramp_run,roof_bottom_z],
            [root_y+sd_root_ramp_run,roof_bottom_z+eps],
            [root_y-eps,roof_bottom_z+eps]
        ]);
}

module sd_lid_beam_slots() {
    // Exact .7 x16.3 bounds retained; hull avoids offset-eroded empty geometry.
    translate([service_x0+sd_beam_t,service_y0+1,roof_bottom_z-.1])
        linear_extrude(lid_t+.2,convexity=4)
            hull() {
                translate([.35,.35]) circle(r=.35);
                translate([.35,16.3-.35]) circle(r=.35);
            }
    translate([service_x0-.1,service_y0+17.05,roof_bottom_z-.1])
        cube([sd_beam_t+.9,.7,lid_t+.2]);
}
module hook_y_positive(x,y,z,w,depth,height) {
    polyhedron(points=[[x,y,z],[x+w,y,z],[x,y,z+height],[x+w,y,z+height],[x,y+depth,z+height],[x+w,y+depth,z+height]],faces=[[0,2,4],[1,5,3],[0,1,3,2],[2,3,5,4],[0,4,5,1]]);
}
module h05_lid_original() {
    union() {
        difference() {
            union() {
                rr3([service_x0,service_y0,roof_bottom_z],[service_l,service_w,lid_t],service_r);

                sd_review_reversible_detent();
                // Broad rear skirt closes the newly open rear access edge above the unchanged RF panel.
                translate([service_x0+2.25,rf_y+fit,split_z+fit])
                    cube([service_l-4.5,wall-fit,roof_bottom_z-split_z-fit+eps]);
            }
            sd_lid_beam_slots();
            if(sd_face_style=="grooves") for(y=[service_y0+9.5,service_y0+13.5])
                rr3([sd_x-sd_groove_l/2,y,case_h-sd_groove_depth],
                    [sd_groove_l,sd_groove_w,sd_groove_depth+.1],.85);
            if(sd_face_style=="brand") sd_brand_cuts();
            // Rear nail notch: open at the bottom of the skirt, with no hole into the screen rim.
            translate([sd_x-4,rf_y+fit-.05,split_z+fit-.05]) cube([8,wall+.1,1.35]);
        }

    }
}

// SD branding is centered on the current rigid lid, clear of the side flexure.
module sd_brand_art_2d() {
    // Recenter both marks on the 23.35 mm review cover; original X positions, widths and depth stay.
    translate([service_x0+9,service_y0+service_w/2]) pilot_kit_logo_2d(sd_logo_width,sd_logo_variant);
    translate([service_x0+28.1,service_y0+service_w/2]) pilot_kit_wordmark_2d(sd_wordmark_width);
}
module sd_brand_cuts() {
    translate([0,0,case_h-sd_brand_depth])
        linear_extrude(sd_brand_depth+.1,convexity=12) sd_brand_art_2d();
}

// The original seat is integral with the RF panel; it is not a separate loose spacer.
module sma_mount_bosses() {
    for(i=[0:3]) translate([sma_xs[i],sma_socket_y,sma_zs[i]]) rotate([-90,0,0])
        cylinder(d=sma_mount_boss_d,h=sma_mount_inset+sma_nut_depth+.01,$fn=6);
}
module sma_mount_cuts() {
    for(i=[0:3]) {
        translate([sma_xs[i],sma_socket_y-.01,sma_zs[i]]) cy(sma_hole_d,wall+sma_mount_inset+sma_nut_depth+.02);
        translate([sma_xs[i],sma_socket_y-.01,sma_zs[i]]) rotate([-90,0,0])
            cylinder(d=sma_nut_socket_d,h=sma_nut_depth+.01,$fn=6);
    }
}
// Approved v5.2.7: continuous inner wing-root ramps, 1.2 x 1.2 mm, 45 degrees.
// Original wing insertion envelope and SMA holes, hex sockets, and seat stack stay unchanged.
module rf_wing_root_ramps() {
    translate([0,0,panel_z0]) linear_extrude(panel_z1-panel_z0) {
        // The visible diagonal passes through (panel_x0, rf_wing_y0)
        // and (panel_x0+1.2, rf_y); overlaps lie inside the existing wing/panel.
        polygon([[panel_x0-eps,rf_wing_y0+eps],
                 [panel_x0-eps,rf_y+eps],
                 [panel_x0+rf_root_ramp_run+eps,rf_y+eps],
                 [panel_x0+eps,rf_wing_y0+eps]]);
        polygon([[panel_x1+eps,rf_wing_y0+eps],
                 [panel_x1-eps,rf_wing_y0+eps],
                 [panel_x1-rf_root_ramp_run-eps,rf_y+eps],
                 [panel_x1+eps,rf_y+eps]]);
    }
}

module h06_rf_panel_unmodified() {
    union() {
        difference() {
            union() {
                translate([panel_x0,rf_y,panel_z0]) cube([panel_x1-panel_x0,wall,panel_z1-panel_z0]);
                translate([rf_wing_x0,rf_wing_y0,panel_z0]) cube([panel_x0-rf_wing_x0+.02,1.4,panel_z1-panel_z0]);
                translate([panel_x1-.02,rf_wing_y0,panel_z0]) cube([rf_wing_x1-panel_x1+.02,1.4,panel_z1-panel_z0]);
                sma_mount_bosses();
            }
            sma_mount_cuts(); rf_label_cuts();
        }
        rf_wing_root_ramps();
    }
}

// H06 SMA-end locators. Assembly: original -Z lowering; release: +Z lifting
// after front frame is removed. No hook undercut and no elastic snap beam.
module h06_x_prism(x0,x1,yz) {
    translate([x0,0,0]) rotate([90,0,90])
        linear_extrude(height=x1-x0,convexity=4) polygon(yz);
}
module h06_side_tongues() {
    for(xc=h06_side_locator_xs)
        translate([xc-h06_side_tongue_w/2,h06_side_tongue_y0,h06_side_tongue_z0])
            cube([h06_side_tongue_w,rf_y+eps-h06_side_tongue_y0,h06_side_tongue_h]);
}
module h06_side_receivers() {
    iw=h06_side_tongue_w+2*h06_locator_fit;
    ow=iw+2*h06_receiver_wall;
    inner_y=h06_side_tongue_y0-h06_locator_fit;
    outer_y=inner_y-h06_receiver_wall;
    rear_y=rf_y-h06_locator_fit;
    for(xc=h06_side_locator_xs) {
        difference() {
            union() {
                // Root overlaps base floor; each U is open from above and +Y.
                translate([xc-ow/2,outer_y,floor_t-eps])
                    cube([ow,rear_y-outer_y,h06_receiver_top-floor_t+eps]);
                h06_x_prism(xc-ow/2,xc+ow/2,[
                    [outer_y-h06_receiver_root_run,floor_t-eps],
                    [outer_y+eps,floor_t-eps],
                    [outer_y+eps,floor_t+h06_receiver_root_run],
                    [outer_y,floor_t+h06_receiver_root_run]
                ]);
            }
            translate([xc-iw/2,inner_y,h06_receiver_floor_top])
                cube([iw,rear_y-inner_y+eps,h06_receiver_top-h06_receiver_floor_top+1]);
        }
    }
}
module h06_center_shoulder() {
    h06_x_prism(h06_center_locator_x-h06_center_shoulder_w/2,
                h06_center_locator_x+h06_center_shoulder_w/2,[
        [h06_center_shoulder_front_y-h06_receiver_root_run,floor_t-eps],
        [h06_center_shoulder_rear_y,floor_t-eps],
        [h06_center_shoulder_rear_y,h06_center_top],
        [h06_center_shoulder_front_y,h06_center_top],
        [h06_center_shoulder_front_y,floor_t+h06_receiver_root_run],
        [h06_center_shoulder_front_y-h06_receiver_root_run,floor_t]
    ]);
    // Broad solid key projecting 0.8 mm from the shoulder, with .6-mm lead-in.
    h06_x_prism(h06_center_locator_x-h06_center_key_w/2,
                h06_center_locator_x+h06_center_key_w/2,[
        [h06_center_shoulder_rear_y-eps,floor_t-eps],
        [h06_center_key_rear_y,floor_t-eps],
        [h06_center_key_rear_y,h06_center_top-h06_center_key_chamfer],
        [h06_center_key_rear_y-h06_center_key_chamfer,h06_center_top],
        [h06_center_shoulder_rear_y-eps,h06_center_top]
    ]);
}
module h06_center_socket_cut() {
    // Bottom-open pocket. RF outer skin remains 1.4 mm at this local pocket.
    translate([h06_center_locator_x-h06_center_key_w/2-h06_locator_fit,
               rf_y-eps,floor_t-eps])
        cube([h06_center_key_w+2*h06_locator_fit,
              h06_center_key_rear_y+h06_locator_fit-rf_y+eps,
              h06_center_top+h06_locator_fit-floor_t+eps]);
}
module h06_locator_base() {
    h06_side_receivers();
    h06_center_shoulder();
}
module h05_rf_panel_original() {
    union() {
        difference() { h06_rf_panel_unmodified(); h06_center_socket_cut(); }
        h06_side_tongues();
        h07_upper_tongues();
    }
}

module spacer() {
    clip_d=spacer_socket_d+2;
    clip_top=spacer_h+spacer_clip_h;
    entry_d=spacer_socket_d+.3;
    difference() {
        rotate_extrude() polygon([[0,0],[spacer_d/2,0],[spacer_d/2,spacer_h],[clip_d/2,spacer_h],[clip_d/2,clip_top],[0,clip_top]]);
        translate([0,0,-.01]) cylinder(d=screw_d,h=clip_top+.02);
        rotate_extrude() polygon([[0,spacer_h],[spacer_socket_d/2,spacer_h],[spacer_socket_d/2,clip_top-.9],[spacer_socket_d/2,clip_top-.6],[spacer_socket_d/2,clip_top-.45],[entry_d/2,clip_top],[entry_d/2,clip_top+.01],[0,clip_top+.01]]);
        for(a=[0:90:270]) rotate([0,0,a]) {
            translate([spacer_socket_d/2-.01,-spacer_clip_slot/2,spacer_h-.01]) cube([spacer_d/2,spacer_clip_slot,spacer_clip_h+.02]);
            translate([spacer_socket_d/2-.01,-spacer_clip_slot/2,spacer_h+.01]) cube([spacer_d/2,spacer_clip_slot,spacer_clip_h]);
        }
    }
}
module pcb_body(x,y,z,l,w,t) {
    difference() {
        translate([x,y,z]) cube([l,w,t]);
        for(p=mounts) translate([p[0],p[1],z-.01]) cylinder(d=2.7,h=t+.02);
    }
}
// A short smooth cable bend is optional illustration, never a printed solid.
function bezier3(a,b,c,d,t)=a*pow(1-t,3)+b*3*t*pow(1-t,2)+c*3*t*t*(1-t)+d*t*t*t;
module sma_tail_reference(i) {
    if(show_flexible_coax) {
        x=sma_xs[i]; z=sma_zs[i]; y=sma_metal_rear_y;
        a=[x,y,z]; b=[x,y-4,z];
        c=[x+(i%2==0?-3:3),y-9,i==0?9:z];
        d=[x+(i%2==0?-5:5),y-14,i==0?9:z];
        for(j=[0:23]) hull() {
            translate(bezier3(a,b,c,d,j/24)) sphere(d=coax_d,$fn=12);
            translate(bezier3(a,b,c,d,(j+1)/24)) sphere(d=coax_d,$fn=12);
        }
    }
}
module sma_hex_reference(i) {
    translate([sma_xs[i],sma_socket_y,sma_zs[i]]) rotate([-90,0,0])
        cylinder(d=sma_nut_af/cos(30),h=sma_nut_depth,$fn=6);
}
module sma_mount_shaft_reference(i) {
    translate([sma_xs[i],sma_bearing_y,sma_zs[i]]) cy(sma_shaft_preview_d,sma_tip_y-sma_bearing_y);
    // The unmeasured 1 mm rear metal profile is not replaced with an invented cylinder.
}
module sma_reference(i,external=false) {
    color([.18,.20,.22]) sma_tail_reference(i);
    color([.82,.66,.28]) sma_hex_reference(i);
    color([.75,.64,.34]) sma_mount_shaft_reference(i);
    if(external) color([.1,.13,.15,.25]) translate([sma_xs[i],case_y1,sma_zs[i]]) cy(sma_external_ds[i],.4);
}
module electronics_fixed() {
    color([.62,.64,.65]) translate([battery_xy[0]-battery_size[0]/2,battery_xy[1]-battery_size[1]/2,battery_z]) cube(battery_size);
    color([.13,.13,.14]) translate([speaker_xy[0]-13,speaker_xy[1]-13,speaker_z]) cube(speaker_size);
}
module electronics_front_stack(show_glass=true) {
    color([.08,.32,.25]) pcb_body(pcb_x0,pcb_y0,pcb_z,pcb_l,pcb_w,pcb_t);
    color([.15,.35,.37]) pcb_body(0,0,screen_z,screen_l,screen_w,screen_t);
    for(p=mounts) {
        color([.8,.6,.25]) translate([p[0],p[1],screen_z-pillar_len]) difference() { cylinder(d=brass_d,h=pillar_len); translate([0,0,-.01]) cylinder(d=2.5,h=pillar_len+.02); }
        color([.68,.71,.74]) translate([p[0],p[1],pcb_z+pcb_t]) spacer();
    }
    if(show_glass) color([.025,.045,.055]) rr3([glass_x0,glass_y0,glass_z],[glass_l,glass_w,glass_t],glass_r);
    color([.65,.67,.7]) translate([sd_x-7,55.5,sd_z-1.6]) cube([14,7,3.2]);
}
module electronics_rf() { for(i=[0:3]) sma_reference(i,show_external_envelopes); }
module electronics(show_glass=true) {
    electronics_fixed(); electronics_front_stack(show_glass); electronics_rf();
}
module service_clearance() {
    color([0,.75,.95,.25]) translate([sd_x-8,62.5,sd_z-1.75]) cube([16,service_y0+service_w-62.5,3.5]);
}
module rf_keepout() {
    color([1,.7,.05,.3]) translate([pcb_x0,63.488,pcb_z+pcb_t+.03]) cube([pcb_l,72-63.488,.2]);
}

// ---- 左右独立折面护甲：按红线精确修正棱线与开口 ----
module left_armor_mask_xy(rear_relief=false) {
    difference() {
        translate([-60,armor_y0]) square([60+armor_end_inner,armor_y1-armor_y0]);
        outline(guard_inner_inset);
        if(rear_relief) translate([guard_relief_x,guard_relief_y]) square([150,25]);
    }
}
function armor_fold_ring(s)=let(yb=s[0],ys=s[1],yf=s[2],xo=s[3],zt=s[4],xi=s[5],bo=s[6],
    bi=min(s[7],xi-xo-bo-.8),di=min(s[8],zt-armor_front_recess_floor)) [
    [xi,yb,guard_bottom], [xo+1,yb,guard_bottom], [xo,yb,guard_bottom+1],
    [xo,ys,zt-bo], [xo+bo,yf,zt], [xi-bi,yf,zt], [xi,yf,zt-di]
];
module left_folded_envelope() {
    n=len(armor_fold_sections); m=7;
    vertices=[for(s=armor_fold_sections) for(p=armor_fold_ring(s)) p];
    faces=concat(
        [for(j=[1:m-2]) [0,j+1,j]],
        [for(i=[0:n-2]) for(j=[0:m-1]) each [
            [i*m+j,i*m+(j+1)%m,(i+1)*m+(j+1)%m],
            [i*m+j,(i+1)*m+(j+1)%m,(i+1)*m+j]
        ]],
        [for(j=[1:m-2]) [(n-1)*m,(n-1)*m+j,(n-1)*m+j+1]]
    );
    polyhedron(points=vertices,faces=faces,convexity=12);
}
module face_recess_z(outer,floor,zfloor,zmouth) {
    hull() {
        translate([0,0,zfloor]) linear_extrude(.01) polygon(floor);
        translate([0,0,zmouth]) linear_extrude(.01) polygon(outer);
    }
    translate([0,0,zmouth]) linear_extrude(guard_top-zmouth+1) polygon(outer);
}
module left_front_nested_recesses() {
    for(i=[0:1]) face_recess_z(armor_front_pockets[i],armor_front_pocket_floors[i],
        armor_front_recess_floor,armor_front_recess_mouth);
    // F5: collapse the eight intersected facet cutters before subtracting them.
    // This avoids exponential OpenCSG normalization; the exact cutter shape is retained.
    // F6 / STL uses the original branch without render(). No dimensions or $fn change.
    if($preview) render(convexity=12) left_upper_nested_recess();
    else left_upper_nested_recess();
}
// Continuous upper recess follows each actual source face, including its adjoining inner bevel.
// Keep face_recess_z(), armor_fold_sections, armor_fold_ring and all other geometry unchanged.
// Keep existing armor_upper_recess_depth=.8. This is a VERTICAL Z depth, not normal depth.
// The actual compacted main-face join is Y59.5; cutters use the current triangle planes.

// Plane z=a*x+b*y+c of one actual rendered triangle. Normal sign does not affect a/b/c.
function upper_recess_plane_z(tri) =
    let(n=cross(tri[1]-tri[0],tri[2]-tri[0]))
    assert(abs(n[2])>1e-9,"Upper recess surface has a vertical/degenerate projected triangle")
    [-n[0]/n[2],-n[1]/n[2],(n*tri[0])/n[2]];

module upper_recess_on_triangle(tri,outer,floor,depth_z,mouth_depth_z=.1) {
    q=upper_recess_plane_z(tri);
    intersection() {
        // Same canonical cutter and XY footprints on every facet; only its Z field changes.
        // z_world=z_local+a*x+b*y+c. At each shared edge the two source planes coincide,
        // so floor (-depth_z), bevel mouth (-mouth_depth_z), and all intermediate heights coincide.
        multmatrix([[1,0,0,0],[0,1,0,0],[q[0],q[1],1,q[2]],[0,0,0,1]])
            face_recess_z(outer,floor,-depth_z,-mouth_depth_z);
        // Partition by the EXACT XY projection of the source triangle; no hand-made Y breakpoint.
        // Ceiling is above the physical guard. This only bounds the subtractive cutter volume.
        linear_extrude(guard_top+1,convexity=4)
            polygon([for(p=tri) [p[0],p[1]]]);
    }
}

module left_upper_nested_recess() {
    // Preserve the existing XY opening and floor polygons exactly.
    outer=armor_xy([[-17.7,75.2],[-16.75,73.8],[-14.35,73.8],[-13.4,77.8],
           [-13.4,86],[-12.4,95.7],[-19.4,95.7],[-19.4,85.0]]);
    floor=armor_xy([[-17.25,75.4],[-16.5,74.35],[-14.55,74.35],[-13.85,78.05],
           [-13.85,86.1],[-12.9,95.2],[-18.9,95.2],[-18.9,85.05]]);
    ys=[for(p=concat(outer,floor)) p[1]];
    y0=min(ys); y1=max(ys);
    assert(armor_upper_recess_depth>.1,"Upper recess floor must be below its .1mm mouth");

    // Use the same triangulation as left_folded_envelope(). j=4 is the main front face;
    // j=5 is the adjoining inner bevel. The opening crosses that bevel near Y59.5.
    // That bevel's two triangles are not generally coplanar; a single Y-only shear is insufficient.
    // Current active bands are Y51..59.5 and Y59.5..77, with 8 projected triangles in total.
    union() {
        for(i=[0:len(armor_fold_sections)-2])
            if(armor_fold_sections[i][2]<y1 && armor_fold_sections[i+1][2]>y0)
                let(a=armor_fold_ring(armor_fold_sections[i]),
                    b=armor_fold_ring(armor_fold_sections[i+1]))
                for(j=[4,5])
                    for(tri=[ [a[j],a[j+1],b[j+1]],
                              [a[j],b[j+1],b[j]] ])
                        upper_recess_on_triangle(tri,outer,floor,armor_upper_recess_depth,.1);
    }
}
module left_side_nested_recess() {
    // 保持原侧面长凹框
    outer=[for(p=[[23,23],[28,20.3],[62,20.3],[72,25.3],[72,30.8],[66,33.5],[30,33.5],[23,29]]) [armor_y(p[0]),upper_z(p[1])]];
    floor=[for(p=[[25.3,23.6],[28.5,22],[61.6,22],[69.5,26],[69.5,29.8],[65.5,31.7],[30.6,31.7],[25.3,28.3]]) [armor_y(p[0]),upper_z(p[1])]];
    hull() {
        translate([armor_side_recess_mouth,0,0]) rotate([90,0,90]) linear_extrude(.01) polygon(outer);
        translate([armor_side_recess_floor-.01,0,0]) rotate([90,0,90]) linear_extrude(.01) polygon(floor);
    }
    translate([armor_x0-1,0,0]) rotate([90,0,90])
        linear_extrude(armor_side_recess_mouth-(armor_x0-1)+.01) polygon(outer);
}
module left_guard_functional_spine() {
    translate([0,0,guard_bottom]) linear_extrude(guard_relief_top-guard_bottom+.01)
        intersection() { outline(-1); left_armor_mask_xy(true); }
    translate([0,0,guard_relief_top]) linear_extrude(guard_cap_z-guard_relief_top+.01)
        intersection() { outline(-1); left_armor_mask_xy(false); }
}
module left_guard_blank(with_io=false) {
    union() {
        left_guard_functional_spine();
        difference() {
            intersection() {
                left_folded_envelope();
                union() {
                    translate([0,0,guard_bottom-.02]) linear_extrude(guard_relief_top-guard_bottom+.03) left_armor_mask_xy(true);
                    translate([0,0,guard_relief_top]) linear_extrude(guard_cap_z-guard_relief_top+.01) left_armor_mask_xy(false);
                    translate([-60,armor_y0,guard_cap_z]) cube([65,armor_y1-armor_y0,guard_top-guard_cap_z+.1]);
                }
            }
            if(!with_io) left_side_nested_recess();
        }
    }
}
module left_guard_flex_zone_cut(tip) {
    root=tip-guard_beam_l;
    translate([armor_x0-1,root+1,13]) cube([-14-(armor_x0-1),guard_beam_l-.3,5.4]);
}
module left_guard_flex_carrier(tip) {
    difference() {
        translate([-20,tip-guard_beam_l,13]) cube([4.75,guard_beam_l+.7,5.4]);
        left_guard_beam_cuts(tip);
    }
}
module left_guard_beam_cuts(tip) {
    root=tip-guard_beam_l;
    translate([armor_x0-1,root+1,guard_beam_z-guard_bottom_slot]) cube([-14-(armor_x0-1),guard_beam_l-.3,guard_bottom_slot]);
    translate([armor_x0-1,root+1,guard_beam_z+guard_beam_t]) cube([-14-(armor_x0-1),guard_beam_l-.3,guard_top_slot]);
    translate([armor_x0-1,tip,guard_beam_z-guard_bottom_slot]) cube([-14-(armor_x0-1),.7,guard_bottom_slot+guard_beam_t+guard_top_slot]);
    translate([armor_x0-1,tip==c95_rear_tip ? c95_rear_hook_y0-.25 : tip-4.0,guard_beam_z+guard_beam_t])
        cube([-14-(armor_x0-1),tip==c95_rear_tip ? tip+.7-(c95_rear_hook_y0-.25) : 4.7,3.2]);
}
module left_guard_hook(tip) {
    y0=tip-3;
    translate([-15.35,y0,guard_beam_z]) cube([guard_hook_shoulder+15.35+.02,guard_hook_yw,guard_beam_t]);
    translate([0,y0+guard_hook_yw,0]) rotate([90,0,0]) linear_extrude(guard_hook_yw)
        polygon([[guard_hook_shoulder-.02,14],[guard_hook_tip,14],
                 [guard_hook_tip,14.9],[guard_hook_shoulder,16],[guard_hook_shoulder-.02,16]]);
}
module left_guard_guide(g) {
    hull() {
        translate([-15.35,g[0],g[1]]) cube([2.75,4,2]);
        translate([-12.6,g[0]+.35,g[1]+.35]) cube([.6,3.3,1.3]);
    }
}
module left_guard_grip_cuts() {}
module left_guard_screw_clearance() {
    // Keep the existing5.7mm opening and its XY datum; continue it through the armor roof.
    // Rigidly captured armor must allow straight tool/screw access before the upper unit is lifted.
    for(y=[1.5,75.5]) hull() {
        translate([-12,y,head_seat_z-.25]) cylinder(d=case_head_d+.5,h=guard_top-head_seat_z+.35);
        translate([4,y,head_seat_z-.25]) cylinder(d=case_head_d+.5,h=guard_top-head_seat_z+.35);
    }
}
module io_plinth_profile_yz() {
    polygon([for(p=[[-1,16],[5,10],[47,10],[56,18],[56,32.5],
             [48,39],[18,39],[13,39],[10.5,39],[8,39],[-1,31.5]]) [p[0],max(guard_bottom,upper_z(p[1]))]]);
}
module left_io_plinth() {
    translate([armor_io_x,0,0]) rotate([90,0,90]) linear_extrude(-15.25-armor_io_x) io_plinth_profile_yz();
}
module right_io_outer_level_cut() {
    xrim=case_x0+case_x1-armor_io_x;
    translate([xrim,0,0]) rotate([90,0,90]) linear_extrude(armor_x1-xrim+1) io_plinth_profile_yz();
}
module right_io_entry_chamfer() {
    xrim=case_x0+case_x1-armor_io_x;
    hull() {
        x_slot(xrim-1,28,17.75,42,20.2,.01,2.5);
        x_slot(xrim,28,17.75,44,22.2,.02,3.5);
    }
}
module left_inner_end_corner_cuts() {
    translate([0,0,guard_bottom-.05]) linear_extrude(guard_top-guard_bottom+.1) {
        polygon(armor_xy([[-9,102.7],[-11.6,105.5],[-11.6,106.5],[5,106.5],[5,102.7]]));
        polygon([[-9,-5.7],[-11.6,-8.5],[-11.6,-9.5],[5,-9.5],[5,-5.7]]);
    }
    translate([0,-15,case_h-36])
        multmatrix([[1,0,0,0],[0,1,0,0],[-1,-.4,1,70.8],[0,0,0,1]])
            translate([-40,95,0]) cube([32,13,45]);
    translate([0,0,case_h-36])
        multmatrix([[1,0,0,0],[0,1,0,0],[-1,.4,1,32],[0,0,0,1]])
            translate([-40,-10.5,0]) cube([32,15.5,45]);
}
module left_guard_local(tips,with_io=false) {
    difference() {
        union() {
            difference() {
                union() { left_guard_blank(with_io); if(with_io) left_io_plinth(); }
                left_front_nested_recesses();
                left_inner_end_corner_cuts();
            }
            for(yc=with_io ? armor_key_right_ys : armor_key_left_ys) armor_rigid_key(yc);
        }
        left_guard_grip_cuts();
        left_guard_screw_clearance();
    }
}
module left_guard_body() { left_guard_local(guard_left_tips); }
module right_guard_body() {
    difference() {
        union() {
            mirror_lr() left_guard_local(guard_right_tips,true);
            h09_right_lower_key_pose() armor_rigid_key(0);
        }
        io_recess();
        right_io_outer_level_cut(); right_io_entry_chamfer();
    }
}

module case_screws_preview() {
    for(p=case_mounts) color([.67,.69,.71]) {
        translate([p[0],p[1],head_seat_z-case_screw_l]) cylinder(d=2.5,h=case_screw_l);
        translate([p[0],p[1],head_seat_z]) cylinder(d=4.8,h=1.6);
    }
}
module assembly(exploded=false) {
    front_shift=exploded?explode_front:[0,0,0];
    rf_shift=exploded?explode_rf:[0,0,0];
    sd_shift=exploded?explode_front+explode_sd_relative:[0,0,0];
    color(color_rear) base_body();
    translate(front_shift) color(color_front) bezel_body();
    translate(exploded?explode_left:[0,0,0]) color(color_armor) left_guard_body();
    translate(exploded?explode_right:[0,0,0]) color(color_armor) right_guard_body();
    translate(sd_shift) color(color_sd) service_lid_body();

    translate(rf_shift) color(color_rf) rf_panel_body();
    if(preview_hardware) {
        electronics_fixed();
        translate(front_shift) electronics_front_stack();
        translate(front_shift) case_screws_preview();
        translate(rf_shift) electronics_rf();
    }
    if(show_service_clearance) translate(front_shift) service_clearance();
    if(show_rf_keepout) translate(front_shift) rf_keepout();
}
module fit_preview() {
    color([.3,.36,.4,.18]) base_body();
    color([.10,.13,.16,.25]) left_guard_body();
    color([.10,.13,.16,.25]) right_guard_body();
    color([.12,.15,.18]) rf_panel_body();

    electronics(false); service_clearance(); rf_keepout();
    color([.9,.15,.08]) for(p=case_mounts) translate([p[0],p[1],case_pilot_z0]) cylinder(d=2.5,h=6);
}
module side_guards_exploded() {
    color(color_rear) base_body();
    translate([0,0,28]) color(color_front) bezel_body();
    translate([-37,0,16]) color(color_armor) left_guard_body();
    translate([37,0,16]) color(color_armor) right_guard_body();
    translate([0,0,28]) color(color_sd) service_lid_body();

    color(color_rf) rf_panel_body();
    if(preview_hardware) { electronics(); }
}
module snap_section(right=false) {
    yc=right?armor_key_right_ys[0]:armor_key_left_ys[0];
    x0=right?case_x0+case_x1+8:armor_x0-1;
    color([.58,.63,.67]) intersection() {
        base_body();translate([x0,yc-.1,8])cube([17,.2,21]);
    }
    color([.30,.45,.6]) intersection() {
        bezel_body();translate([x0,yc-.1,8])cube([17,.2,21]);
    }
    color([1,.40,.08]) intersection() {
        if(right)right_guard_body();else left_guard_body();
        translate([x0,yc-.1,8])cube([17,.2,21]);
    }
}

// Inside-facing panel review: exact RF plastic, rotated with exterior face down and hex seats up.
// The ordinary rf_panel/plate_3 modes retain the established print placement.
module rf_panel_inside() {
    color(color_rf) translate([-(panel_x0+panel_x1)/2,-(panel_z0+panel_z1)/2,case_y1])
        rotate([-90,0,0]) rf_panel_body();
}
module sma_section_clip(i=sma_section_port) {
    translate([sma_xs[i]-sma_section_thickness/2,pcb_y1-3,0])
        cube([sma_section_thickness,case_y1-pcb_y1+5,case_h+1]);
}
module sma_section(i=sma_section_port) {
    // Actual axial section: panel/riser/pocket, the segmented connector references and PCB edge.
    // Each entity is clipped separately so colors identify its role. Review only; not a print part.
    color(color_rear) intersection() { base_body(); sma_section_clip(i); }
    color(color_front) intersection() { bezel_body(); sma_section_clip(i); }
    color([.45,.49,.53]) intersection() { rf_panel_body(); sma_section_clip(i); }
    if(preview_hardware) {
        color([.08,.32,.25]) intersection() { pcb_body(pcb_x0,pcb_y0,pcb_z,pcb_l,pcb_w,pcb_t); sma_section_clip(i); }
        color([.67,.55,.28]) intersection() { sma_tail_reference(i); sma_section_clip(i); }
        color([.90,.69,.25]) intersection() { sma_hex_reference(i); sma_section_clip(i); }
        color([.75,.64,.34]) intersection() { sma_mount_shaft_reference(i); sma_section_clip(i); }
    }
}

module battery_section() {
    section_y=battery_xy[1]-.6;
    color(color_rear) intersection() {
        base_body(); translate([case_x0-1,section_y,-.1]) cube([case_l+2,1.2,case_h+1]);
    }
    color([.68,.72,.76]) intersection() {
        translate([battery_xy[0]-battery_size[0]/2,battery_xy[1]-battery_size[1]/2,battery_z]) cube(battery_size);
        translate([case_x0-1,section_y,-.1]) cube([case_l+2,1.2,case_h+1]);
    }
}

// ---- Embedded branding geometry; no external logo/font dependency ----
// Pilot Kit logo: embedded polygons extracted from upload/favicon.svg.
// No runtime SVG import and no runtime font dependency.
// Source paths flattened with <=0.015 SVG-unit control-polygon deviation.
// Coordinates supplied to the public modules are centered, +Y up.
// width is the actual X bounding-box width (not the original 64-unit viewBox).
// exact: all original paths + 0-degree text outlined with installed Courier Bold.
// print: omit 0-degree text and minor compass ticks; broaden original outlines.
// Also fill the original narrow fuselage hole and small compass hub hole.
// Airplane outer contour / two wing openings, frame, compass arcs, axis and five major ticks remain.
// 2D only: the caller chooses the engraving depth and position.


module _pilot_logo_svg_compass() {
    polygon(points=[
        [30.03700,13.31300],[30.03700,21.54100],[30.02800,29.62100],[30.04486,29.84467],[30.10737,30.02363],[30.23120,30.16902],
        [30.43200,30.29200],[30.69830,30.43591],[30.93742,30.60213],[31.14894,30.78837],[31.33245,30.99236],[31.48754,31.21181],
        [31.61379,31.44444],[31.71079,31.68797],[31.77813,31.94013],[31.81537,32.19862],[31.82213,32.46117],[31.79797,32.72550],
        [31.74248,32.98933],[31.65526,33.25037],[31.53588,33.50635],[31.38393,33.75499],[31.19900,33.99400],[31.02308,34.17056],
        [30.82673,34.32241],[30.61251,34.44780],[30.38300,34.54500],[30.24108,34.61267],[30.14237,34.70087],[30.08473,34.81739],
        [30.06600,34.97000],[30.03400,35.81600],[30.03500,51.64500],[30.02485,51.87721],[29.99227,52.06852],[29.93401,52.22140],
        [29.84688,52.33837],[29.72763,52.42192],[29.57305,52.47455],[29.37991,52.49874],[29.14500,52.49700],[27.76117,52.37979],
        [27.07988,52.28866],[26.40570,52.17583],[25.73863,52.04127],[25.07867,51.88498],[24.42583,51.70694],[23.78012,51.50713],
        [23.14155,51.28553],[22.51013,51.04213],[21.88585,50.77691],[21.26873,50.48986],[20.65878,50.18096],[20.05601,49.85019],
        [18.87200,49.12300],[18.04651,48.55069],[17.25465,47.93394],[16.49822,47.27422],[15.77900,46.57300],[15.44050,46.27287],
        [15.26938,46.12342],[15.11100,45.95700],[14.52522,45.22890],[13.96384,44.48636],[13.42979,43.72748],[12.92600,42.95038],
        [12.45539,42.15316],[12.02091,41.33395],[11.62546,40.49086],[11.27200,39.62200],[10.97002,38.76456],[10.70584,37.89998],
        [10.48025,37.02826],[10.29400,36.14937],[10.14788,35.26332],[10.04266,34.37008],[9.97911,33.46964],[9.95800,32.56200],
        [9.97385,31.72819],[10.02140,30.90488],[10.10064,30.09207],[10.21155,29.28977],[10.35411,28.49797],[10.52832,27.71668],
        [10.73416,26.94590],[10.97162,26.18562],[11.24069,25.43587],[11.54135,24.69662],[11.87359,23.96789],[12.23739,23.24967],
        [12.63275,22.54197],[13.05964,21.84479],[13.51806,21.15814],[14.00800,20.48200],[14.83409,19.45083],[15.71850,18.47638],
        [16.18357,18.01232],[16.66441,17.56473],[17.16142,17.13437],[17.67500,16.72200],[18.59394,16.05030],[19.54028,15.43444],
        [20.51404,14.87510],[21.51525,14.37300],[22.54393,13.92884],[23.60009,13.54331],[24.68378,13.21713],[25.79500,12.95100],
        [26.64687,12.79556],[27.50381,12.67333],[28.36484,12.58444],[29.22900,12.52900],[29.43024,12.53020],[29.59994,12.55700],
        [29.73954,12.61042],[29.85050,12.69150],[29.93427,12.80127],[29.99231,12.94075],[30.02607,13.11098],[30.03700,13.31300],
        [28.73500,13.75800],[28.05286,13.78864],[27.37700,13.88600],[27.48937,14.53963],[27.58300,15.16100],[27.57286,15.39798],
        [27.49137,15.59288],[27.35195,15.73208],[27.16800,15.80200],[27.05991,15.80700],[26.95672,15.78991],[26.77300,15.69475],
        [26.63278,15.52722],[26.55200,15.29800],[26.39700,14.27800],[26.37503,14.18145],[26.33375,14.11163],[26.26509,14.07423],
        [26.16100,14.07500],[25.56600,14.19875],[25.26972,14.28509],[24.97400,14.39900],[25.02806,14.71116],[25.10950,15.01375],
        [25.28400,15.61200],[25.32002,15.82555],[25.30737,16.02813],[25.27405,16.11965],[25.21805,16.20164],[25.13587,16.27185],
        [25.02400,16.32800],[24.90320,16.36175],[24.78884,16.36909],[24.68175,16.35089],[24.58275,16.30800],[24.49265,16.24130],
        [24.41228,16.15166],[24.28400,15.90700],[24.06200,15.20300],[23.97170,14.91275],[23.92776,14.82908],[23.87437,14.78150],
        [23.80388,14.76636],[23.70861,14.78000],[23.41300,14.87900],[23.12362,14.99975],[22.83200,15.11300],[22.69720,15.17778],
        [22.63412,15.26600],[22.63048,15.37597],[22.67400,15.50600],[23.08000,16.41500],[23.13908,16.64608],[23.11987,16.85138],
        [23.02698,17.02123],[22.86500,17.14600],[22.66795,17.20589],[22.48262,17.17963],[22.31473,17.06655],[22.17000,16.86600],
        [21.95050,16.42013],[21.74000,15.96900],[21.69084,15.86839],[21.63025,15.78138],[21.54453,15.73767],[21.42000,15.76700],
        [20.87412,16.03288],[20.60536,16.18480],[20.35000,16.37300],[20.49016,16.65791],[20.64850,16.92875],[20.98600,17.45300],
        [21.08855,17.67898],[21.11037,17.89813],[21.05252,18.09270],[20.99403,18.17524],[20.91600,18.24500],[20.81593,18.30127],
        [20.71092,18.33381],[20.60355,18.34302],[20.49637,18.32925],[20.39197,18.29289],[20.29289,18.23431],[20.20171,18.15389],
        [20.12100,18.05200],[19.62100,17.23400],[19.52328,17.09095],[19.41600,17.01813],[19.28997,17.02573],[19.13600,17.12400],
        [18.83318,17.36526],[18.51100,17.58000],[18.36280,17.69900],[18.30937,17.82175],[18.34127,17.95463],[18.44900,18.10400],
        [18.75762,18.47000],[19.04900,18.85100],[19.17889,19.08241],[19.21887,19.29675],[19.20577,19.39477],[19.17092,19.48522],
        [19.11458,19.56700],[19.03700,19.63900],[18.84841,19.72927],[18.64425,19.73563],[18.44047,19.65967],[18.25300,19.50300],
        [17.92437,19.12938],[17.61300,18.74300],[17.50248,18.62805],[17.39712,18.58838],[17.28970,18.62052],[17.17300,18.72100],
        [16.56900,19.31700],[16.46733,19.43230],[16.43287,19.54188],[16.46648,19.65127],[16.56900,19.76600],[16.97150,20.11925],
        [17.35000,20.49500],[17.46994,20.66530],[17.52350,20.84638],[17.51965,20.93894],[17.49231,21.03177],[17.43920,21.12406],
        [17.35800,21.21500],[17.17819,21.33841],[16.99575,21.37725],[16.81294,21.33622],[16.63200,21.22000],[15.86000,20.53500],
        [15.74555,20.45170],[15.63962,20.42588],[15.53839,20.46286],[15.43800,20.56800],[15.21037,20.88300],[14.95800,21.17400],
        [14.82514,21.34839],[14.80259,21.42591],[14.80637,21.49813],[14.88417,21.63005],[15.04100,21.75100],[15.49412,22.03325],
        [15.71248,22.18666],[15.91800,22.35900],[16.02831,22.49864],[16.07675,22.64663],[16.06706,22.80155],[16.00300,22.96200],
        [15.89211,23.10955],[15.75562,23.20188],[15.59533,23.23552],[15.41300,23.20700],[15.22700,23.12786],[15.05300,23.02500],
        [14.38700,22.56500],[14.25058,22.48470],[14.13487,22.47538],[14.03473,22.53336],[13.94500,22.65500],[13.56500,23.28700],
        [13.44570,23.51431],[13.42738,23.60854],[13.43787,23.69100],[13.47813,23.76259],[13.54911,23.82419],[13.78700,23.92100],
        [13.99972,23.99034],[14.20175,24.07825],[14.58500,24.29100],[14.75237,24.42195],[14.85675,24.58113],[14.88027,24.67074],
        [14.88200,24.76673],[14.85991,24.86890],[14.81200,24.97700],[14.67678,25.14683],[14.51175,25.23313],[14.32234,25.24236],
        [14.11400,25.18100],[13.14000,24.74100],[13.02047,24.69678],[12.91500,24.69025],[12.82528,24.73734],[12.75300,24.85400],
        [12.40900,25.66800],[12.37048,25.80556],[12.38962,25.91125],[12.46595,25.99031],[12.59900,26.04800],[13.43300,26.34100],
        [13.72397,26.47269],[13.82875,26.54800],[13.90675,26.63025],[13.95821,26.71991],[13.98341,26.81744],[13.98258,26.92331],
        [13.95600,27.03800],[13.90682,27.15052],[13.84100,27.24066],[13.75849,27.30853],[13.65925,27.35425],[13.54323,27.37794],
        [13.41037,27.37972],[13.09400,27.31800],[12.21000,27.06200],[12.09027,27.03984],[11.99687,27.05950],[11.92805,27.12416],
        [11.88200,27.23700],[11.66800,28.01900],[11.63859,28.18897],[11.67125,28.31375],[11.77178,28.39616],[11.94600,28.43900],
        [12.47300,28.51713],[12.73266,28.57836],[12.98800,28.66200],[13.16478,28.75514],[13.28325,28.88063],[13.33984,29.03930],
        [13.33100,29.23200],[13.26616,29.41203],[13.15575,29.53900],[12.99997,29.61197],[12.79900,29.63000],[12.23137,29.56388],
        [11.67200,29.45500],[11.52805,29.44084],[11.42637,29.46925],[11.36277,29.54978],[11.33300,29.69200],[11.22300,30.53200],
        [11.21539,30.68566],[11.25812,30.79000],[11.35505,30.85009],[11.51000,30.87100],[12.06325,30.87838],[12.33884,30.89758],
        [12.61200,30.94200],[12.77428,30.99245],[12.90750,31.07338],[13.00097,31.19611],[13.04400,31.37200],[13.02359,31.60080],
        [12.98518,31.69363],[12.92800,31.77138],[12.85207,31.83351],[12.75741,31.87952],[12.51200,31.92100],[11.13000,31.92300],
        [11.13600,32.47213],[11.12400,32.98900],[11.13755,33.17233],[11.20612,33.27963],[11.32664,33.32186],[11.49600,33.31000],
        [12.04550,33.24525],[12.59800,33.22700],[12.79956,33.25589],[12.94750,33.34262],[13.04069,33.48280],[13.07800,33.67200],
        [13.06375,33.85906],[13.00000,34.02025],[12.87775,34.14281],[12.68800,34.21400],[12.17800,34.28800],[11.58425,34.39064],
        [11.41012,34.45575],[11.30475,34.54888],[11.25835,34.68414],[11.26112,34.87567],[11.37500,35.48400],[11.43175,35.64625],
        [11.51700,35.73200],[11.63375,35.75625],[11.78500,35.73400],[12.68500,35.53700],[12.96009,35.52517],[13.17725,35.59013],
        [13.26170,35.64926],[13.32878,35.72502],[13.37754,35.81655],[13.40700,35.92300],[13.41586,36.03638],[13.40234,36.14133],
        [13.36703,36.23721],[13.31050,36.32337],[13.13616,36.46398],[12.88400,36.55800],[12.24000,36.71600],[11.91600,36.78600],
        [11.79461,36.82777],[11.72562,36.89513],[11.70183,36.98667],[11.71600,37.10100],[11.93900,37.95700],[11.99802,38.10195],
        [12.08637,38.17763],[12.20380,38.19198],[12.35000,38.15300],[13.24800,37.81800],[13.52889,37.75605],[13.64342,37.75656],
        [13.74237,37.77837],[13.82703,37.82170],[13.89867,37.88677],[14.00800,38.08300],[14.04489,38.28597],[14.03090,38.38018],
        [13.99487,38.46925],[13.85542,38.63116],[13.62400,38.77000],[13.14625,38.96587],[12.66100,39.14300],[12.56031,39.18339],
        [12.48250,39.23662],[12.44444,39.31330],[12.46300,39.42400],[12.69362,40.00337],[12.83186,40.28814],[13.00300,40.56400],
        [14.16700,39.95900],[14.39995,39.88459],[14.60637,39.89325],[14.77661,39.97953],[14.90100,40.13800],[14.96647,40.33920],
        [14.94850,40.52662],[14.84503,40.69698],[14.65400,40.84700],[13.65100,41.38800],[13.54587,41.46033],[13.48875,41.54437],
        [13.49125,41.64773],[13.56500,41.77800],[13.82012,42.15875],[14.05500,42.55600],[14.13083,42.65041],[14.21462,42.69325],
        [14.30911,42.68397],[14.41700,42.62200],[15.24800,42.01200],[15.47803,41.89897],[15.69475,41.87275],[15.88559,41.93016],
        [16.03800,42.06800],[16.12723,42.25538],[16.13842,42.35192],[16.12712,42.44950],[16.03645,42.64512],[15.85400,42.83700],
        [15.08600,43.41000],[14.96058,43.51917],[14.89487,43.63537],[14.90473,43.76564],[15.00600,43.91700],[15.26862,44.22437],
        [15.51100,44.54900],[15.61527,44.65755],[15.71737,44.68912],[15.82080,44.65489],[15.92900,44.56600],[16.58900,43.92300],
        [16.81461,43.75042],[17.02587,43.67188],[17.12587,43.66772],[17.22195,43.68689],[17.40200,43.79500],[17.47540,43.87803],
        [17.52534,43.97250],[17.55180,44.07597],[17.55475,44.18600],[17.49003,44.41600],[17.33100,44.64300],[16.62500,45.34400],
        [16.54506,45.43553],[16.50450,45.52875],[16.51419,45.62384],[16.58500,45.72100],[17.45900,46.50600],[18.35600,45.50500],
        [18.50109,45.37597],[18.66025,45.29925],[18.83103,45.29266],[19.01100,45.37400],[19.15148,45.51231],[19.21762,45.67125],
        [19.21420,45.85156],[19.14600,46.05400],[18.95884,46.36023],[18.72800,46.63787],[18.48816,46.91983],[18.27400,47.23900],
        [19.30000,47.98900],[19.38347,48.02425],[19.45400,48.01000],[19.51403,47.95975],[19.56600,47.88700],[20.06900,47.07100],
        [20.24923,46.83856],[20.34731,46.75797],[20.44962,46.70175],[20.55536,46.67037],[20.66370,46.66431],[20.77385,46.68403],
        [20.88500,46.73000],[20.97509,46.79278],[21.04267,46.87264],[21.08745,46.96771],[21.10912,47.07612],[21.10741,47.19603],
        [21.08202,47.32555],[20.95900,47.60600],[20.33100,48.63800],[21.41500,49.22900],[21.53045,49.26653],[21.62387,49.24875],
        [21.69836,49.18259],[21.75700,49.07500],[22.17100,48.13000],[22.30666,47.92944],[22.47175,47.81550],[22.65897,47.78856],
        [22.86100,47.84900],[23.04359,47.97569],[23.14200,48.13275],[23.15716,48.32544],[23.09000,48.55900],[22.90400,49.00125],
        [22.70300,49.43600],[22.64192,49.59945],[22.64487,49.73262],[22.72114,49.83748],[22.88000,49.91600],[23.60700,50.18100],
        [23.76344,50.22198],[23.88350,50.20137],[23.97206,50.11533],[24.03400,49.96000],[24.19200,49.43062],[24.38000,48.91100],
        [24.43544,48.80355],[24.50737,48.71781],[24.59262,48.65429],[24.68800,48.61350],[24.79031,48.59596],[24.89637,48.60219],
        [25.00300,48.63270],[25.10700,48.68800],[25.24994,48.82856],[25.31300,48.99050],[25.31681,49.16669],[25.28200,49.35000],
        [24.92700,50.60900],[26.06700,50.88300],[26.18967,50.89411],[26.27662,50.85937],[26.33377,50.78245],[26.36700,50.66700],
        [26.55400,49.69000],[26.59531,49.51811],[26.66175,49.36487],[26.77281,49.24520],[26.94800,49.17400],[27.09701,49.15946],
        [27.23055,49.17464],[27.34634,49.21779],[27.44212,49.28712],[27.51565,49.38088],[27.56464,49.49730],[27.58685,49.63459],
        [27.58000,49.79100],[27.35600,51.12400],[27.73733,51.19786],[28.11012,51.23937],[28.85600,51.29700],[28.88805,51.04209],
        [28.89037,50.79975],[28.87300,50.33700],[28.90000,45.06300],[28.88411,44.90456],[28.82837,44.79300],[28.72520,44.72269],
        [28.56700,44.68800],[27.68179,44.55979],[26.81019,44.36472],[25.95601,44.10379],[25.12300,43.77800],[24.96227,43.72647],
        [24.83537,43.73325],[24.73080,43.80641],[24.63700,43.95400],[24.11505,44.97091],[23.56700,45.97400],[23.49331,46.08230],
        [23.40798,46.16725],[23.31326,46.22895],[23.21137,46.26750],[23.10457,46.28298],[22.99508,46.27550],[22.77700,46.19200],
        [22.61227,46.04506],[22.51962,45.85650],[22.50517,45.64244],[22.57500,45.41900],[23.08150,44.43588],[23.60300,43.46100],
        [23.67359,43.30938],[23.68850,43.18400],[23.63366,43.07288],[23.49500,42.96400],[22.87357,42.56015],[22.28594,42.12248],
        [21.73121,41.65199],[21.20850,41.14963],[20.71691,40.61637],[20.25556,40.05320],[19.82355,39.46109],[19.42000,38.84100],
        [19.32553,38.71523],[19.22150,38.64638],[19.09797,38.64033],[18.94500,38.70300],[17.17200,39.68700],[16.89122,39.79611],
        [16.75733,39.81478],[16.63125,39.80988],[16.51557,39.78168],[16.41291,39.73045],[16.32585,39.65647],[16.25700,39.56000],
        [16.20852,39.44562],[16.18719,39.32892],[16.19238,39.21211],[16.22350,39.09738],[16.27993,38.98690],[16.36106,38.88289],
        [16.46629,38.78753],[16.59500,38.70300],[17.49850,38.20350],[18.41100,37.72200],[18.55441,37.63145],[18.63200,37.53013],
        [18.64584,37.40348],[18.59800,37.23700],[18.26367,36.34781],[17.98962,35.44250],[17.78927,34.51844],[17.72091,34.04855],
        [17.67600,33.57300],[17.64820,33.41081],[17.58262,33.29925],[17.46773,33.23606],[17.29200,33.21900],[16.20387,33.23300],
        [15.11500,33.22000],[14.94062,33.19509],[14.78980,33.13244],[14.66642,33.03895],[14.57437,32.92150],[14.51753,32.78699],
        [14.49977,32.64231],[14.52496,32.49435],[14.59700,32.35000],[14.71895,32.21859],[14.86537,32.13425],[15.03111,32.08928],
        [15.21100,32.07600],[17.27800,32.07600],[17.43431,32.06359],[17.54075,32.01275],[17.60481,31.91203],[17.63400,31.75000],
        [17.73587,30.77667],[17.90600,29.81788],[18.15487,28.87689],[18.31212,28.41410],[18.49300,27.95700],[18.55059,27.74853],
        [18.54605,27.66756],[18.52025,27.59875],[18.40778,27.48759],[18.21900,27.39500],[17.29262,26.99500],[16.37900,26.56500],
        [16.27071,26.50026],[16.18037,26.41998],[16.05675,26.22613],[16.01450,26.00995],[16.02588,25.90179],[16.06000,25.79800],
        [16.18958,25.61259],[16.36987,25.49900],[16.58973,25.46191],[16.83800,25.50600],[17.11100,25.61800],[17.91712,25.98625],
        [18.70900,26.38000],[18.91987,26.46486],[19.00516,26.47107],[19.08050,26.45438],[19.21187,26.35595],[19.33500,26.17700],
        [19.66907,25.62870],[20.03057,25.09967],[20.41865,24.59090],[20.83241,24.10336],[21.27101,23.63803],[21.73355,23.19587],
        [22.21917,22.77787],[22.72700,22.38500],[22.84689,22.27652],[22.90162,22.16813],[22.89280,22.04792],[22.82200,21.90400],
        [22.46800,21.32800],[21.77400,20.16800],[21.64425,19.92213],[21.61397,19.79155],[21.62700,19.65300],[21.67775,19.50370],
        [21.75325,19.37138],[21.86437,19.27036],[22.02200,19.21500],[22.19855,19.19972],[22.36412,19.22025],[22.51264,19.29291],
        [22.63800,19.43400],[23.19712,20.32338],[23.73600,21.22400],[23.86220,21.40170],[23.99562,21.48313],[24.15098,21.47698],
        [24.34300,21.39200],[24.83567,21.13016],[25.33834,20.89892],[25.85054,20.69719],[26.37175,20.52388],[26.90150,20.37789],
        [27.43928,20.25814],[27.98461,20.16354],[28.53700,20.09300],[28.71511,20.05245],[28.82937,19.97188],[28.88870,19.84536],
        [28.90200,19.66700],[28.87000,17.38200],[28.89200,13.95700],[28.88434,13.87428],[28.85775,13.81200],[28.80903,13.77222],
        [28.73500,13.75700],[28.85500,21.26600],[28.20317,21.33497],[27.54888,21.45128],[26.89537,21.61405],[26.24594,21.82238],
        [25.60384,22.07538],[24.97234,22.37216],[24.35472,22.71183],[23.75425,23.09350],[23.17419,23.51628],[22.61781,23.97928],
        [22.08839,24.48161],[21.58919,25.02238],[21.12348,25.60069],[20.69453,26.21566],[20.30562,26.86639],[19.96000,27.55200],
        [19.58920,28.42890],[19.28664,29.29688],[19.05213,30.15563],[18.88544,31.00484],[18.78637,31.84420],[18.75470,32.67339],
        [18.79023,33.49209],[18.89275,34.30000],[19.06204,35.09680],[19.29789,35.88218],[19.60009,36.65582],[19.96844,37.41741],
        [20.40271,38.16663],[20.90270,38.90318],[21.46820,39.62674],[22.09900,40.33700],[22.44305,40.68506],[22.79892,41.01236],
        [23.16638,41.31911],[23.54520,41.60552],[23.93517,41.87177],[24.33604,42.11807],[25.16963,42.55163],[26.04413,42.90779],
        [26.95773,43.18817],[27.90863,43.39437],[28.89500,43.52800],[28.89500,43.12100],[28.89100,35.44800],[28.88594,35.14452],
        [28.86885,35.00776],[28.83250,34.88013],[28.76971,34.76098],[28.67331,34.64967],[28.53613,34.54556],[28.35100,34.44800],
        [28.04983,34.28314],[27.79153,34.07977],[27.57640,33.84154],[27.40475,33.57213],[27.27688,33.27520],[27.19309,32.95442],
        [27.15370,32.61347],[27.15900,32.25600],[27.20554,31.92735],[27.29167,31.62389],[27.41594,31.34558],[27.57687,31.09238],
        [27.77301,30.86425],[28.00289,30.66117],[28.26504,30.48310],[28.55800,30.33000],[28.71673,30.23828],[28.82212,30.12800],
        [28.88045,29.98772],[28.89800,29.80600],[28.89600,21.83700],[28.90213,21.56050],[28.89136,21.41597],[28.85500,21.26600],
        [29.52500,31.25700],[29.29116,31.27809],[29.06814,31.34403],[28.86229,31.45224],[28.67996,31.60017],[28.53036,31.78112],
        [28.42024,31.98596],[28.35224,32.20836],[28.32900,32.44200],[28.35058,32.67750],[28.41275,32.89028],[28.51280,33.07780],
        [28.64800,33.23750],[28.81564,33.36682],[29.01300,33.46322],[29.23736,33.52413],[29.48600,33.54700],[29.72793,33.54293],
        [29.94847,33.47972],[30.14458,33.36753],[30.31325,33.21650],[30.45145,33.03679],[30.55616,32.83853],[30.62435,32.63189],
        [30.65300,32.42700],[30.63657,32.20077],[30.57309,31.98628],[30.46832,31.78909],[30.32800,31.61475],[30.15786,31.46882],
        [29.96366,31.35684],[29.75112,31.28439],[29.52600,31.25700]
    ], paths=[
        [0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,41,42,43,44,45,46,47,48,49,50,51,52,53,54,55,56,57,58,59,60,61,62,63,64,65,66,67,68,69,70,71,72,73,74,75,76,77,78,79,80,81,82,83,84,85,86,87,88,89,90,91,92,93,94,95,96,97,98,99,100,101,102,103,104,105,106,107,108,109,110,111,112,113,114,115,116,117,118,119],
        [120,121,122,123,124,125,126,127,128,129,130,131,132,133,134,135,136,137,138,139,140,141,142,143,144,145,146,147,148,149,150,151,152,153,154,155,156,157,158,159,160,161,162,163,164,165,166,167,168,169,170,171,172,173,174,175,176,177,178,179,180,181,182,183,184,185,186,187,188,189,190,191,192,193,194,195,196,197,198,199,200,201,202,203,204,205,206,207,208,209,210,211,212,213,214,215,216,217,218,219,220,221,222,223,224,225,226,227,228,229,230,231,232,233,234,235,236,237,238,239,240,241,242,243,244,245,246,247,248,249,250,251,252,253,254,255,256,257,258,259,260,261,262,263,264,265,266,267,268,269,270,271,272,273,274,275,276,277,278,279,280,281,282,283,284,285,286,287,288,289,290,291,292,293,294,295,296,297,298,299,300,301,302,303,304,305,306,307,308,309,310,311,312,313,314,315,316,317,318,319,320,321,322,323,324,325,326,327,328,329,330,331,332,333,334,335,336,337,338,339,340,341,342,343,344,345,346,347,348,349,350,351,352,353,354,355,356,357,358,359,360,361,362,363,364,365,366,367,368,369,370,371,372,373,374,375,376,377,378,379,380,381,382,383,384,385,386,387,388,389,390,391,392,393,394,395,396,397,398,399,400,401,402,403,404,405,406,407,408,409,410,411,412,413,414,415,416,417,418,419,420,421,422,423,424,425,426,427,428,429,430,431,432,433,434,435,436,437,438,439,440,441,442,443,444,445,446,447,448,449,450,451,452,453,454,455,456,457,458,459,460,461,462,463,464,465,466,467,468,469,470,471,472,473,474,475,476,477,478,479,480,481,482,483,484,485,486,487,488,489,490,491,492,493,494,495,496,497,498,499,500,501,502,503,504,505,506,507,508,509,510,511,512,513,514,515,516,517,518,519,520,521,522,523,524,525,526,527,528,529,530,531,532,533,534,535,536,537,538,539,540,541,542,543,544,545,546,547,548,549,550,551,552,553,554,555,556,557,558,559,560,561,562,563,564,565,566,567,568,569,570,571,572,573,574,575,576,577,578,579,580,581,582,583,584,585,586,587,588,589,590,591,592,593,594,595,596,597,598,599,600,601,602,603,604,605,606,607,608,609,610,611,612,613,614,615,616,617,618,619,620,621,622,623,624,625,626,627,628,629,630,631,632,633,634,635,636,637,638,639,640,641,642,643,644,645,646,647,648,649,650,651,652,653,654,655,656,657,658,659,660,661,662,663,664,665,666,667,668,669,670,671,672,673,674,675,676,677,678,679,680,681,682,683,684,685,686,687,688,689,690,691,692,693,694,695,696,697,698,699,700,701,702,703,704,705,706,707,708,709,710,711,712,713,714,715,716,717,718,719,720,721,722,723,724,725,726,727,728,729,730,731,732,733,734,735,736,737,738,739,740,741,742,743,744,745,746,747,748,749,750,751,752,753,754,755,756,757,758,759,760,761,762,763,764,765,766,767,768,769,770,771,772,773,774],
        [775,776,777,778,779,780,781,782,783,784,785,786,787,788,789,790,791,792,793,794,795,796,797,798,799,800,801,802,803,804,805,806,807,808,809,810,811,812,813,814,815,816,817,818,819,820,821,822,823,824,825,826,827,828,829,830,831,832,833,834,835,836,837,838,839,840,841,842,843,844,845,846,847,848,849,850,851],
        [852,853,854,855,856,857,858,859,860,861,862,863,864,865,866,867,868,869,870,871,872,873,874,875,876,877,878,879,880,881,882,883,884]
    ],convexity=12);
}

module _pilot_logo_svg_airplane() {
    polygon(points=[
        [41.44500,21.11600],[41.68639,21.12997],[41.91513,21.17750],[42.13505,21.25803],[42.35000,21.37100],[51.74600,27.05300],
        [53.29113,27.98775],[54.82800,28.93600],[55.09683,29.08228],[55.37213,29.18375],[55.66036,29.24059],[55.96800,29.25300],
        [56.54713,29.23020],[57.12700,29.22287],[57.70388,29.26636],[57.99002,29.31820],[58.27400,29.39600],[58.82134,29.59436],
        [59.34375,29.83837],[59.83128,30.14370],[60.05886,30.32425],[60.27400,30.52600],[60.40068,30.68062],[60.49242,30.84831],
        [60.54880,31.02473],[60.56938,31.20550],[60.55372,31.38627],[60.50139,31.56269],[60.41196,31.73038],[60.28500,31.88500],
        [59.98699,32.16622],[59.67411,32.42234],[59.34621,32.65067],[59.00313,32.84850],[58.64472,33.01314],[58.27083,33.14191],
        [57.88131,33.23209],[57.47600,33.28100],[57.05364,33.34297],[56.67638,33.46700],[56.32892,33.65028],[55.99600,33.89000],
        [55.52555,34.24465],[54.86827,34.70503],[53.10542,35.87197],[50.93183,37.24886],[48.57188,38.69375],[46.24994,40.06467],
        [44.19039,41.21966],[43.32913,41.67181],[42.61762,42.01675],[42.08389,42.23673],[41.89246,42.29431],[41.75600,42.31400],
        [40.21425,42.32637],[38.77900,42.31400],[38.59251,42.28335],[38.43755,42.20886],[38.31678,42.09760],[38.23288,41.95662],
        [38.18848,41.79301],[38.18627,41.61383],[38.22888,41.42613],[38.31900,41.23700],[39.84400,38.80000],[42.72800,34.12600],
        [42.76100,33.97600],[42.00248,33.99948],[41.25588,34.04538],[40.88865,34.09826],[40.52633,34.18258],[40.16956,34.30696],
        [39.81900,34.48000],[39.32541,34.74669],[38.82075,34.99425],[37.80300,35.47400],[37.59800,35.55600],[37.39027,35.61272],
        [37.18863,35.62725],[36.99542,35.57766],[36.81300,35.44200],[36.68703,35.25134],[36.64750,35.05375],[36.67322,34.85278],
        [36.74300,34.65200],[37.15950,33.66625],[37.60900,32.69700],[37.72828,32.38283],[37.75198,32.23461],[37.75175,32.09013],
        [37.72761,31.94775],[37.67959,31.80586],[37.51200,31.51700],[37.01600,30.76338],[36.54700,29.99100],[36.43106,29.77514],
        [36.36500,29.55488],[36.35899,29.44300],[36.37544,29.32992],[36.41766,29.21560],[36.48900,29.10000],[36.58119,28.99612],
        [36.68036,28.91900],[36.78588,28.86607],[36.89713,28.83475],[37.13433,28.82663],[37.38700,28.87400],[38.63700,29.18925],
        [39.88100,29.52700],[40.23059,29.61426],[40.58034,29.66841],[41.28025,29.70500],[41.98053,29.69209],[42.68100,29.68500],
        [42.73500,29.57900],[41.52400,27.74100],[37.93400,22.34100],[37.81506,22.14173],[37.73700,21.93562],[37.72644,21.71845],
        [37.75479,21.60440],[37.81000,21.48600],[37.88296,21.38064],[37.96542,21.29822],[38.15487,21.19125],[38.37039,21.14316],
        [38.60400,21.13200],[41.44500,21.11600],[54.37100,33.44600],[51.39400,33.59300],[44.62400,33.89300],[44.49297,33.90920],
        [44.38425,33.94987],[44.29241,34.02111],[44.21200,34.12900],[42.80800,36.42000],[40.13600,40.70000],[40.04175,40.85725],
        [40.01872,40.95678],[40.03600,41.08200],[41.02788,41.08537],[41.51917,41.07370],[42.04600,41.03400],[42.33366,40.95071],
        [42.79644,40.75148],[44.14575,40.06612],[45.89069,39.09970],[47.82800,37.97400],[48.40800,37.62800],[49.88998,36.72741],
        [51.23313,35.88325],[52.34170,35.15272],[53.12000,34.59300],[54.42000,33.54000],[38.27100,30.40300],[38.71600,31.05300],
        [38.86927,31.27287],[38.99338,31.49497],[39.08430,31.72002],[39.13800,31.94875],[39.15045,32.18189],[39.11762,32.42016],
        [39.03548,32.66429],[38.90000,32.91500],[38.82100,33.04800],[38.68891,33.35864],[38.61500,33.68800],[38.98300,33.49600],
        [39.40761,33.29600],[39.82462,33.07725],[40.25383,32.89413],[40.47918,32.83291],[40.71500,32.80100],[42.26112,32.72387],
        [43.80800,32.66100],[50.25200,32.36600],[56.51400,32.12100],[57.20845,32.06456],[57.54533,32.00674],[57.87412,31.92450],
        [58.19397,31.81432],[58.50398,31.67269],[58.80329,31.49609],[59.09100,31.28100],[59.06612,31.19452],[59.02550,31.13363],
        [58.92100,31.05600],[58.44269,30.80736],[57.94675,30.61788],[57.43094,30.50095],[57.16487,30.47389],[56.89300,30.47000],
        [51.88300,30.64400],[44.73300,30.87100],[42.98225,30.91550],[41.23300,30.98100],[40.88402,30.98661],[40.53645,30.96267],
        [40.19215,30.90940],[39.85300,30.82700],[38.27100,30.40300],[41.45800,22.38600],[39.50700,22.38300],[39.70077,22.72370],
        [39.89912,23.03037],[40.28900,23.59600],[42.04900,26.22800],[43.78000,28.87800],[43.91466,29.07184],[44.05347,29.23281],
        [44.20029,29.36238],[44.35900,29.46200],[44.53346,29.53312],[44.72753,29.57719],[44.94509,29.59566],[45.19000,29.59000],
        [46.69850,29.51230],[48.20850,29.46412],[51.23000,29.37800],[52.94600,29.32500],[52.72700,29.13800],[50.63813,27.86088],
        [48.54100,26.59800],[45.20782,24.60230],[41.89500,22.57300],[41.68700,22.44912],[41.57634,22.40439]
    ], paths=[
        [0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,41,42,43,44,45,46,47,48,49,50,51,52,53,54,55,56,57,58,59,60,61,62,63,64,65,66,67,68,69,70,71,72,73,74,75,76,77,78,79,80,81,82,83,84,85,86,87,88,89,90,91,92,93,94,95,96,97,98,99,100,101,102,103,104,105,106,107,108,109,110,111,112,113,114,115,116,117,118,119,120,121,122,123,124,125,126,127],
        [128,129,130,131,132,133,134,135,136,137,138,139,140,141,142,143,144,145,146,147,148,149,150,151,152,153],
        [154,155,156,157,158,159,160,161,162,163,164,165,166,167,168,169,170,171,172,173,174,175,176,177,178,179,180,181,182,183,184,185,186,187,188,189,190,191,192,193,194,195,196,197,198,199,200],
        [201,202,203,204,205,206,207,208,209,210,211,212,213,214,215,216,217,218,219,220,221,222,223,224,225,226]
    ],convexity=12);
}

module _pilot_logo_svg_frame() {
    polygon(points=[
        [11.09500,18.52800],[11.16456,18.15842],[11.27650,17.79062],[11.54200,17.05100],[12.52700,14.23100],[12.63600,13.98156],
        [12.78325,13.77375],[12.97362,13.60381],[13.21200,13.46800],[23.80800,8.62500],[31.38300,5.15500],[31.71495,5.03772],
        [32.03762,4.99975],[32.35823,5.03941],[32.68400,5.15500],[41.35500,9.14500],[50.91800,13.48600],[51.14180,13.62381],
        [51.30588,13.79875],[51.42552,14.00406],[51.51600,14.23300],[54.68300,23.51300],[55.11100,24.80600],[55.16241,25.09889],
        [55.15273,25.22765],[55.12025,25.34312],[55.06555,25.44421],[54.98922,25.52980],[54.89184,25.59876],[54.77400,25.65000],
        [54.63363,25.68551],[54.50303,25.69577],[54.38261,25.68036],[54.27275,25.63887],[54.17386,25.57091],[54.08634,25.47605],
        [54.01059,25.35388],[53.94700,25.20400],[52.79100,21.82000],[50.50300,15.09000],[50.41472,14.88286],[50.29775,14.71162],
        [50.14441,14.57208],[49.94700,14.46000],[40.72500,10.25700],[32.42100,6.43400],[32.21652,6.35766],[32.00275,6.33256],
        [31.78911,6.35868],[31.58500,6.43600],[28.98975,7.63050],[26.39000,8.81600],[19.06000,12.19200],[14.02900,14.48700],
        [13.86968,14.57648],[13.73573,14.69754],[13.63167,14.84507],[13.56200,15.01400],[12.30800,18.63400],[12.18680,18.87994],
        [12.02388,19.04975],[11.82552,19.13969],[11.59800,19.14600],[11.38258,19.07925],[11.22763,18.95550],[11.13211,18.77250],
        [11.09500,18.52800],[32.01600,58.37300],[31.70291,58.32608],[31.40800,58.22562],[30.84200,57.96200],[23.23800,54.47800],
        [17.64600,51.91900],[13.31600,49.95900],[13.05228,49.81502],[12.83750,49.63513],[12.66997,49.41042],[12.54800,49.13200],
        [12.08050,47.77362],[11.61000,46.41600],[11.57110,46.22571],[11.58002,46.05245],[11.63171,45.90087],[11.72113,45.77562],
        [11.84321,45.68136],[11.99292,45.62273],[12.16520,45.60440],[12.35500,45.63100],[12.50589,45.69441],[12.62012,45.79175],
        [12.70530,45.91647],[12.76900,46.06200],[13.64400,48.48800],[13.69938,48.61295],[13.77974,48.72152],[13.88173,48.81008],
        [14.00200,48.87500],[19.69600,51.48900],[26.03600,54.37200],[31.73500,56.97500],[31.88698,57.02652],[32.03213,57.03912],
        [32.17670,57.01592],[32.32700,56.96000],[40.01400,53.47200],[46.03900,50.69000],[49.93300,48.92300],[50.12709,48.81331],
        [50.27825,48.67550],[50.39453,48.50394],[50.48400,48.29300],[51.59712,45.07075],[52.72300,41.85300],[53.83600,38.65100],
        [53.93950,38.37288],[54.01178,38.24670],[54.11200,38.13900],[54.27655,38.02936],[54.44962,37.97212],[54.63189,37.97883],
        [54.82400,38.06100],[54.99864,38.20798],[55.10063,38.38112],[55.13380,38.57695],[55.10200,38.79200],[54.92737,39.35462],
        [54.73400,39.91200],[53.20537,44.27862],[51.69400,48.65200],[51.59499,48.91117],[51.48073,49.14664],[51.34864,49.35982],
        [51.19612,49.55212],[51.02059,49.72498],[50.81945,49.87980],[50.59012,50.01800],[50.33000,50.14100],[48.85930,50.77830],
        [47.39862,51.44062],[44.48600,52.78600],[35.06300,57.08700],[32.54700,58.23600],[32.28937,58.33487]
    ], paths=[
        [0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,41,42,43,44,45,46,47,48,49,50,51,52,53,54,55,56,57,58,59,60,61,62,63,64,65,66],
        [67,68,69,70,71,72,73,74,75,76,77,78,79,80,81,82,83,84,85,86,87,88,89,90,91,92,93,94,95,96,97,98,99,100,101,102,103,104,105,106,107,108,109,110,111,112,113,114,115,116,117,118,119,120,121,122,123,124,125,126,127,128,129,130,131,132,133,134,135,136,137,138,139,140,141,142]
    ],convexity=12);
}

module _pilot_logo_svg_zero() {
    polygon(points=[
        [6.08400,32.06300],[6.06275,31.80694],[6.00100,31.57150],[5.90175,31.36381],[5.76800,31.19100],[5.65112,31.09881],
        [5.51700,31.03250],[5.36637,30.99244],[5.20000,30.97900],[5.03362,30.99244],[4.88300,31.03250],[4.74887,31.09881],
        [4.63200,31.19100],[4.49825,31.36381],[4.39900,31.57150],[4.33725,31.80694],[4.31600,32.06300],[4.31600,32.42300],
        [4.33725,32.67731],[4.39900,32.91250],[4.49825,33.11994],[4.63200,33.29100],[4.74888,33.38319],[4.88300,33.44950],
        [5.03363,33.48956],[5.20000,33.50300],[5.36638,33.48956],[5.51700,33.44950],[5.65113,33.38319],[5.76800,33.29100],
        [5.90175,33.11994],[6.00100,32.91250],[6.06275,32.67731],[6.08400,32.42300],[4.74800,32.03500],[4.77981,31.76900],
        [4.87050,31.56600],[4.93570,31.49141],[5.01294,31.43650],[5.10134,31.40259],[5.20000,31.39100],[5.29866,31.40259],
        [5.38706,31.43650],[5.46430,31.49141],[5.52950,31.56600],[5.62019,31.76900],[5.65200,32.03500],[5.65200,32.44700],
        [5.61962,32.71131],[5.52800,32.91450],[5.46255,32.98954],[5.38537,33.04494],[5.29752,33.07924],[5.20000,33.09100],
        [5.10248,33.07924],[5.01462,33.04494],[4.93745,32.98954],[4.87200,32.91450],[4.78037,32.71131],[4.74800,32.44700]
    ], paths=[
        [0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31,32,33],
        [34,35,36,37,38,39,40,41,42,43,44,45,46,47,48,49,50,51,52,53,54,55,56,57,58,59]
    ],convexity=12);
}

module _pilot_logo_svg_degree() {
    polygon(points=[
        [7.69500,31.13900],[7.55054,31.15298],[7.41606,31.19306],[7.29443,31.25649],[7.18850,31.34050],[7.10113,31.44232],
        [7.03519,31.55919],[6.99353,31.68833],[6.97900,31.82700],[6.99351,31.96583],[7.03506,32.09544],[7.10071,32.21294],
        [7.18750,32.31550],[7.29248,32.40024],[7.41269,32.46431],[7.54518,32.50485],[7.68700,32.51900],[7.83410,32.50518],
        [7.97056,32.46544],[8.09362,32.40235],[8.20050,32.31850],[8.28845,32.21646],[8.35469,32.09881],[8.39646,31.96813],
        [8.41100,31.82700],[8.39648,31.68833],[8.35481,31.55919],[8.28887,31.44232],[8.20150,31.34050],[8.09557,31.25649],
        [7.97394,31.19306],[7.83946,31.15298],[7.69500,31.13900],[7.69500,31.40300],[7.86669,31.43612],[8.00650,31.52700],
        [8.10056,31.66287],[8.13500,31.83100],[8.10006,31.99344],[8.00550,32.12850],[7.86669,32.22081],[7.69900,32.25500],
        [7.52500,32.22187],[7.38400,32.13100],[7.28950,31.99512],[7.25500,31.82700],[7.28944,31.66119],[7.38350,31.52650],
        [7.52331,31.43606],[7.69500,31.40300]
    ], paths=[
        [0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31,32],
        [33,34,35,36,37,38,39,40,41,42,43,44,45,46,47,48,49]
    ],convexity=12);
}

module _pilot_logo_svg_fuselage_hole_fill() {
    polygon(points=[
        [38.27100,30.40300],[38.71600,31.05300],[38.86927,31.27287],[38.99338,31.49497],[39.08430,31.72002],[39.13800,31.94875],
        [39.15045,32.18189],[39.11762,32.42016],[39.03548,32.66429],[38.90000,32.91500],[38.82100,33.04800],[38.68891,33.35864],
        [38.61500,33.68800],[38.98300,33.49600],[39.40761,33.29600],[39.82462,33.07725],[40.25383,32.89413],[40.47918,32.83291],
        [40.71500,32.80100],[42.26112,32.72387],[43.80800,32.66100],[50.25200,32.36600],[56.51400,32.12100],[57.20845,32.06456],
        [57.54533,32.00674],[57.87412,31.92450],[58.19397,31.81432],[58.50398,31.67269],[58.80329,31.49609],[59.09100,31.28100],
        [59.06612,31.19452],[59.02550,31.13363],[58.92100,31.05600],[58.44269,30.80736],[57.94675,30.61788],[57.43094,30.50095],
        [57.16487,30.47389],[56.89300,30.47000],[51.88300,30.64400],[44.73300,30.87100],[42.98225,30.91550],[41.23300,30.98100],
        [40.88402,30.98661],[40.53645,30.96267],[40.19215,30.90940],[39.85300,30.82700],[38.27100,30.40300]
    ], paths=[
        [0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,41,42,43,44,45,46]
    ],convexity=12);
}

module _pilot_logo_svg_hub_hole_fill() {
    polygon(points=[
        [29.52500,31.25700],[29.29116,31.27809],[29.06814,31.34403],[28.86229,31.45224],[28.67996,31.60017],[28.53036,31.78112],
        [28.42024,31.98596],[28.35224,32.20836],[28.32900,32.44200],[28.35058,32.67750],[28.41275,32.89028],[28.51280,33.07780],
        [28.64800,33.23750],[28.81564,33.36682],[29.01300,33.46322],[29.23736,33.52413],[29.48600,33.54700],[29.72793,33.54293],
        [29.94847,33.47972],[30.14458,33.36753],[30.31325,33.21650],[30.45145,33.03679],[30.55616,32.83853],[30.62435,32.63189],
        [30.65300,32.42700],[30.63657,32.20077],[30.57309,31.98628],[30.46832,31.78909],[30.32800,31.61475],[30.15786,31.46882],
        [29.96366,31.35684],[29.75112,31.28439],[29.52600,31.25700]
    ], paths=[
        [0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31,32]
    ],convexity=12);
}


module _pilot_logo_svg_exact() {
    union() {
        _pilot_logo_svg_compass();
        _pilot_logo_svg_airplane();
        _pilot_logo_svg_frame();
        _pilot_logo_svg_zero();
        _pilot_logo_svg_degree();
    }
}

module _pilot_logo_svg_compass_no_minor_ticks() {
    // The original compass is preserved; only the thin outer graduation band
    // is cleared. The axis (X>28.4) and five inner major marks are outside the cut.
    difference() {
        union() {
            _pilot_logo_svg_compass();
            // Fill only the original center-hole subpath for the print variant.
            _pilot_logo_svg_hub_hole_fill();
        }
        intersection() {
            translate([29.525,32.442]) difference() {
                circle(r=18.65,$fn=256);
                circle(r=15.7,$fn=256);
            }
            translate([-10,-10]) square([38.4,84]);
        }
    }
}

module _pilot_logo_svg_print() {
    union() {
        offset(r=.55,$fn=24) _pilot_logo_svg_compass_no_minor_ticks();
        offset(r=.5,$fn=24) union() {
            _pilot_logo_svg_airplane();
            // Fill only the original central fuselage hole; wing holes stay open.
            _pilot_logo_svg_fuselage_hole_fill();
        }
        offset(r=.55,$fn=24) _pilot_logo_svg_frame();
    }
}



module pilot_kit_logo_exact_2d(width=14) {
    scale([width/56.25337500,-width/56.25337500])
        translate([-32.44268750,-31.68637500]) _pilot_logo_svg_exact();
}

module pilot_kit_logo_print_2d(width=14) {
    scale([width/51.66137500,-width/51.66137500])
        translate([-35.23868750,-31.68637500]) _pilot_logo_svg_print();
}

module pilot_kit_logo_2d(width=14,variant="print") {
    assert(width>0,"Logo width must be positive");
    assert(variant=="print" || variant=="exact","Logo variant must be print or exact");
    if(variant=="exact") pilot_kit_logo_exact_2d(width);
    else pilot_kit_logo_print_2d(width);
}

// Pilot Kit: embedded Nimbus Sans Bold lettering for the 0.4 mm nozzle layout.
// Added 0.18 mm tracking between letters; moved each i dot up 0.22 mm at default width.
// Centered at XY origin; width is actual overall width. No runtime font dependency.
module pilot_kit_wordmark_2d(width=19.66) {
  scale([width,width]) polygon(
    points=[
    [-0.461747519,-0.0293236094],
    [-0.414051456,-0.0293236094],
    [-0.407737057,-0.0291343393],
    [-0.396123563,-0.0269259029],
    [-0.385830134,-0.0226346394],
    [-0.376969772,-0.0163861582],
    [-0.369655479,-0.0083060686],
    [-0.364000257,0.00148002001],
    [-0.360117107,0.0128464983],
    [-0.358119031,0.025667757],
    [-0.357947816,0.0326374412],
    [-0.358113116,0.0394913221],
    [-0.360075938,0.0518615078],
    [-0.363960021,0.0625891996],
    [-0.369723809,0.0716328389],
    [-0.377325743,0.0789508673],
    [-0.386724264,0.0845017263],
    [-0.397877813,0.0882438575],
    [-0.410744833,0.0901357023],
    [-0.417876704,0.0902950877],
    [-0.5,0.0902950877],
    [-0.5,-0.0956279105],
    [-0.461747519,-0.0956279105],
    [-0.461747519,0.00255345848],
    [-0.461747519,0.0584180199],
    [-0.426045203,0.0584180199],
    [-0.422305562,0.0583482888],
    [-0.415673482,0.0575054454],
    [-0.410042074,0.055807618],
    [-0.405393594,0.0532426658],
    [-0.401710299,0.0497984483],
    [-0.398974443,0.0454628246],
    [-0.397168284,0.0402236542],
    [-0.396274076,0.0340687963],
    [-0.396200298,0.0306052782],
    [-0.396274076,0.0270988007],
    [-0.397168284,0.0208753013],
    [-0.398974443,0.0155857003],
    [-0.401710299,0.0112150555],
    [-0.405393594,0.00774842437],
    [-0.410042074,0.00517086459],
    [-0.415673482,0.00346743378],
    [-0.422305562,0.00262318956],
    [-0.426045203,0.00255345848],
    [-0.287317253,0.0420810226],
    [-0.323019569,0.0420810226],
    [-0.323019569,-0.0956279105],
    [-0.287317253,-0.0956279105],
    [-0.287317253,0.101485322],
    [-0.323019569,0.101485322],
    [-0.323019569,0.0696082538],
    [-0.287317253,0.0696082538],
    [-0.207267039,0.0902950877],
    [-0.242969355,0.0902950877],
    [-0.242969355,-0.0956279105],
    [-0.207267039,-0.0956279105],
    [-0.103269178,0.04439211],
    [-0.11103112,0.044174823],
    [-0.125223575,0.0416287823],
    [-0.137719136,0.0366595085],
    [-0.148407604,0.0293898093],
    [-0.157178779,0.0199424924],
    [-0.16392246,0.00844036532],
    [-0.168528447,-0.0049937642],
    [-0.170886541,-0.0202370885],
    [-0.17108764,-0.028566529],
    [-0.170886541,-0.0369367497],
    [-0.168526813,-0.0522258351],
    [-0.163914288,-0.0656711714],
    [-0.157155898,-0.0771592899],
    [-0.148358575,-0.0865767221],
    [-0.137629249,-0.0938099993],
    [-0.125074852,-0.0987456527],
    [-0.110802315,-0.101270214],
    [-0.102990254,-0.101485322],
    [-0.0952261334,-0.101270214],
    [-0.0810107978,-0.0987514895],
    [-0.0684760125,-0.0938391836],
    [-0.0577385148,-0.0866584382],
    [-0.0489150421,-0.0773343959],
    [-0.0421223315,-0.065992199],
    [-0.0374771205,-0.0527569898],
    [-0.0350961464,-0.0377539109],
    [-0.0348928678,-0.0295626874],
    [-0.0350902317,-0.020965218],
    [-0.0374151719,-0.00532965635],
    [-0.0419781999,0.00835102236],
    [-0.0486924629,0.0199838952],
    [-0.0574711086,0.0294760393],
    [-0.0682272842,0.0367345317],
    [-0.0808741373,0.0416664495],
    [-0.0953248153,0.0441788699],
    [-0.102990254,0.0155433636],
    [-0.0993608132,0.0154060805],
    [-0.0926748006,0.013806079],
    [-0.086738008,0.0107008666],
    [-0.081619077,0.00618523398],
    [-0.0773866491,0.000353971926],
    [-0.0741093659,-0.00669812891],
    [-0.0718558689,-0.0148762778],
    [-0.0706947996,-0.0240856841],
    [-0.0705951838,-0.0290845313],
    [-0.0706988465,-0.0338492814],
    [-0.071899373,-0.0427040397],
    [-0.0742135734,-0.0506440445],
    [-0.0775545952,-0.0575525585],
    [-0.0818355858,-0.0633128442],
    [-0.0869696926,-0.0678081645],
    [-0.0928700632,-0.070921782],
    [-0.0994498449,-0.0725369594],
    [-0.102990254,-0.0726764216],
    [-0.106578603,-0.0725388272],
    [-0.113215586,-0.0709388257],
    [-0.119135569,-0.0678410844],
    [-0.124261504,-0.0633478654],
    [-0.128516345,-0.0575614305],
    [-0.131823046,-0.0505840415],
    [-0.13410456,-0.0425179604],
    [-0.135283841,-0.0334654491],
    [-0.135385324,-0.028566529],
    [-0.135283841,-0.0236607603],
    [-0.13410456,-0.0146000774],
    [-0.131823046,-0.00653119456],
    [-0.128516345,0.000445027027],
    [-0.124261504,0.00622772636],
    [-0.119135569,0.0107160424],
    [-0.113215586,0.0138091142],
    [-0.106578603,0.0154060805],
    [0.0617015519,0.0392917792],
    [0.0418182308,0.0392917792],
    [0.0418182308,0.0762691778],
    [0.00611591486,0.0762691778],
    [0.00611591486,0.0392917792],
    [-0.0114563188,0.0392917792],
    [-0.0114563188,0.0155433636],
    [0.00611591486,0.0155433636],
    [0.00611591486,-0.0690902515],
    [0.00620556911,-0.0730689703],
    [0.00728445532,-0.0801717351],
    [0.00944829808,-0.0862514141],
    [0.0127031677,-0.0913108091],
    [0.0170551346,-0.0953527217],
    [0.0225102691,-0.0983799536],
    [0.0290746414,-0.100395307],
    [0.036754322,-0.101401582],
    [0.0410611505,-0.101485322],
    [0.0468986385,-0.101390687],
    [0.0568353183,-0.100060815],
    [0.0617015519,-0.0986960782],
    [0.0617015519,-0.0737124263],
    [0.0572586856,-0.0743300445],
    [0.0535728996,-0.0744695067],
    [0.050254447,-0.0743810976],
    [0.0456204428,-0.0730120025],
    [0.0429831135,-0.0696574392],
    [0.0418904523,-0.0637010347],
    [0.0418182308,-0.0594075921],
    [0.0418182308,0.0155433636],
    [0.0617015519,0.0155433636],
    [0.207067846,-0.0333879355],
    [0.226194087,-0.0135046144],
    [0.287119133,-0.0956279105],
    [0.332783033,-0.0956279105],
    [0.250659737,0.0102039548],
    [0.324853612,0.0902950877],
    [0.279747561,0.0902950877],
    [0.207067846,0.00868979403],
    [0.207067846,0.0902950877],
    [0.168815365,0.0902950877],
    [0.168815365,-0.0956279105],
    [0.207067846,-0.0956279105],
    [0.396002139,0.0420810226],
    [0.360299823,0.0420810226],
    [0.360299823,-0.0956279105],
    [0.396002139,-0.0956279105],
    [0.396002139,0.101485322],
    [0.360299823,0.101485322],
    [0.360299823,0.0696082538],
    [0.396002139,0.0696082538],
    [0.5,0.0392917792],
    [0.480116679,0.0392917792],
    [0.480116679,0.0762691778],
    [0.444414363,0.0762691778],
    [0.444414363,0.0392917792],
    [0.426842129,0.0392917792],
    [0.426842129,0.0155433636],
    [0.444414363,0.0155433636],
    [0.444414363,-0.0690902515],
    [0.444504017,-0.0730689703],
    [0.445582903,-0.0801717351],
    [0.447746746,-0.0862514141],
    [0.451001616,-0.0913108091],
    [0.455353583,-0.0953527217],
    [0.460808717,-0.0983799536],
    [0.46737309,-0.100395307],
    [0.47505277,-0.101401582],
    [0.479359599,-0.101485322],
    [0.485197087,-0.101390687],
    [0.495133766,-0.100060815],
    [0.5,-0.0986960782],
    [0.5,-0.0737124263],
    [0.495557134,-0.0743300445],
    [0.491871348,-0.0744695067],
    [0.488552895,-0.0743810976],
    [0.483918891,-0.0730120025],
    [0.481281562,-0.0696574392],
    [0.4801889,-0.0637010347],
    [0.480116679,-0.0594075921],
    [0.480116679,0.0155433636],
    [0.5,0.0155433636]
    ],
    paths=[
    [0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22],
    [23,24,25,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,41,42,43],
    [44,45,46,47],
    [48,49,50,51],
    [52,53,54,55],
    [56,57,58,59,60,61,62,63,64,65,66,67,68,69,70,71,72,73,74,75,76,77,78,79,80,81,82,83,84,85,86,87,88,89,90,91],
    [92,93,94,95,96,97,98,99,100,101,102,103,104,105,106,107,108,109,110,111,112,113,114,115,116,117,118,119,120,121,122,123,124,125,126,127],
    [128,129,130,131,132,133,134,135,136,137,138,139,140,141,142,143,144,145,146,147,148,149,150,151,152,153,154,155,156,157,158],
    [159,160,161,162,163,164,165,166,167,168,169,170],
    [171,172,173,174],
    [175,176,177,178],
    [179,180,181,182,183,184,185,186,187,188,189,190,191,192,193,194,195,196,197,198,199,200,201,202,203,204,205,206,207,208,209]
    ],convexity=10);
}

// H09: same full-height rigid T profile turned toward the front end.
// It avoids the I/O recess and original front screw axis. Insertion remains
// along -Z, and the original closed front-frame cap prevents +Z withdrawal.
module h09_right_lower_key_pose() {
    translate([h09_right_lower_key_x,h09_right_lower_key_y_offset,0])
        rotate([0,0,90]) children();
}
module h10_c_slot_corner_and_root_supports() {
    for(side=[0,1])
        translate([side?98:0,0,0]) scale([side?-1:1,1,1]) {
            // H11: restore the prior exterior chamfer by removing only the
            // H10 triangular corner fill; keep the existing H09 web and root rib.
            // Previously checked front-root zone only: X-12.2..-8.65,
            // Y80.85..82.87, Z2.38..22.00. .02 embed joins floor and cheek.
            translate([-12.2,82.87,2.38]) rotate([90,0,90])
                linear_extrude(3.55)
                    polygon([[0,0],[-2.02,0],[0,19.62]]);
        }
}

module h09_rear_corner_webs() {
    // Historical candidate formally adopted: +0.55 along the outer 45-degree
    // normal. Inner slide faces, armor and SMA axes are not moved.
    for(side=[0,1])
        translate([side?98:0,0,0]) scale([side?-1:1,1,1])
            linear_extrude(height=split_z)
                polygon([[-12.2,86.3],[-10,88.5],
                         [-10-h09_rear_web_growth*sqrt(2),88.5],
                         [-12.2,86.3+h09_rear_web_growth*sqrt(2)]]);
}
assert(h09_right_lower_key_x==107.5 && h09_right_lower_key_y_offset==8.5);
assert(h09_rear_web_growth==.55 && armor_key_right_ys==[56,66]);

// Local XY T profile: stem at the armor, wide head behind the receiver's retaining shoulders.
module armor_key_xy(yc) {
    translate([0,yc]) polygon([
        [armor_key_root_x,-armor_key_neck_w/2],
        [armor_key_head_x0,-armor_key_neck_w/2],
        [armor_key_head_x0,-armor_key_head_w/2],
        [armor_key_head_x1,-armor_key_head_w/2],
        [armor_key_head_x1,armor_key_head_w/2],
        [armor_key_head_x0,armor_key_head_w/2],
        [armor_key_head_x0,armor_key_neck_w/2],
        [armor_key_root_x,armor_key_neck_w/2]
    ]);
}
// Finite positive halfspace above z=ax*x+ay*y+c; only used inside the key envelope.
module armor_key_above_plane(ax,ay,c,yc) {
    multmatrix([[1,0,0,0],[0,1,0,0],[ax,ay,1,c],[0,0,0,1]])
        translate([-30,yc-10,0]) cube([30,20,60]);
}
module armor_rigid_key(yc) {
    // Continuous upward-growing underside: 45deg in X, and additional rises under both head wings.
    // Printed in the assembly orientation, no tip or thin spring begins as a floating island.
    c=armor_key_root_z-armor_key_root_x;
    intersection() {
        translate([0,0,armor_key_root_z])
            linear_extrude(armor_key_top_z-armor_key_root_z) armor_key_xy(yc);
        armor_key_above_plane(1,0,c,yc);
        armor_key_above_plane(1,1,c-yc-armor_key_neck_w/2,yc);
        armor_key_above_plane(1,-1,c+yc-armor_key_neck_w/2,yc);
    }
}
module armor_receiver_body_local(yc,z0,z1) {
    translate([armor_receiver_x0,yc-armor_receiver_half_y,z0])
        cube([armor_receiver_x1-armor_receiver_x0,2*armor_receiver_half_y,z1-z0]);
}
module armor_receiver_bodies() {
    for(yc=armor_key_left_ys) armor_receiver_body_local(yc,armor_receiver_z0,split_z);
    for(yc=armor_key_right_ys) mirror_lr() armor_receiver_body_local(yc,armor_receiver_z0,split_z);
    intersection() {
        envelope_outline(armor_receiver_z0,split_z-armor_receiver_z0);
        h09_right_lower_key_pose() armor_receiver_body_local(0,armor_receiver_z0,split_z);
    }
}
module armor_key_receiver_local(yc) {
    translate([0,0,armor_key_floor_z])
        linear_extrude(split_z-armor_key_floor_z+1)
            offset(delta=fit) armor_key_xy(yc);
}
module armor_bezel_caps() {
    // Lid underside Z24.15 leaves0.25 above each key's Z23.90 top.
    // Existing shell screws close this exit; no new screw or elastic latch is added.
    for(yc=armor_key_left_ys) armor_receiver_body_local(yc,split_z,roof_bottom_z+eps);
    for(yc=armor_key_right_ys) mirror_lr() armor_receiver_body_local(yc,split_z,roof_bottom_z+eps);
    h09_right_lower_key_pose() armor_receiver_body_local(0,split_z,roof_bottom_z+eps);
}


module front_root_rib_positive_x(x,y0,y1) {
    // Right triangle in X/Z; .02 internal embed joins the existing wall and roof.
    translate([0,y1,0]) rotate([90,0,0]) linear_extrude(y1-y0)
        polygon([[x-eps,roof_bottom_z-front_root_rib_run-eps],
                 [x+front_root_rib_run,roof_bottom_z],
                 [x+front_root_rib_run,roof_bottom_z+eps],
                 [x-eps,roof_bottom_z+eps]]);
}

module frontplate_side_root_ribs() {
    // Derive the inner face of the retained side support wall; do not move its outer fit face.
    inner_x = case_x0+guard_inner_inset+guard_gap+guard_wall;
    front_root_rib_positive_x(inner_x,case_mounts[0][1],case_mounts[2][1]);
    mirror_lr() front_root_rib_positive_x(inner_x,case_mounts[0][1],case_mounts[2][1]);
    // The recessed I/O section has its own inward face, so the rib follows it.
    translate([2*io_inner_x,0,0]) mirror([1,0,0])
        front_root_rib_positive_x(io_inner_x,6.5,49.5);
}

module frontplate_alignment_root_bridge() {
    // Join the .25 gap ONLY at/above split_z; the 1.8 mm insertion remains identical.
    translate([case_x0,case_y0+wall-eps,split_z])
        cube([case_l,fit+2*eps,roof_bottom_z-split_z+eps]);
}

module frontplate_root_reinforcement() {
    frontplate_side_root_ribs();
    frontplate_alignment_root_bridge();
}

module floor_vent_cuts() {
    // Restore ONLY the six original effective short vents. The old long slots remain absent.
    // Nominal XY bounds, radii and the calibrated 2.4 mm floor are preserved.
    for(x=floor_vent_xs)
        translate([x-floor_vent_width/2,floor_vent_y0,-.01])
            linear_extrude(floor_t+.02)
                rrect(floor_vent_width,floor_vent_length,floor_vent_radius);
}


// Old catch cartridge and rail definitions were removed; references below are visual only.







module sd_thumb_reference() {
    translate([sd_x,sd_thumb_y,sd_thumb_z]) sphere(d=sd_thumb_d,$fn=72);
}
module sd_card_reference(front_y=52.5,z=sd_z) {
    // Standard-sized 11 x 15 x 1 mm microSD envelope for geometric inspection, not connector CAD.
    translate([sd_x-5.5,front_y,z-.5]) cube([11,15,1]);
}
module sd_card_free_reference() { sd_card_reference(65.0); }



// ---- 明确打印方向 / A1 mini 180×180 ----
module print_base(px=5,py=5) { translate([px-case_x0,py-case_y0,0]) base_body(); }
module print_frontplate(px=5,py=5) {
    translate([px+15,py+case_y1,case_h]) rotate([180,0,0]) bezel_body();
}
module print_left_guard(px=5,py=5) {
    // Upright on the existing lower edge; rigid keys grow from their continuous ramps.
    translate([px-armor_x0,py-armor_y0,-guard_bottom]) left_guard_body();
}
module print_right_guard(px=49,py=5) {
    translate([px-(case_x0+case_x1-armor_end_inner),py-armor_y0,-guard_bottom]) right_guard_body();
}
module print_sd_lid(px=94,py=10) {
    translate([px-service_x0,py+service_y0+service_w+.7,case_h]) rotate([180,0,0]) service_lid_body();
}
module print_rf_panel(px=5,py=125) {
    translate([px-rf_wing_x0,py-panel_z0,case_y1]) rotate([-90,0,0]) rf_panel_body();
}
module print_spacers(px=9,py=164) {
    for(i=[0:3]) translate([px+i*11,py,0]) spacer();
}
module plate_reference() { if(show_plate) %color([.2,.3,.4,.1]) translate([0,0,-.3]) cube([180,180,.3]); }
module plate_1() { assert(case_l+48<=180 && case_w+65<=175); print_base(24,65); plate_reference(); }
module plate_2() { print_frontplate(26,65); plate_reference(); }
module plate_3() {
    assert(armor_y1-armor_y0+10<=180 && 168<=175,"黑件排版须保留平台5mm边界");
    print_left_guard(); print_right_guard(); print_sd_lid();  print_rf_panel(); print_spacers(); plate_reference();
}
if(part=="plate_1") plate_1();
if(part=="base") print_base();
if(part=="plate_2") plate_2();
if(part=="bezel" || part=="frontplate") print_frontplate();
if(part=="plate_3") plate_3();
if(part=="left_guard") print_left_guard();
if(part=="right_guard") print_right_guard(5,5);
if(part=="guards") { print_left_guard(); print_right_guard(); }
if(part=="service_lid" || part=="sd_lid") print_sd_lid(5,5);
if(part=="rf_panel") print_rf_panel(5,5);
if(part=="spacers") print_spacers(9,9);
if(part=="assembly") assembly();
if(part=="side_guards_exploded") side_guards_exploded();
if(part=="battery_section") battery_section();
if(part=="rf_panel_inside") rf_panel_inside();
if(part=="sma_section") sma_section();
if(part=="left_snap_section") snap_section(false);
if(part=="right_snap_section") snap_section(true);
if(part=="exploded") assembly(true);
if(part=="fit" || part=="envelope") fit_preview();
if(part=="section") intersection() { assembly(); translate([sd_x-12,case_y0-1,-1]) cube([24,case_w+40,guard_top+2]); }
// H06 local journal revision; original H05 axis and running clearances retained.
h05_axis_x=74.35;
h05_axis_z=25.95;
h05_journal_r=1.8;
h05_radial_fit=.20;
h05_axial_fit=.20;
h05_half_split=.15;
h05_root_x=service_x0+service_l-3;
h05_cap_over_axis=0;
h05_bottom_bevel=1.80;
h05_shape_clear=.20;
h05_sweep_step=5;
h05_bearing_ys=[[68.95,70.55],[84.25,85.85]];
h05_ear_ys=[[66.55,68.75],[81.85,84.05]];
// Both integral journals face +Y. No new axial insertion slots in the top roof.
h06_rear_ear_stop_y1=h05_ear_ys[1][0]-h05_axial_fit;
h06_rear_ear_stop_t=1.2;
h06_rear_ear_stop_y0=h06_rear_ear_stop_y1-h06_rear_ear_stop_t;
h06_assembly_slide=1.8;
h05_bridge_x0=h05_axis_x-4.0;
h05_bridge_x1=h05_axis_x+4.0;
h05_bridge_y0=76.75;
h05_bridge_floor=h05_axis_z-(h05_journal_r+h05_radial_fit)-1.4;
h05_open_angle=0;
h05_check_angle=0;

assert(abs(case_y1-88.5)<.001 && abs(pcb_y1-76)<.001,
       "H05 is only the C99 /79mm-board review candidate");
assert(abs(case_h-29.15)<.001 && abs(roof_bottom_z-26.95)<.001);
assert(abs(service_x0-30.8)<.001 && abs(service_y0-65.15)<.001 &&
       abs(service_l-40)<.001 && abs(service_w-23.35)<.001);
assert(h05_bridge_y0>pcb_y1,
       "Bridge must remain behind physical PCB edge; not RF qualification");
assert(case_h-(h05_axis_z+h05_journal_r+h05_radial_fit)>=1.1999);
assert(case_h-h05_axis_z>h05_journal_r+h05_radial_fit+.5);

module h05_ycyl(x,y,z,r,length) {
    translate([x,y,z]) rotate([-90,0,0])
        cylinder(r=r,h=length,$fn=64);
}
module h05_turn(a=0) {
    translate([h05_axis_x,0,h05_axis_z]) rotate([0,a,0])
        translate([-h05_axis_x,0,-h05_axis_z]) children();
}
module h05_ear_profile(clear=0) {
    offset(delta=clear) union() {
        translate([h05_axis_x,h05_axis_z])
            circle(r=h05_journal_r,$fn=64);
        translate([h05_root_x,h05_axis_z])
            square([h05_axis_x-h05_root_x,case_h-h05_axis_z]);
    }
}
module h05_ear_prism(y0,y1,clear=0) {
    translate([0,y1,0]) rotate([90,0,0])
        linear_extrude(y1-y0,convexity=8)
            h05_ear_profile(clear);
}
module h05_moving_ears() {
    for(v=h05_ear_ys) h05_ear_prism(v[0],v[1]);
    h05_ycyl(h05_axis_x,h05_ear_ys[0][1]-eps,
        h05_axis_z,h05_journal_r,
        h05_bearing_ys[0][1]-h05_ear_ys[0][1]+eps);
    h05_ycyl(h05_axis_x,h05_ear_ys[1][1]-eps,
        h05_axis_z,h05_journal_r,
        h05_bearing_ys[1][1]-h05_ear_ys[1][1]+eps);
}
module h05_ear_sweep() {
    // Collapse before F5 normalization to avoid exponential CSG expansion.
    render(convexity=10)
    union() for(v=h05_ear_ys, a=[0:h05_sweep_step:90-h05_sweep_step])
        hull() {
            h05_turn(a)
                h05_ear_prism(v[0]-h05_shape_clear,
                    v[1]+h05_shape_clear,h05_shape_clear);
            h05_turn(a+h05_sweep_step)
                h05_ear_prism(v[0]-h05_shape_clear,
                    v[1]+h05_shape_clear,h05_shape_clear);
        }
}
module h05_upper_seat_blanks() {
    for(v=h05_bearing_ys)
        translate([service_x0+service_l+service_gap,
                   v[0],h05_axis_z+h05_half_split])
            cube([h05_bridge_x1-(service_x0+service_l+service_gap),
                  v[1]-v[0],case_h-(h05_axis_z+h05_half_split)]);
}
module h05_journal_bores() {
    for(v=h05_bearing_ys)
        h05_ycyl(h05_axis_x,v[0]-h05_axial_fit,h05_axis_z,
            h05_journal_r+h05_radial_fit,
            v[1]-v[0]+2*h05_axial_fit);
}
module h06_front_bearing_blank() {
    // Short through-bore seat integral with the front frame. No beam over IFA.
    translate([service_x0+service_l+service_gap,
               h05_bearing_ys[0][0],h05_bridge_floor])
        cube([h05_bridge_x1-(service_x0+service_l+service_gap),
              h05_bearing_ys[0][1]-h05_bearing_ys[0][0],
              case_h-h05_bridge_floor]);
}

// H08: eccentric root support for the front SD bearing. The functional bore,
// journal and Y68.95 front mating face retain their exact H06 dimensions.
// A 1.6 x 1.6 mm lower section is embedded in the bearing's X+ leg. It grows
// toward the fixed frame in X+ and away from the front ear in Y+, ending in
// a 4.8 x 4.8 mm footprint. Both root profiles meet the roof with an R1 fillet.
h08_root_x0=h05_axis_x+2.40;          // 76.75; 0.40 beyond the bore's X+ edge
h08_root_x1=h05_bridge_x1;           // 78.35, original bearing side
h08_root_y0=h05_bearing_ys[0][0];    // 68.95, original front mating plane
h08_root_y1=h05_bearing_ys[0][1];    // 70.55, original bearing back
h08_root_run=3.20;
h08_root_height=roof_bottom_z-h05_bridge_floor; // 4.40
h08_root_fillet_r=1.00;
h08_root_arc_steps=12;
h08_root_k=h08_root_height-h08_root_fillet_r;
// Tangent line from the original lower corner to the root fillet. The arc
// lies inside the simple 3.2 mm-run support envelope (no hidden enlargement).
h08_root_slope=(h08_root_run*h08_root_k-h08_root_fillet_r*
    sqrt(pow(h08_root_k,2)+pow(h08_root_run,2)-pow(h08_root_fillet_r,2)))/
    (pow(h08_root_k,2)-pow(h08_root_fillet_r,2));
h08_root_tangent_angle=180-atan(h08_root_slope);

assert(h08_root_x0-(h05_axis_x+h05_journal_r+h05_radial_fit)>=.3999);
assert(h08_root_y1+h08_root_run<h05_bridge_y0);
assert(h08_root_fillet_r>0 && h08_root_k>h08_root_fillet_r);

function h08_root_profile(lo,edge)=concat(
    [[lo,h05_bridge_floor],[edge,h05_bridge_floor]],
    [for(i=[0:h08_root_arc_steps])
        let(a=h08_root_tangent_angle+(90-h08_root_tangent_angle)*i/h08_root_arc_steps)
        [edge+h08_root_run+h08_root_fillet_r*cos(a),
         roof_bottom_z-h08_root_fillet_r+h08_root_fillet_r*sin(a)]],
    [[edge+h08_root_run,roof_bottom_z+eps],[lo,roof_bottom_z+eps]]);

module h08_hinge_root_reinforcement() {
    intersection() {
        h06_x_prism(h08_root_x0,h08_root_x1+h08_root_run,
                   h08_root_profile(h08_root_y0,h08_root_y1));
        translate([0,h08_root_y1+h08_root_run,0]) rotate([90,0,0])
            linear_extrude(h08_root_y1+h08_root_run-h08_root_y0,convexity=8)
                polygon(h08_root_profile(h08_root_x0,h08_root_x1));
    }
}
module h06_inward_assembly_sweep() {
    // The frame is removed from the PCB/RF assembly. Inward -90 degrees is an
    // assembly pose only; normal use remains 0..90 degrees outward.
    render(convexity=12)
    union() {
        hull() for(s=[-h06_assembly_slide,0])
            translate([0,s,0]) h05_turn(-90) h07_door_h06_baseline();
        for(a=[-90:h05_sweep_step:-h05_sweep_step]) hull() {
            h05_turn(a) h07_door_h06_baseline();
            h05_turn(a+h05_sweep_step) h07_door_h06_baseline();
        }
    }
}
module h06_inward_assembly_relief() {
    // Preserve the complete calibrated roof and screen seat. Only the hidden
    // underside can be relieved for the temporary inward assembly movement.
    render(convexity=12)
    union() {
        intersection() {
            // Existing .20 mm shape clearance, confined to the hidden X/Z
            // sweep. The fixed bearing blanks are restored after this cut.
            union() for(dx=[-h05_shape_clear,h05_shape_clear],
                        dz=[-h05_shape_clear,h05_shape_clear])
                translate([dx,0,dz]) h06_inward_assembly_sweep();
            translate([service_x0-3,service_y0-3,-30])
                cube([h05_bridge_x1-service_x0+4,service_w+6,roof_bottom_z+30]);
        }
        // Include the circular end of each ear throughout the entry stroke,
        // not just the narrow journal. Roof remains 29.15-(25.95+2)=1.20 mm.
        for(i=[0:1]) {
            y0=h05_ear_ys[i][0]-h06_assembly_slide-h05_shape_clear;
            h05_ycyl(h05_axis_x,y0,h05_axis_z,
                     h05_journal_r+h05_radial_fit,
                     h05_bearing_ys[i][1]+h05_axial_fit-y0);
        }
    }
}
module h05_bridge_blank(clear=0) {
    top=h05_axis_z-h05_half_split+clear;
    x0=h05_bridge_x0-clear;
    x1=h05_bridge_x1+clear;
    z0=h05_bridge_floor-clear;
    translate([x0,h05_bridge_y0-clear,z0])
        cube([x1-x0,rf_y-(h05_bridge_y0-clear)+eps,top-z0]);
    translate([x0,0,0]) rotate([90,0,90])
        linear_extrude(x1-x0,convexity=8)
            polygon([[rf_y-eps,z0],[case_y1,z0],
                     [case_y1,split_z],[rf_y-eps,top]]);
}
module h05_lower_bridge() {
    difference() {
        h05_bridge_blank();
        // Leave a 1.20 mm solid shoulder immediately before the rear ear.
        // At nominal closure it has the same 0.20 mm axial fit. RF panel
        // removal releases that shoulder for inward -90-degree axial insertion.
        for(v=[[h05_bridge_y0-eps,h06_rear_ear_stop_y0],
               [h06_rear_ear_stop_y1,rf_y+eps]])
            h05_ycyl(h05_axis_x,v[0],h05_axis_z,
                h05_journal_r+h05_radial_fit,v[1]-v[0]);
    }
}
module h05_lid_taper_envelope() {
    hull() {
        rr3([service_x0,service_y0,roof_bottom_z-eps],
            [service_l-h05_bottom_bevel*(lid_t+eps)/lid_t,
             service_w,eps],service_r);
        rr3([service_x0,service_y0,case_h],
            [service_l,service_w,eps],service_r);
    }
}
module h05_right_underside_bevel() {
    xr=service_x0+service_l;
    difference() {
        translate([xr-service_r-h05_bottom_bevel-1,
                   service_y0-1,roof_bottom_z-eps])
            cube([service_r+h05_bottom_bevel+2,
                  service_w+2,lid_t+2*eps]);
        h05_lid_taper_envelope();
    }
}
module h07_frame_h06_baseline() {
    difference() {
        union() {
            difference() { h05_bezel_original(); h06_inward_assembly_relief(); }
            // Restore intact fixed seats after the whole-lid underside sweep:
            // convex hulls between different Y features must not open the bore.
            h05_upper_seat_blanks(); h06_front_bearing_blank();
        }
        h05_ear_sweep();
        h05_journal_bores();
        h05_bridge_blank(h05_radial_fit);
    }
}
module h07_door_h06_baseline() {
    union() {
        difference() { h05_lid_original(); h05_right_underside_bevel(); }
        h05_moving_ears();
    }
}
module bezel_body() {
    difference() {
        union() {
            h07_frame_h06_baseline();
            h07_frame_upper_stops();
            h08_hinge_root_reinforcement();
        }
        // H09: the old insertion lip crosses the new front-facing receiver.
        // Relieve only the lip below the original split plane; the Z24.15+
        // retaining cap and glass support remain in their original positions.
        h09_right_lower_key_pose()
            armor_receiver_body_local(0,split_z-2.1,split_z);
    }
}
module service_lid_body() {
    union() { h07_door_h06_baseline(); h07_door_upper_stops(); }
}
module rf_panel_body() {
    union() { h05_rf_panel_original(); h05_lower_bridge(); }
}
module h05_moving_lid(a=0) { h05_turn(a) service_lid_body(); }
module h05_review_assembly(a=0) {
    color([.50,.53,.56]) bezel_body();
    color([.23,.25,.29]) rf_panel_body();
    color([.15,.39,.65]) h05_moving_lid(a);
    %color([.1,.55,.25,.3])
        translate([pcb_x0,pcb_y0,pcb_z]) cube([pcb_l,pcb_w,pcb_t]);
}
module h05_collision(a=0) {
    intersection() {
        h05_moving_lid(a);
        union() { bezel_body(); rf_panel_body(); }
    }
}
module h05_closed_cam_contact_mask() {
    translate([service_x0-2,sd_latch_side_y-.5,roof_bottom_z-.5])
        cube([4,sd_hook_w+1,4]);
}
module h05_collision_without_cam(a=0) {
    difference() { h05_collision(a); h05_turn(a) h05_closed_cam_contact_mask(); }
}
if(part=="h05_review") h05_review_assembly(h05_open_angle);
if(part=="h05_frame_assembly") bezel_body();
if(part=="h05_lid_assembly") service_lid_body();
if(part=="h05_rf_assembly") rf_panel_body();
if(part=="h05_collision") h05_collision(h05_check_angle);
if(part=="h05_collision_without_cam") h05_collision_without_cam(h05_check_angle);
if(part=="h05_upper_seats") difference(){h05_upper_seat_blanks();h05_journal_bores();}
if(part=="h05_bridge") h05_lower_bridge();
if(part=="h05_ears") h05_moving_ears();
