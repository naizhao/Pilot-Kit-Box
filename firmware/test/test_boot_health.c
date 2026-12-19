/* Boot health policy, compiled from the production execution path.
 * cc -std=c11 -Wall -Wextra -Werror -I firmware/main -o /tmp/test_boot_health firmware/test/test_boot_health.c
 */
#define PK_BOOT_HEALTH_HOST_TEST 1
#include <assert.h>
#include <stdint.h>
#include <stdbool.h>
static uint64_t now;
static int pending, valid_calls, rollback_calls;
static bool live_sd, live_uart, live_pfd, spawn_ok=true, mark_ok=true;
static int health_platform_pending(void) { return pending; }
static uint64_t health_platform_ms(void) { return now; }
static bool health_platform_live_sd(void) { return live_sd; }
static bool health_platform_live_uart(void) { return live_uart; }
static bool health_platform_live_pfd(void) { return live_pfd; }
static bool health_platform_valid(void) { valid_calls++; return mark_ok; }
static void health_platform_rollback(void) { rollback_calls++; }
static bool health_platform_spawn(void) { return spawn_ok; }
#include "../main/pk_boot_health.c"
static void reset(void) {
    now=0;pending=1;valid_calls=rollback_calls=0;
    live_sd=live_uart=live_pfd=false;spawn_ok=mark_ok=true;
}
int main(void) {
    reset(); pending=0; assert(pk_boot_health_start());
    now=70000;health_poll();assert(pk_boot_health_status()==PK_BOOT_HEALTH_VALID);
    assert(!rollback_calls&&!valid_calls); /* First initial valid slot, empty RP. */
    reset();assert(pk_boot_health_start());
    pk_boot_health_note(PK_BOOT_HEALTH_DISPLAY|PK_BOOT_HEALTH_UI|PK_BOOT_HEALTH_TASKS,true);
    live_sd=live_uart=true;health_poll();assert(!valid_calls);
    live_pfd=true;health_poll();assert(valid_calls==1&&!rollback_calls);
    health_poll();assert(valid_calls==1);
    reset();pk_boot_health_start();live_sd=live_uart=live_pfd=true;
    now=59999;health_poll();assert(!rollback_calls);
    now=60000;health_poll();assert(rollback_calls==1&&!valid_calls);
    reset();pk_boot_health_start();pk_boot_health_note(PK_BOOT_HEALTH_DISPLAY,false);
    health_poll();assert(rollback_calls==1);
    reset();spawn_ok=false;assert(!pk_boot_health_start());assert(rollback_calls==1);
    reset();pending=-1;assert(!pk_boot_health_start());assert(!rollback_calls);
    reset();mark_ok=false;pk_boot_health_start();
    pk_boot_health_note(PK_BOOT_HEALTH_DISPLAY|PK_BOOT_HEALTH_UI|PK_BOOT_HEALTH_TASKS,true);
    live_sd=live_uart=live_pfd=true;health_poll();
    assert(valid_calls==1&&rollback_calls==1&&pk_boot_health_status()==PK_BOOT_HEALTH_FAILED);
    return 0;
}
