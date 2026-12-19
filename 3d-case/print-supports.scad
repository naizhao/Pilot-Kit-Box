// 3MF专用牺牲承托片，不属于成品。沿用外壳源文件的实际参数。
// 导出示例：OpenSCAD -D 'part=""' -D 'support_part="usb"' -o /tmp/usb-pad.stl print-supports.scad
// support_part="cap_lip" 导出顶盖高台短唇承托片；输出沿用对应成品STL坐标。
include <pilot-kit-box-43-base-v4.scad>
support_part = "usb";
assert(part=="", "请传入 -D part=\"\"，禁止把外壳默认排版混入承托片");
assert(support_part=="usb" || support_part=="cap_lip", "未知承托片");

module usb_print_contact() {
    pad_z0=usb_open_z+.05-(usb_open_h+usb_rec[1]-usb_h-.1)/2;
    translate(ozero) intersection() {
        usb_recess();
        // 四周减小0.05；向上补回0.05，使顶端仍贴住沉槽上沿。
        slot_cut_x(usb_open_y,usb_open_z+.05,
            usb_open_w+usb_rec[0]-usb_w-.1,usb_open_h+usb_rec[1]-usb_h-.1,
            box_x1-rec_depth+.05,rec_depth+.25);
        // 下端从齐平开始，0.8mm高度内渐增到外伸0.3，避免承托片自身首层悬伸。
        translate([0,100,0]) rotate([90,0,0]) linear_extrude(200)
            polygon([[box_x1-rec_depth+.05,pad_z0],[box_x1,pad_z0],
                [box_x1+.3,pad_z0+.8],[box_x1+.3,pad_z0+15],
                [box_x1-rec_depth+.05,pad_z0+15]]);
    }
}

module cap_lip_print_contact() {
    // 已验证的高台内沿直段；打印坐标由装配坐标转换，避开右侧R3转角。
    // 屋面侧CAD隙约0.025mm；可拆性主要依赖PLA/PETG异种接触。
    difference() {
        translate([79-box_x0,27.055-floor_t,1.8])
            cube([27.1,.67,top_y1-(cap_root_y+.8)-1.8]);
        cap_print();
    }
}

if(support_part=="usb") usb_print_contact();
if(support_part=="cap_lip") cap_lip_print_contact();
