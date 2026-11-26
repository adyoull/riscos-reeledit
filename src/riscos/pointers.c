/* pointers.c - the pointer's shape over the Timeline (app.h): what a drag
 * from there would do, shown before you press.
 *
 *   two arrows, left and right   a clip's, overlay's or sound's end (trim),
 *                                a dissolve's or fade's end (longer or
 *                                shorter), a cut where a dissolve can be made
 *   four arrows                  a clip's, overlay's or sound's middle (move)
 *   ][                           a clip's end with Ctrl held (roll the cut)
 *   a diagonal arrow             an overlay's corner in the Viewer (its size)
 *   the Wimp's own               anywhere else
 *
 * The shapes are drawn here (2 bits a pixel, OS_Word 21 0) as pointer
 * shape 2, and chosen with OS_Byte 106; the Wimp's own is shape 1. The
 * Timeline asks for null events while the pointer is over it
 * (Pointer_Entering_Window, Pointer_Leaving_Window) and says which shape
 * is wanted each time (tl_pointer_tick).
 *
 * Part of riscos-reeledit. GPL version 2 or later.
 */
#include "app.h"

#include <stdint.h>
#include <string.h>

#define OS_Byte 0x06
#define OS_Word 0x07

/* 16 x 16, '.' transparent, '#' colour 2 (the outline), 'o' colour 1 (the fill) */
static const char *const SHAPES[PTR_N][16] = {
    {0},
    { /* PTR_TRIM */
        "................",
        "................",
        "................",
        "....#.....#.....",
        "...##.....##....",
        "..#o#######o#...",
        ".#oooooooooooo#.",
        "#oooooooooooooo#",
        ".#oooooooooooo#.",
        "..#o#######o#...",
        "...##.....##....",
        "....#.....#.....",
        "................",
        "................",
        "................",
        "................",
    },
    { /* PTR_MOVE */
        ".......##.......",
        "......#oo#......",
        ".....#oooo#.....",
        "......#oo#......",
        "...#..#oo#..#...",
        "..##..#oo#..##..",
        ".#o####oo####o#.",
        "#oooooooooooooo#",
        "#oooooooooooooo#",
        ".#o####oo####o#.",
        "..##..#oo#..##..",
        "...#..#oo#..#...",
        "......#oo#......",
        ".....#oooo#.....",
        "......#oo#......",
        ".......##.......",
    },
    { /* PTR_ROLL */
        "................",
        "..####....####..",
        "..#oo#....#oo#..",
        "...#o#....#o#...",
        "...#o#....#o#...",
        "...#o#....#o#...",
        "...#o#....#o#...",
        "...#o#....#o#...",
        "...#o#....#o#...",
        "...#o#....#o#...",
        "...#o#....#o#...",
        "...#o#....#o#...",
        "...#o#....#o#...",
        "..#oo#....#oo#..",
        "..####....####..",
        "................",
    },
    { /* PTR_SIZE */
        "######..........",
        "#oooo#..........",
        "#ooo#...........",
        "#oooo#..........",
        "#o#ooo#.........",
        "##.#ooo#........",
        "....#ooo#.......",
        ".....#ooo#......",
        "......#ooo#.....",
        ".......#ooo#....",
        "........#ooo#.##",
        ".........#ooo#o#",
        "..........#oooo#",
        "...........#ooo#",
        "..........#oooo#",
        "..........######",
    },
};

static int shown = PTR_DEFAULT; /* the shape now chosen */

#ifdef RE_TEST
int re_test_pointer(void) { return shown; }
#endif

void ptr_set(int which)
{
    _kernel_swi_regs r;
    if (which < 0 || which >= PTR_N || which == shown)
        return;
    shown = which;
    if (which == PTR_DEFAULT) {
        r.r[0] = 106; /* (the Wimp's: shape 1) */
        r.r[1] = 1;
        ro_swi(OS_Byte, &r);
        return;
    }
    static unsigned char data[16 * 4];
    memset(data, 0, sizeof(data));
    for (int y = 0; y < 16; y++)
        for (int x = 0; x < 16; x++) {
            char c = SHAPES[which][y][x];
            int v = c == '#' ? 2 : c == 'o' ? 1 : 0;
            data[y * 4 + x / 4] |= (unsigned char) (v << ((x % 4) * 2)); /* (the leftmost pixel in the low bits) */
        }
    /* OS_Word 21 0: shape 2, 4 bytes wide, 16 high, its active point the middle */
    static unsigned char block[10];
    block[0] = 0;
    block[1] = 2;
    block[2] = 4;
    block[3] = 16;
    block[4] = 7;
    block[5] = 7;
    unsigned addr = (unsigned) (uintptr_t) data;
    memcpy(block + 6, &addr, 4);
    r.r[0] = 21;
    r.r[1] = (intptr_t) block;
    ro_swi(OS_Word, &r);
    r.r[0] = 106;
    r.r[1] = 2;
    ro_swi(OS_Byte, &r);
}
