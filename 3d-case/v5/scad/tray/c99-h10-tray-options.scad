// PILOT KIT C99 / H10 — A no tray / B integral shallow tray.
// The tray geometry is retained byte-for-byte in source from H09; H10 changes only SMA ends.
// The shared baseline is reconstructed; this is not a recovered production file.
// All output coordinates are assembly coordinates unless selector ends _print.
// X+ USB side; Y+ SD / SMA end; Z+ display side; units millimetres.
// The B tray unavoidably overlaps the IFA-band XY projection. Mechanical
// clearance is not RF qualification. No production slicer profile is embedded.

use <../baseline/c99-h10-shared-review.scad>

tray_part = "B_rf_with_tray"; // [A_rf_without_tray,B_rf_with_tray,B_added_geometry,B_rf_with_tray_print,QA_overlap]
$fn = 64;

// Retained tray parameters. H10 does not alter the tray or its SD clearance.
btray_outer_x0 = 40.2;
btray_outer_x1 = 61.4;
btray_side_t = 1.6;
btray_inner_x0 = btray_outer_x0 + btray_side_t; // 41.8
btray_inner_x1 = btray_outer_x1 - btray_side_t; // 59.8; 18.0 clear
btray_front_y = 62.65; // Retained old tray front datum, not a moved SD connector.
btray_back_y = 82.3;
btray_rear_t = 1.6;
btray_rear_inner_y = btray_back_y - btray_rear_t; // 80.7
btray_floor_z = 16.25; // Retained calibrated old tray floor datum.
btray_floor_t = 1.2;
btray_floor_top = btray_floor_z + btray_floor_t; // 17.45; DO NOT raise.
btray_wall_top = 20.65;
btray_front_lip_top = 18.65;
btray_front_lip_flat = 0.4;
btray_front_lip_run = 1.2;
btray_rf_inner_y = 86.3; // Frozen C99 RF inner-plane reference.
btray_join_overlap = 0.02; // Positive material overlap, never a coplanar butt join.
btray_root_end_y = btray_rf_inner_y + btray_join_overlap; // 86.32
btray_union_overlap = 0.02;

assert(abs((btray_inner_x1-btray_inner_x0)-18)<0.000001);
assert(abs(btray_floor_top-17.45)<0.000001);
assert(abs(btray_front_lip_top-btray_floor_top-btray_front_lip_run)<0.000001,
       "Front lip must rise at 45 degrees when RF outer face lies on bed");
assert(btray_front_lip_top < 19.3, "Do not obstruct the frozen SD bottom plane");
assert(btray_root_end_y > btray_rf_inner_y);

// Extrude a YZ polygon along X without changing assembly coordinates.
module btray_x_prism(x0,x1,yz) {
    translate([x0,0,0]) rotate([90,0,90])
        linear_extrude(height=x1-x0,convexity=4) polygon(yz);
}

module btray_floor() {
    // Continuous floor through the rear root; no unbonded separate floor piece.
    translate([btray_outer_x0,btray_front_y,btray_floor_z])
        cube([btray_outer_x1-btray_outer_x0,
              btray_root_end_y-btray_front_y,btray_floor_t]);
}

module btray_side_walls() {
    // Start inside the floor by .02 so unions are genuine overlapping solids.
    for (x0=[btray_outer_x0,btray_inner_x1])
        translate([x0,btray_front_y,btray_floor_top-btray_union_overlap])
            cube([btray_side_t,btray_root_end_y-btray_front_y,
                  btray_wall_top-btray_floor_top+btray_union_overlap]);
}

module btray_rear_root() {
    // Rear wall Y80.7..82.3 continues as a solid 4.02-mm root to the RF panel.
    // Full 21.2 x4.4 section connects to the unchanged RF material at Y86.3.
    // Root overlaps the RF plate by .02 mm; no screw, spring, pin or sliding key.
    translate([btray_outer_x0,btray_rear_inner_y,btray_floor_z])
        cube([btray_outer_x1-btray_outer_x0,
              btray_root_end_y-btray_rear_inner_y,
              btray_wall_top-btray_floor_z]);
}

module btray_front_low_lip() {
    // Outer-face-down printing progresses from high assembly Y to low Y.
    // The lip grows 1.2 mm in Z over 1.2 mm in Y, avoiding a trapped horizontal
    // roof over the cup. A .4-mm front landing is a local review parameter.
    lip_ramp_start = btray_front_y+btray_front_lip_flat+btray_front_lip_run;
    lip_ramp_end = btray_front_y+btray_front_lip_flat;
    btray_x_prism(btray_outer_x0,btray_outer_x1,[
        [btray_front_y,btray_floor_top-btray_union_overlap],
        [btray_front_y,btray_front_lip_top],
        [lip_ramp_end,btray_front_lip_top],
        [lip_ramp_start,btray_floor_top],
        [lip_ramp_start,btray_floor_top-btray_union_overlap]
    ]);
}

module tray_added_geometry() {
    // This selector is an inspection mesh, NOT a separately assembled tray part.
    union() {
        btray_floor();
        btray_side_walls();
        btray_rear_root();
        btray_front_low_lip();
    }
}

module rf_without_tray() {
    // Import original geometry as a module, including all labels, ports, wings,
    // antirotation seats and the H05 lower bridge. Do not reconstruct its shape.
    rf_panel_body();
}

module rf_with_tray() {
    union() {
        rf_panel_body();
        tray_added_geometry();
    }
}

module rf_with_tray_print() {
    // RF outer face Y88.5 lies on bed: Xp=X+11,Yp=Z-2.4,Zp=88.5-Y.
    // Candidate pose only; no claim of validated slicer settings or real print.
    translate([11,-2.4,88.5]) rotate([-90,0,0]) rf_with_tray();
}

if(tray_part=="A_rf_without_tray") rf_without_tray();
if(tray_part=="B_rf_with_tray") rf_with_tray();
if(tray_part=="B_added_geometry") tray_added_geometry();
if(tray_part=="B_rf_with_tray_print") rf_with_tray_print();
if(tray_part=="QA_overlap") intersection() {rf_panel_body();tray_added_geometry();}
