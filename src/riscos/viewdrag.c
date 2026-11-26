/* viewdrag.c - overlays and titles dragged in the Viewer (app.h): put
 * where you want them over the picture, instead of choosing a place from a
 * menu.
 *
 *   drag an overlay's or title's picture     moved (it's selected)
 *   drag near its bottom right corner        made bigger or smaller (not a
 *                                            title: its size is its text's)
 *   click it                                 selected (the Inspector shows it)
 *
 * The overlay under the pointer is the top one at the playhead: a title
 * over V2's. Playing stops. The Wimp draws the box being dragged (a fixed
 * box, Wimp_DragBox 5, or a rubber box from its top left, 6), kept within
 * the picture; at its end the overlay's place becomes "Where dragged"
 * (RE_PLACE_FREE, its top left and size as % of the frame:
 * re_project_overlay_move), one undo. An overlay with keyframes gets a
 * keyframe at the playhead instead, as the Inspector's settings do.
 *
 * The pointer shows it before you press (pointers.c): four arrows over an
 * overlay, a diagonal arrow at its corner.
 *
 * Part of riscos-reeledit. GPL version 2 or later.
 */
#include "app.h"

#include <stdio.h>
#include <string.h>

#define Wimp_DragBox 0x400D0
#define CORNER 28 /* OS units: the bottom right corner's grip */

static struct
{
    int dragging;   /* 0, 1 moving, 2 resizing */
    int ov, frame;  /* the overlay, and the playhead's frame (from its start) */
    int over;       /* the pointer's over the Viewer */
} D = {0, -1, 0, 0};

int vd_dragging(void)
{
    return D.dragging;
}

/* The overlay under a screen point at the playhead, and its box on the
   screen (x0, y0, x1, y1); the picture's box. -1: none. */
static int under(int sx, int sy, int *box, ro_box *pic)
{
    ro_box pr;
    if (!A.proj || !app_picture_box(&pr))
        return -1;
    *pic = pr;
    int f = app_position(), pw = pr.x1 - pr.x0, ph = pr.y1 - pr.y0;
    for (int track = 3; track >= 2; track--) { /* (a title over V2's) */
        int i = re_project_overlay_at_track(A.proj, track, f);
        re_overlay o;
        double b[4];
        if (i < 0 || re_project_overlay(A.proj, i, &o) || re_project_overlay_box(A.proj, i, f - o.start, b))
            continue;
        int x0 = pr.x0 + (int) (b[0] * pw / 100), y1 = pr.y1 - (int) (b[1] * ph / 100);
        int x1 = x0 + (int) (b[2] * pw / 100), y0 = y1 - (int) (b[3] * ph / 100);
        if (sx >= x0 && sx < x1 && sy >= y0 && sy < y1) {
            box[0] = x0, box[1] = y0, box[2] = x1, box[3] = y1;
            return i;
        }
    }
    return -1;
}

static int at_corner(int sx, int sy, const int *box, int ov)
{
    re_overlay o;
    return !re_project_overlay(A.proj, ov, &o) && !o.title && box[2] - sx < CORNER && sy - box[1] < CORNER;
}

int vd_click(int *b)
{
    int box[4];
    ro_box pic;
    int i = under(b[0], b[1], box, &pic), buttons = b[2];
    if (i < 0)
        return 0;
    if (!(buttons & 0x40)) { /* (a click: selected) */
        if (buttons & (0x400 | 4))
            tl_select_overlay(i);
        return 1;
    }
    re_overlay o;
    if (re_project_overlay(A.proj, i, &o))
        return 0;
    app_set_speed(0);
    tl_select_overlay(i);
    int resize = at_corner(b[0], b[1], box, i);
    int d[10];
    _kernel_swi_regs r;
    d[0] = -1; /* (the screen's) */
    if (resize) { /* a rubber box from its top left */
        d[1] = 6;
        d[2] = box[0]; d[3] = box[3]; d[4] = box[2]; d[5] = box[1];
    } else { /* the box, moved */
        d[1] = 5;
        d[2] = box[0]; d[3] = box[1]; d[4] = box[2]; d[5] = box[3];
    }
    d[6] = pic.x0; d[7] = pic.y0; d[8] = pic.x1; d[9] = pic.y1;
    r.r[1] = (intptr_t) d;
    if (ro_swi(Wimp_DragBox, &r))
        return 1;
    D.dragging = resize ? 2 : 1;
    D.ov = i;
    D.frame = app_position() - o.start;
    app_log("viewer: %s overlay %d", resize ? "resizing" : "moving", i);
    return 1;
}

void vd_drag_end(int *b)
{
    ro_box pr;
    int kind = D.dragging;
    D.dragging = 0;
    re_overlay o;
    if (!kind || !A.proj || !app_picture_box(&pr) || re_project_overlay(A.proj, D.ov, &o))
        return;
    int x0 = b[0] < b[2] ? b[0] : b[2], x1 = b[0] < b[2] ? b[2] : b[0];
    int y0 = b[1] < b[3] ? b[1] : b[3], y1 = b[1] < b[3] ? b[3] : b[1];
    double pw = pr.x1 - pr.x0, ph = pr.y1 - pr.y0;
    int x = (int) ((x0 - pr.x0) * 1000 / pw + 0.5), y = (int) ((pr.y1 - y1) * 1000 / ph + 0.5);
    int size = -1;
    if (kind == 2) { /* (its size: the bigger of its width and height, as % of the frame's) */
        double sw = (x1 - x0) * 100 / pw, sh = (y1 - y0) * 100 / ph;
        size = (int) ((sw > sh ? sw : sh) + 0.5);
        size = size < 5 ? 5 : size > 100 ? 100 : size;
    }
    int done;
    if (o.keys) { /* (a keyframe at the playhead, as the Inspector sets one) */
        re_okey v;
        re_project_overlay_at_frame(A.proj, D.ov, D.frame, &v);
        v.frame = D.frame;
        v.place = RE_PLACE_FREE;
        v.x = x;
        v.y = y;
        if (size > 0)
            v.size = size;
        done = re_project_overlay_key_set(A.proj, D.ov, &v);
    } else {
        done = re_project_overlay_move(A.proj, D.ov, x, y, size);
    }
    app_log("viewer: overlay %d to %d.%d%%, %d.%d%%, size %d (%s)", D.ov, x / 10, x % 10, y / 10, y % 10, size,
            done ? "moved" : "as it was");
    if (done)
        app_edited();
}

/* ---- the pointer's shape over the picture (pointers.c) ---- */

void vd_pointer(int over)
{
    D.over = over;
    if (!over && !D.dragging)
        ptr_set(PTR_DEFAULT);
}

int vd_pointer_wanted(void)
{
    return D.over && A.proj && !D.dragging && A.e && re_engine_speed(A.e) == 0;
}

void vd_pointer_tick(void)
{
    int p[5], box[4];
    ro_box pic;
    _kernel_swi_regs r;
    r.r[1] = (intptr_t) p;
    if (ro_swi(Wimp_GetPointerInfo, &r))
        return;
    int i = under(p[0], p[1], box, &pic);
    ptr_set(i < 0 ? PTR_DEFAULT : at_corner(p[0], p[1], box, i) ? PTR_SIZE : PTR_MOVE);
}
