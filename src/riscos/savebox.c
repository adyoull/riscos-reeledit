/* savebox.c - the Save as box (app.h), as every RISC OS program has: the
 * project's file icon to drag to a directory display (or another
 * program), its name to type, and Save. Opened as a menu (F3, or the
 * menu's File > Save as). Dragging: Wimp_DragBox, then Message_DataSave
 * to wherever it was dropped; the Filer replies with Message_DataSaveAck
 * and the full name; saved there, and Message_DataLoad sent back.
 * Typed: a full name (with a '.' or ':') saves there at once.
 * The Export window's file icon is dragged the same way (sb_drag_file).
 *
 * File > Save frame as PNG / as sprite opens the same box for the frame
 * under the playhead (sb_open_frame): the picture made at the project's
 * size as an export would make it (re_engine_grab), written as a PNG
 * (still.h) or a 32bpp sprite (sprites.h), its filetype set.
 * File > Save subtitles as SRT opens it for the titles, written as a
 * SubRip text file (re_project_subtitles_write).
 * File > Save a snapshot keeps a copy of the project as it is now beside
 * its file ("Name-1", "Name-2"...: the first free), the project itself
 * left as it was (sb_snapshot); open one to go back to it.
 *
 * Part of riscos-reeledit. GPL version 2 or later.
 */
#include "../sprites.h"
#include "../still.h"
#include "app.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define Wimp_DragBox        0x400D0
#define Wimp_GetPointerInfo 0x400CF
#define OS_File             0x08

#define MSG_DATASAVE    1
#define MSG_DATASAVEACK 2
#define MSG_DATALOAD    3

enum { S_FILE, S_NAME, S_SAVE, S_N };

static struct
{
    int win;
    char name[256];
    char sprite[16];
    int dragging;
    int kind;        /* what it saves: SB_PROJECT, SB_FRAME_PNG, SB_FRAME_SPRITE */
    int frame;       /* the frame (sb_open_frame) */
    int my_ref;      /* our Message_DataSave */
    /* the file icon being dragged (this box's, or the Export window's: sb_drag_file) */
    int from;        /* its window */
    char leaf[64];
    int filetype;
    int (*saved)(const char *path, int safe);
} B;

int sb_window(void)
{
    return B.win;
}

static const char *leaf_of(const char *path);
static int saved_project(const char *path, int safe);

static int kind_type(int kind)
{
    return kind == SB_FRAME_PNG      ? FILETYPE_PNG
           : kind == SB_FRAME_SPRITE ? FILETYPE_SPRITE
           : kind == SB_SUBTITLES    ? FILETYPE_TEXT
                                     : FILETYPE_MLT;
}

static int create(void)
{
    typedef struct
    {
        char *text;
        const char *valid;
        int len;
    } ind_t;
    typedef struct
    {
        int x0, y0, x1, y1, flags;
        ind_t ind;
    } icon_t;
    struct
    {
        ro_box vis;
        int sx, sy, behind, flags;
        unsigned char tfg, tbg, wfg, wbg, sofg, sibg, tfocus, xflags;
        ro_box ext;
        int tflags, wbutton, sprites;
        short minw, minh;
        char title[12];
        int nicons;
        icon_t icon[S_N];
    } w;
    static char save_text[] = "Save";
    _kernel_swi_regs r;
    memset(&w, 0, sizeof(w));
    w.vis.x1 = 520; w.vis.y1 = 232;
    w.behind = -1;
    w.flags = (int) 0x84000012u; /* new format, moveable, title, not a "pane" */
    w.tfg = 7; w.tbg = 2; w.wfg = 7; w.wbg = 1; w.sofg = 3; w.sibg = 1; w.tfocus = 12;
    w.ext.x0 = 0; w.ext.y0 = -232; w.ext.x1 = 520; w.ext.y1 = 0;
    w.tflags = 0x1 | 0x8 | 0x10; /* text, centred */
    w.sprites = 1;
    memcpy(w.title, "Save as", 8);
    w.nicons = S_N;
    /* the file icon: its filetype's sprite from the Wimp's pool, by name
       (indirected: a frame's type changes it); click or drag */
    snprintf(B.sprite, sizeof(B.sprite), "file_%03x", kind_type(B.kind));
    w.icon[S_FILE].x0 = 196; w.icon[S_FILE].y0 = -124; w.icon[S_FILE].x1 = 324; w.icon[S_FILE].y1 = -20;
    w.icon[S_FILE].flags = 0x2 | 0x8 | 0x10 | 0x100 | (6 << 12) | (7 << 24) | (1 << 28); /* sprite, centred, click/drag */
    w.icon[S_FILE].ind.text = B.sprite;
    w.icon[S_FILE].ind.valid = (const char *) 1; /* (the Wimp's sprites) */
    w.icon[S_FILE].ind.len = (int) strlen(B.sprite) + 1;
    /* the name: writable */
    w.icon[S_NAME].x0 = 16; w.icon[S_NAME].y0 = -196; w.icon[S_NAME].x1 = 372; w.icon[S_NAME].y1 = -144;
    w.icon[S_NAME].flags = 0x1 | 0x4 | 0x10 | 0x20 | 0x100 | (15 << 12) | (7 << 24) | (0 << 28);
    w.icon[S_NAME].ind.text = B.name;
    w.icon[S_NAME].ind.valid = "Pptr_write;Ktar";
    w.icon[S_NAME].ind.len = sizeof(B.name);
    /* Save: the default action (R6,3 border) */
    w.icon[S_SAVE].x0 = 388; w.icon[S_SAVE].y0 = -204; w.icon[S_SAVE].x1 = 504; w.icon[S_SAVE].y1 = -136;
    w.icon[S_SAVE].flags = 0x1 | 0x4 | 0x8 | 0x10 | 0x20 | 0x100 | (3 << 12) | (7 << 24) | (1 << 28);
    w.icon[S_SAVE].ind.text = save_text;
    w.icon[S_SAVE].ind.valid = "R6,3";
    w.icon[S_SAVE].ind.len = sizeof(save_text);
    r.r[1] = (intptr_t) &w;
    if (ro_swi(Wimp_CreateWindow, &r))
        return -1;
    B.win = (int) r.r[0];
    return 0;
}

