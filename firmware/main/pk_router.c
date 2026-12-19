#include "pk_router.h"

#include <string.h>

void pk_router_init(pk_router_t *r)
{
    if (!r) return;
    memset(r, 0, sizeof(*r));
    r->stack[0] = PK_PAGE_HOME;
    r->depth    = 1;
    r->home_page = 0;
}

pk_page_id_t pk_router_current(const pk_router_t *r)
{
    if (!r || r->depth <= 0) return PK_PAGE_HOME;
    return r->stack[r->depth - 1];
}

bool pk_router_can_back(const pk_router_t *r)
{
    return r && (r->depth > 1 || r->power_modal);
}

void pk_router_push(pk_router_t *r, pk_page_id_t page)
{
    if (!r || page >= PK_PAGE_COUNT) return;
    r->power_modal = false;
    if (page == PK_PAGE_HOME) {
        pk_router_home(r);
        return;
    }
    if (r->depth <= 0) {
        r->stack[0] = PK_PAGE_HOME;
        r->depth = 1;
    }
    if (r->stack[r->depth - 1] == page) return;

    /* If page already exists earlier in stack, unwind to it instead of duplicating */
    for (int i = 1; i < r->depth; ++i) {
        if (r->stack[i] == page) {
            r->depth = i + 1;
            return;
        }
    }

    if (r->depth < PK_ROUTER_MAX_DEPTH) {
        r->stack[r->depth++] = page;
    } else {
        r->stack[PK_ROUTER_MAX_DEPTH - 1] = page;
    }
}

void pk_router_pop(pk_router_t *r)
{
    if (!r) return;
    if (r->power_modal) {
        r->power_modal = false;
        return;
    }
    if (r->depth > 1) {
        r->depth--;
    }
}

void pk_router_home(pk_router_t *r)
{
    if (!r) return;
    r->power_modal = false;
    r->stack[0] = PK_PAGE_HOME;
    r->depth    = 1;
}

void pk_router_set_home_page(pk_router_t *r, int page_idx)
{
    if (!r) return;
    r->home_page = (page_idx != 0) ? 1 : 0;
}

void pk_router_set_power_modal(pk_router_t *r, bool open)
{
    if (!r) return;
    r->power_modal = open;
}
