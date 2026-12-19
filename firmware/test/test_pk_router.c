/* Host unit tests for pk_router.c (UI v2 push/pop stack).
 *   cc -std=c11 -Wall -Wextra -Werror -O2 -I firmware/main \
 *      -o /tmp/test_pk_router firmware/test/test_pk_router.c \
 *      && /tmp/test_pk_router
 */
#include <assert.h>
#include <stdio.h>

#include "../main/pk_router.c"

static void test_boot_home_and_push_pop(void)
{
    pk_router_t r;
    pk_router_init(&r);
    assert(pk_router_current(&r) == PK_PAGE_HOME);
    assert(!pk_router_can_back(&r));
    assert(r.home_page == 0);

    /* Radio -> Connect -> Back -> Radio -> Back -> Home */
    pk_router_push(&r, PK_PAGE_AIRBAND);
    assert(pk_router_current(&r) == PK_PAGE_AIRBAND);
    assert(pk_router_can_back(&r));

    pk_router_push(&r, PK_PAGE_CONNECT);
    assert(pk_router_current(&r) == PK_PAGE_CONNECT);

    /* Duplicate push is no-op */
    pk_router_push(&r, PK_PAGE_CONNECT);
    assert(r.depth == 3);

    pk_router_pop(&r);
    assert(pk_router_current(&r) == PK_PAGE_AIRBAND);

    pk_router_pop(&r);
    assert(pk_router_current(&r) == PK_PAGE_HOME);
    assert(!pk_router_can_back(&r));

    /* Pop at root stays at Home */
    pk_router_pop(&r);
    assert(pk_router_current(&r) == PK_PAGE_HOME);
}

static void test_home_unwinds_and_preserves_page(void)
{
    pk_router_t r;
    pk_router_init(&r);
    pk_router_set_home_page(&r, 1);
    pk_router_push(&r, PK_PAGE_MAP);
    pk_router_push(&r, PK_PAGE_NEARBY);
    assert(r.depth == 3);

    /* Unwind when pushing ancestor */
    pk_router_push(&r, PK_PAGE_MAP);
    assert(r.depth == 2);
    assert(pk_router_current(&r) == PK_PAGE_MAP);

    pk_router_home(&r);
    assert(pk_router_current(&r) == PK_PAGE_HOME);
    assert(r.home_page == 1);
}

static void test_power_modal_pops_first(void)
{
    pk_router_t r;
    pk_router_init(&r);
    pk_router_set_power_modal(&r, true);
    assert(pk_router_can_back(&r));
    pk_router_pop(&r);
    assert(!r.power_modal);
    assert(pk_router_current(&r) == PK_PAGE_HOME);
}

int main(void)
{
    test_boot_home_and_push_pop();
    test_home_unwinds_and_preserves_page();
    test_power_modal_pops_first();
    printf("PASS test_pk_router\n");
    return 0;
}