static void open_box(int x, int y);

void sb_open(int x, int y)
{
    if (!A.proj || !re_project_producer(A.proj)) {
        app_report("There's nothing to save yet: drag a clip from a directory display to the Timeline first.");
        return;
    }
    B.kind = SB_PROJECT;
    if (!B.win && create() < 0)
        return;
    snprintf(B.name, sizeof(B.name), "%s", A.path[0] ? A.path : "Project");
    open_box(x, y);
}

/* The box opened as a menu at x, y, for B.kind, its name in B.name */
static void open_box(int x, int y)
{
    _kernel_swi_regs r;
    snprintf(B.sprite, sizeof(B.sprite), "file_%03x", kind_type(B.kind));
    r.r[0] = 24; /* (the Wimp has a sprite for the type? if not, a plain file's) */
    r.r[2] = (intptr_t) B.sprite;
    if (ro_swi(0x400E9, &r)) /* Wimp_SpriteOp */
        snprintf(B.sprite, sizeof(B.sprite), "file_xxx");
    int s[4] = {B.win, S_FILE, 0, 0};
    r.r[1] = (intptr_t) s;
    ro_swi(Wimp_SetIconState, &r);
    r.r[1] = B.win;
    r.r[2] = x - 64;
    r.r[3] = y + 64;
    ro_swi(Wimp_CreateMenu, &r);
    /* the caret at the end of the name */
    r.r[0] = B.win; r.r[1] = S_NAME; r.r[2] = 0; r.r[3] = 0; r.r[4] = -1; r.r[5] = (int) strlen(B.name);
    ro_swi(Wimp_SetCaretPosition, &r);
}

static void close_box(void)
{
    _kernel_swi_regs r;
    r.r[1] = -1;
    ro_swi(Wimp_CreateMenu, &r); /* (closes the menu tree, the box with it) */
    if (B.win) { /* (and the box itself: on the Pi it stayed open after a drag to a Filer window) */
        int c[1] = {B.win};
        r.r[1] = (intptr_t) c;
        ro_swi(Wimp_CloseWindow, &r);
    }
}

void sb_open_frame(int x, int y, int sprite)
{
    if (!A.proj || !A.e || re_project_length(A.proj) <= 0) {
        app_report("There's no frame to save yet: drag a clip from a directory display to the Timeline first.");
        return;
    }
    if (A.e && re_engine_speed(A.e) != 0)
        app_set_speed(0); /* (the frame under the playhead, held) */
    B.kind = sprite ? SB_FRAME_SPRITE : SB_FRAME_PNG;
    B.frame = app_position();
    if (!B.win && create() < 0)
        return;
    snprintf(B.name, sizeof(B.name), "%s", sprite ? "Frame" : "Frame/png");
    open_box(x, y);
}

