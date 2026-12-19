/* Run from the repository root:
 *   cc -std=c11 -Wall -Wextra -Werror -I firmware/main firmware/test/test_pk_mvt.c firmware/main/pk_mvt.c -lm -o /tmp/test_pk_mvt
 */
#include "pk_mvt.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint16_t pixels[256 * 256];

static bool cancel_after(void *ctx)
{
    unsigned *calls = ctx;
    return ++*calls >= 8;
}

/* One 16x16 water polygon in the northwest quadrant, with a 4x4 hole. */
static const uint8_t water[] = {
    0x1a, 39,
    0x0a, 5, 'w', 'a', 't', 'e', 'r',
    0x12, 26, 0x18, 3, 0x22, 22,
    9, 0, 0, 26, 16, 0, 0, 16, 15, 0, 15,
    9, 4, 11, 26, 0, 8, 8, 0, 0, 7, 15,
    0x28, 16, 0x78, 2,
};

/* Two disjoint motorway subpaths, each 2 extent units long. */
static const uint8_t roads[] = {
    0x1a, 61,
    0x0a, 14, 't','r','a','n','s','p','o','r','t','a','t','i','o','n',
    0x12, 20, 0x12, 2, 0, 0, 0x18, 2, 0x22, 12,
    9, 4, 16, 10, 4, 0, 9, 12, 0, 10, 4, 0,
    0x1a, 5, 'c','l','a','s','s',
    0x22, 10, 0x0a, 8, 'm','o','t','o','r','w','a','y',
    0x28, 16, 0x78, 2,
};

/* Two motorways with the same class: the southern line has brunnel=bridge.
 * Interleave values with other layer fields to exercise lookup from the first value. */
static const uint8_t bridges[] = {
    0x1a, 92,
    0x0a, 14, 't','r','a','n','s','p','o','r','t','a','t','i','o','n',
    0x12, 14, 0x12, 2, 0, 0, 0x18, 2, 0x22, 6, 9, 0, 8, 10, 30, 0,
    0x12, 16, 0x12, 4, 0, 0, 1, 1, 0x18, 2, 0x22, 6, 9, 0, 24, 10, 30, 0,
    0x1a, 5, 'c','l','a','s','s',
    0x22, 10, 0x0a, 8, 'm','o','t','o','r','w','a','y',
    0x1a, 7, 'b','r','u','n','n','e','l',
    0x22, 8, 0x0a, 6, 'b','r','i','d','g','e',
    0x28, 16, 0x78, 2,
};

/* Opaque land background with a translucent wood covering the NW quadrant. */
static const uint8_t wood[] = {
    0x1a, 51, 0x0a, 9, 'l','a','n','d','c','o','v','e','r',
    0x12, 19, 0x12, 2, 0, 0, 0x18, 3, 0x22, 11,
    9, 0, 0, 26, 16, 0, 0, 16, 15, 0, 15,
    0x1a, 5, 'c','l','a','s','s', 0x22, 6, 0x0a, 4, 'w','o','o','d',
    0x28, 16, 0x78, 2,
};

int main(void)
{
    assert(pk_mvt_render(wood, sizeof(wood), 10, 4, 6, 10, 4, 6, false,
                         pixels, NULL, NULL) == PK_MVT_OK);
    assert(pixels[32 * 256 + 32] == 0xceb6);  /* RGB(204, 215, 181) */
    assert(pixels[200 * 256 + 200] == 0xef7b);
    assert(pk_mvt_render(wood, sizeof(wood), 10, 4, 6, 10, 4, 6, true,
                         pixels, NULL, NULL) == PK_MVT_OK);
    assert(pixels[32 * 256 + 32] == 0x2a07);  /* RGB(47, 64, 59) */
    assert(pixels[200 * 256 + 200] == 0x2166);
    assert(pk_mvt_render(water, sizeof(water), 10, 4, 6, 10, 4, 6, false,
                         pixels, NULL, NULL) == PK_MVT_OK);
    uint16_t day = pixels[255 * 256 + 255];
    for (unsigned mode = 0; mode < 2; ++mode) {
        assert(pk_mvt_render(water, sizeof(water), 8, 4, 6, 8, 4, 6, mode != 0,
                             pixels, NULL, NULL) == PK_MVT_OK);
        uint16_t dry = pixels[32 * 256 + 140];
        uint16_t wet = pixels[32 * 256 + 100];
        assert(pixels[32 * 256 + 128] == dry);
        assert(pk_mvt_render(water, sizeof(water), 9, 4, 6, 9, 4, 6, mode != 0,
                             pixels, NULL, NULL) == PK_MVT_OK);
        assert(pixels[32 * 256 + 128] != dry);
        assert(pixels[32 * 256 + 140] == dry);
        assert(pixels[32 * 256 + 100] == wet);
    }
    assert(pk_mvt_render(water, sizeof(water), 10, 4, 6, 10, 4, 6, false,
                         pixels, NULL, NULL) == PK_MVT_OK);
    assert(pixels[32 * 256 + 8] != day);
    assert(pixels[64 * 256 + 64] == day);
    assert(pk_mvt_render(water, sizeof(water), 11, 8, 12, 10, 4, 6, false,
                         pixels, NULL, NULL) == PK_MVT_OK);
    assert(pixels[32 * 256 + 8] != day);
    assert(pixels[128 * 256 + 128] == day);
    assert(pixels[180 * 256 + 230] != day);
    assert(pk_mvt_render(water, sizeof(water), 11, 9, 12, 10, 4, 6, true,
                         pixels, NULL, NULL) == PK_MVT_OK);
    assert(pixels[100 * 256 + 100] != day && pixels[100 * 256 + 100] == pixels[65535]);
    assert(pk_mvt_render(roads, sizeof(roads), 10, 4, 6, 10, 4, 6, false,
                         pixels, NULL, NULL) == PK_MVT_OK);
    assert(pixels[128 * 256 + 48] != day);
    assert(pixels[128 * 256 + 112] == day);
    assert(pixels[128 * 256 + 176] != day);
    assert(pk_mvt_render(bridges, sizeof(bridges), 12, 4, 6, 12, 4, 6, false,
                         pixels, NULL, NULL) == PK_MVT_OK);
    assert(pixels[64 * 256 + 100] == 0xd5b0);
    assert(pixels[192 * 256 + 100] == 0xa44c);
    assert(pixels[190 * 256 + 100] == 0xa48e);
    assert(pk_mvt_render(bridges, sizeof(bridges), 12, 4, 6, 12, 4, 6, true,
                         pixels, NULL, NULL) == PK_MVT_OK);
    assert(pixels[64 * 256 + 100] == 0x7329);
    assert(pixels[192 * 256 + 100] == 0xbd51);
    assert(pixels[190 * 256 + 100] == 0x31c6);
    unsigned calls = 0;
    assert(pk_mvt_render(water, sizeof(water), 10, 4, 6, 10, 4, 6, false,
                         pixels, cancel_after, &calls) == PK_MVT_CANCELLED);
    assert(pk_mvt_render(water, sizeof(water) - 1, 10, 4, 6, 10, 4, 6, false,
                         pixels, NULL, NULL) == PK_MVT_INVALID);
    assert(pk_mvt_render(water, sizeof(water), 11, 10, 12, 10, 4, 6, false,
                         pixels, NULL, NULL) == PK_MVT_INVALID);
    puts("pk_mvt: ok");
}
