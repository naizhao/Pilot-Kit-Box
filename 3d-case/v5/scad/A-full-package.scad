// PILOT KIT C99 / H10 FULL GEOMETRY PACKAGE — A / B.
// H10 reinforces both complete SMA C-slot ends; the matched SMA panel is 2 mm shorter.
// All H09 fixes are retained; the H09 frame, armor, SD door and spacers are frozen.
// H08 6.0 mm spacers, reinforced SD root and H07 locators retained; calibrated datums unchanged.
// Four project profiles are separate unsliced final project files; see README.md.
// A=without tray, B=integral shallow tray. Use only ONE variant of plate4.
// All parts are mm, scale1.0, A1 mini 180x180; 0.4mm nozzle remains intended.
use <baseline/c99-h10-shared-review.scad>
use <tray/c99-h10-tray-options.scad>
variant="A"; // [A:Without tray,B:Integral tray]
output="assembly"; // [assembly,exploded,plate_1,plate_2,plate_3,plate_4,base,front_frame,left_armor,right_armor,sd_lid,sma,spacer,spacers_4x]
preview_hardware=false;
show_bed=false;
lid_open_angle=0; // [0:1:90]
$fn=64;

module raw(which) {
    if(which=="base") base_body();
    if(which=="front_frame") bezel_body();
    if(which=="left_armor") left_guard_body();
    if(which=="right_armor") right_guard_body();
    if(which=="sd_lid") service_lid_body();
    if(which=="sma_A_without_tray") rf_without_tray();
    if(which=="sma_B_with_tray") rf_with_tray();
    if(which=="spacer") spacer();
}

module local_print(which) {
    if(which=="base") multmatrix([[1.0,0.0,0.0,17.0],[0.0,1.0,0.0,6.5],[0.0,0.0,1.0,-0.0],[0.0,0.0,0.0,1.0]]) raw(which);
    if(which=="front_frame") multmatrix([[1.0,0.0,0.0,15.0],[0.0,-1.0,0.0,88.5],[0.0,0.0,-1.0,29.149999618530273],[0.0,0.0,0.0,1.0]]) raw(which);
    if(which=="left_armor") multmatrix([[1.0,0.0,0.0,23.0],[0.0,1.0,0.0,8.5],[0.0,0.0,1.0,-4.0],[0.0,0.0,0.0,1.0]]) raw(which);
    if(which=="right_armor") multmatrix([[1.0,0.0,0.0,-107.0],[0.0,1.0,0.0,8.5],[0.0,0.0,1.0,-4.0],[0.0,0.0,0.0,1.0]]) raw(which);
    if(which=="sd_lid") multmatrix([[1.0,0.0,0.0,-30.099990844726562],[0.0,-1.0,0.0,88.5],[0.0,0.0,-1.0,29.149999618530273],[0.0,0.0,0.0,1.0]]) raw(which);
    if(which=="sma_A_without_tray") multmatrix([[1.0,0.0,0.0,11.0],[0.0,0.0,1.0,-2.3999996185302734],[0.0,-1.0,0.0,88.5],[0.0,0.0,0.0,1.0]]) raw(which);
    if(which=="sma_B_with_tray") multmatrix([[1.0,0.0,0.0,11.0],[0.0,0.0,1.0,-2.3999996185302734],[0.0,-1.0,0.0,88.5],[0.0,0.0,0.0,1.0]]) raw(which);
    if(which=="spacer") multmatrix([[1.0,0.0,0.0,4.0],[0.0,1.0,0.0,4.0],[0.0,0.0,1.0,-0.0],[0.0,0.0,0.0,1.0]]) raw(which);
}

module plate(n) {
    if(n==1) translate([24, 65, 0]) local_print("base");
    if(n==2) translate([26, 65, 0]) local_print("front_frame");
    if(n==3) translate([5, 5, 0]) local_print("left_armor");
    if(n==3) translate([49, 5, 0]) local_print("right_armor");
    if(n==3) translate([5, 160, 0]) local_print("spacer");
    if(n==3) translate([16, 160, 0]) local_print("spacer");
    if(n==3) translate([27, 160, 0]) local_print("spacer");
    if(n==3) translate([38, 160, 0]) local_print("spacer");
    if(n==4) translate([65, 65, 0]) local_print("sd_lid");
    if(n==4 && variant=="A") translate([30, 115, 0]) local_print("sma_A_without_tray");
    if(n==4 && variant=="B") translate([30, 115, 0]) local_print("sma_B_with_tray");
    if(show_bed) %color([.4,.5,.6,.2]) translate([0,0,-.2]) cube([180,180,.2]);
}

module full_assembly(exploded=false) {
    fshift=exploded?[0,-12,28]:[0,0,0];
    rshift=exploded?[0,24,34]:[0,0,0];
    color([.22,.24,.27]) render(convexity=12) base_body();
    color([.30,.32,.35]) translate(fshift) render(convexity=12) bezel_body();
    color([.85,.36,.10]) translate(exploded?[-34,0,0]:[0,0,0]) render(convexity=12) left_guard_body();
    color([.85,.36,.10]) translate(exploded?[34,0,0]:[0,0,0]) render(convexity=12) right_guard_body();
    color([.85,.36,.10]) translate(fshift+(exploded?[0,0,20]:[0,0,0]))
        render(convexity=12) h05_moving_lid(lid_open_angle);
    color([.22,.24,.27]) translate(rshift) render(convexity=12)
        raw(variant=="B"?"sma_B_with_tray":"sma_A_without_tray");
    for(p=[[5.25,5],[97.25,5],[5.25,55],[97.25,55]])
        color([.28,.30,.33]) translate(fshift+[p[0],p[1],13.9]) spacer();
    if(preview_hardware) {
        %electronics_fixed();
        %translate(fshift) electronics_front_stack();
        %translate(rshift) electronics_rf();
    }
}

if(output=="assembly") full_assembly(false);
if(output=="exploded") full_assembly(true);
if(output=="plate_1") plate(1);
if(output=="plate_2") plate(2);
if(output=="plate_3") plate(3);
if(output=="plate_4") plate(4);
if(output=="sma") local_print(variant=="B"?"sma_B_with_tray":"sma_A_without_tray");
if(output=="spacers_4x") for(k=[0:3]) translate([11*k,0,0]) local_print("spacer");
if(output=="base" || output=="front_frame" || output=="left_armor" ||
   output=="right_armor" || output=="sd_lid" || output=="spacer") local_print(output);
echo(str("C99 H10 ",variant,": core132x95x29.15, armor144x99x35.15, PCB100x79; H10 reinforced matched SMA C slots; H09 lower-right T key and earlier fixes retained"));