void sb_open_subtitles(int x, int y)
{
    int titles = 0;
    for (int i = 0; A.proj && i < re_project_overlays(A.proj); i++) {
        re_overlay o;
        titles += !re_project_overlay(A.proj, i, &o) && o.title;
    }
    if (!titles) {
        app_report("There are no titles to save as subtitles: drag an .srt file to the Timeline, or make a title "
                   "with Edit > New title.");
        return;
    }
    B.kind = SB_SUBTITLES;
    if (!B.win && create() < 0)
        return;
    snprintf(B.name, sizeof(B.name), "%s", "Subtitles/srt");
    open_box(x, y);
}

void sb_snapshot(void)
{
    char name[300], unix_name[512], t[400];
    _kernel_swi_regs r;
    if (!A.proj)
        return;
    if (!A.path[0]) {
        app_report("Save the project first: a snapshot is kept beside its file.");
        return;
    }
    int n = 1;
    for (; n < 1000; n++) { /* (the first name not there) */
        snprintf(name, sizeof(name), "%s-%d", A.path, n);
        FILE *f = fopen(app_mlt_name(name, unix_name, sizeof(unix_name)), "rb");
        if (!f)
            break;
        fclose(f);
    }
    if (n >= 1000 || re_project_save_copy(A.proj, app_mlt_name(name, unix_name, sizeof(unix_name))) < 0) {
        snprintf(t, sizeof(t), "The snapshot couldn't be saved as %.300s.", name);
        app_report(t);
        return;
    }
    r.r[0] = 18; /* OS_File 18: set the filetype */
    r.r[1] = (intptr_t) name;
    r.r[2] = FILETYPE_MLT;
    ro_swi(OS_File, &r);
    app_log("snapshot saved as %s", name);
    snprintf(t, sizeof(t), "A snapshot of the project as it is now is saved as %.40s-%d. To go back to it, open it.",
             leaf_of(A.path), n);
    app_report(t);
}

/* The titles saved as SubRip to a full RISC OS name: 0, or -1 (said) */
static int save_subtitles(const char *path)
{
    char unix_name[512], t[300];
    _kernel_swi_regs r;
    int n = re_project_subtitles_write(A.proj, app_mlt_name(path, unix_name, sizeof(unix_name)));
    if (n <= 0) {
        snprintf(t, sizeof(t), "The subtitles couldn't be saved as %.200s.", path);
        app_report(t);
        return -1;
    }
    r.r[0] = 18; /* OS_File 18: set the filetype */
    r.r[1] = (intptr_t) path;
    r.r[2] = FILETYPE_TEXT;
    ro_swi(OS_File, &r);
    app_log("%d subtitles saved as %s", n, path);
    return 0;
}

/* The frame saved to a full RISC OS name: 0, or -1 (said) */
static int save_frame(const char *path)
{
    char unix_name[512], t[300];
    _kernel_swi_regs r;
    uint8_t *rgba = NULL;
    int w = 0, h = 0, bad = -1;
    const char *file = app_mlt_name(path, unix_name, sizeof(unix_name));
    if (A.e && !re_engine_grab(A.e, B.frame, 0, 0, &rgba, &w, &h))
        bad = B.kind == SB_FRAME_SPRITE ? re_sprite_write_rgba(file, "frame", rgba, w, h)
                                        : re_still_write_png(file, rgba, w, h);
    free(rgba);
    if (bad) {
        snprintf(t, sizeof(t), "The frame couldn't be saved as %.200s.", path);
        app_report(t);
        return -1;
    }
    r.r[0] = 18; /* OS_File 18: set the filetype */
    r.r[1] = (intptr_t) path;
    r.r[2] = kind_type(B.kind);
    ro_swi(OS_File, &r);
    app_log("frame %d saved as %s (%dx%d)", B.frame, path, w, h);
    return 0;
}

/* Saves to a full RISC OS name: 0, or -1 (said) */
static int save_to(const char *path, int safe)
{
    char unix_name[512];
    _kernel_swi_regs r;
    if (B.kind == SB_SUBTITLES)
        return save_subtitles(path);
    if (B.kind != SB_PROJECT)
        return save_frame(path);
    if (re_project_save(A.proj, app_mlt_name(path, unix_name, sizeof(unix_name))) < 0) {
        char t[300];
        snprintf(t, sizeof(t), "The project couldn't be saved as %s.", path);
        app_report(t);
        return -1;
    }
    r.r[0] = 18; /* OS_File 18: set the filetype */
    r.r[1] = (intptr_t) path;
    r.r[2] = FILETYPE_MLT;
    ro_swi(OS_File, &r);
    app_log("saved as %s", path);
    if (safe)
        app_saved(path);
    return 0;
}

static void save_typed(void)
{
    if (!strchr(B.name, '.') && !strchr(B.name, ':')) {
        app_report("To save, drag the icon to a directory display.");
        return;
    }
    if (!save_to(B.name, 1))
        close_box();
}

