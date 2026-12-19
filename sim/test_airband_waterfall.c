/* 从正式电台入口点击，校验渲染帧、实测选台、空缺和停止恢复。 */
#include "airband.h"
#include "airband_page.h"
#include "pfd_layout.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

static uint16_t pixels[800*480];
static void frame(void) { pk_airband_page_render(pixels); }
static void tap(int x, int y)
{
    assert(pk_airband_page_touch(x,y));
    pk_airband_page_touch_up();
    frame();
}
static void state(bool scanning, unsigned channel)
{
    pk_airband_control_status_t status;
    assert(pk_airband_control_get(&status));
    assert(status.scanning == scanning);
    assert(status.requested_channel_khz == channel);
}
int main(int argc, char **argv)
{
    setenv("PK_SIM_AIRBAND_SCAN_FIXTURE","1",1);
    pk_airband_page_init();
    pk_airband_page_open();
    frame();
    tap(404,65);
    tap(552,65);
    state(true,0);
    const uint16_t blank = pixels[151*800+19];
    assert(pixels[151*800+58] != blank);  /* 119 MHz，最新一轮弱 */
    assert(pixels[176*800+58] != pixels[151*800+58]); /* 上一轮强 */
    assert(pixels[151*800+98] == blank); /* 120 MHz 本轮读失败 */
    assert(pixels[176*800+98] != blank);
    assert(pixels[151*800+178] != blank);
    if (argc == 2) {
        FILE *file=fopen(argv[1],"wb");
        assert(file && fwrite(pixels,sizeof(pixels),1,file)==1);
        fclose(file);
    }
    tap(98,151);
    state(true,0);
    tap(552,65);
    state(false,121500);
    tap(552,65);
    setenv("PK_SIM_RECORDING_ACTIVE","1",1);
    tap(90,389);
    state(true,0);
    unsetenv("PK_SIM_RECORDING_ACTIVE");
    tap(90,389);
    state(false,120000);
    tap(404,65);
    tap(552,65);
    tap(178,151);
    state(false,122000);
    tap(404,65);
    tap(552,65);
    pk_airband_waterfall_leave();
    state(false,122000);
    puts("RF waterfall: entry, RSSI pixels, chronology, gap, restore, peak and plot tuning passed");
}
