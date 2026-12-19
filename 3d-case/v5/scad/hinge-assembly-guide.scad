// PILOT KIT v5.2 C99 H10 — assembly observation ONLY, not a printable union.
// Assemble the SD door on the detached, empty front frame, before electronics.
// Step0: door inward -90 deg, displaced -Y 1.8 mm.
// Step1: slide +Y 1.8 mm into both bearings, keeping -90 deg.
// Step2: rotate back to 0 deg before fitting the SMA panel / complete shell.
// Step3: assembled operating example, door outward +90 deg, RF shoulder active.
use <baseline/c99-h10-shared-review.scad>
step=0; // [0:Inward entry,1:Axles inserted,2:Door closed,3:Normal opening]
$fn=64;
angle=step<2?-90:(step==2?0:90);
slide=step==0?-1.8:0;
color([.62,.67,.70]) render(convexity=12) bezel_body();
color([.15,.42,.62]) translate([0,slide,0])
    render(convexity=12) h05_moving_lid(angle);
if(step==3) color([.85,.45,.16]) render(convexity=12) rf_panel_body();
echo(str("H06 assembly step ",step,"; angle=",angle,"; Y offset=",slide,
         "; detached empty frame for steps 0..2; no print-in-place assembly"));