void sb_click(int *b)
{
    _kernel_swi_regs r;
    if (b[4] == S_SAVE && (b[2] & 5)) {
        char typed[sizeof(B.name)];
        snprintf(typed, sizeof(typed), "%s", B.name);
        save_typed();
        if (b[2] & 1) { /* (Adjust: the box stays, with what was typed) */
            open_box(b[0], b[1]);
            snprintf(B.name, sizeof(B.name), "%s", typed);
        }
    } else if (b[4] == S_FILE && (b[2] & (0x40 | 0x10))) {
        int st[9];
        st[0] = B.win;
        r.r[1] = (intptr_t) st;
        ro_swi(Wimp_GetWindowState, &r);
        int ox = st[1] - st[5], oy = st[4] - st[6];
        sb_drag_file(B.win, ox + 196, oy - 124, ox + 324, oy - 20, leaf_of(B.name), kind_type(B.kind), saved_project);
    }
}

void sb_drag_file(int win, int x0, int y0, int x1, int y1, const char *leaf, int filetype,
                  int (*saved)(const char *path, int safe))
{
    _kernel_swi_regs r;
    int d[10];
    d[0] = win;
    d[1] = 5; /* drag a fixed size box */
    d[2] = x0; d[3] = y0; d[4] = x1; d[5] = y1;
    d[6] = -0x10000; d[7] = -0x10000; d[8] = 0x10000; d[9] = 0x10000;
    r.r[1] = (intptr_t) d;
    if (ro_swi(Wimp_DragBox, &r))
        return;
    B.dragging = 1;
    B.from = win;
    snprintf(B.leaf, sizeof(B.leaf), "%s", leaf);
    B.filetype = filetype;
    B.saved = saved;
}

void sb_key(int *b)
{
    _kernel_swi_regs r;
    if (b[6] == 13) {
        save_typed();
        return;
    }
    r.r[0] = b[6];
    ro_swi(Wimp_ProcessKey, &r);
}

static const char *leaf_of(const char *path)
{
    const char *l = strrchr(path, '.'), *c = strrchr(path, ':');
    if (c && (!l || c > l))
        l = c;
    return l ? l + 1 : path;
}

void sb_drag_end(int *b)
{
    int p[5], m[64];
    _kernel_swi_regs r;
    (void) b;
    if (!B.dragging)
        return;
    B.dragging = 0;
    r.r[1] = (intptr_t) p;
    if (ro_swi(Wimp_GetPointerInfo, &r))
        return;
    if (p[3] == B.from || p[3] == tl_window()) /* dropped back on its window, or the Timeline: nothing */
        return;
    /* Message_DataSave to the window it was dropped on */
    memset(m, 0, sizeof(m));
    const char *leaf = B.leaf;
    m[3] = 0;
    m[4] = MSG_DATASAVE;
    m[5] = p[3]; m[6] = p[4]; m[7] = p[0]; m[8] = p[1];
    m[9] = 4096;           /* estimated size */
    m[10] = B.filetype;
    snprintf((char *) &m[11], 212, "%.211s", leaf);
    m[0] = (44 + (int) strlen((char *) &m[11]) + 1 + 3) & ~3;
    r.r[0] = 17;
    r.r[1] = (intptr_t) m;
    r.r[2] = p[3];
    r.r[3] = p[4];
    if (!ro_swi(Wimp_SendMessage, &r))
        B.my_ref = m[2];
}

void sb_forget(void)
{
    B.my_ref = 0;
    B.dragging = 0;
}

int sb_message(int *b)
{
    _kernel_swi_regs r;
    if (b[4] != MSG_DATASAVEACK || !B.my_ref || b[3] != B.my_ref)
        return 0;
    B.my_ref = 0;
    if (!A.proj)
        return 1;
    char path[256];
    snprintf(path, sizeof(path), "%s", (const char *) &b[11]);
    int safe = b[9] != -1; /* (-1: a scrap file, another program's: not where it lives) */
    if (!B.saved || B.saved(path, safe))
        return 1;
    if (B.from != B.win)
        return 1; /* (an export: made in the background, the file isn't there yet) */
    /* Message_DataLoad back: the receiver loads it */
    b[3] = b[2];
    b[4] = MSG_DATALOAD;
    r.r[0] = 18; /* recorded */
    r.r[1] = (intptr_t) b;
    r.r[2] = b[1];
    ro_swi(Wimp_SendMessage, &r);
    if (B.from == B.win)
        close_box();
    return 1;
}

static int saved_project(const char *path, int safe)
{
    return save_to(path, safe);
}

#ifdef RE_TEST
char *re_test_savebox_name(void) { return B.name; }
#endif
