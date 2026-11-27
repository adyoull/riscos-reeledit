/* fullscreen.c - the picture over the whole screen (app.h): View > Full
 * screen, or F11. A window the size of the screen, black, with no border,
 * in front of everything; the picture is shown in it (display.c, fitted
 * with its shape kept, as in the Viewer: the VideoOverlay's GPU scaling on
 * the Pi). The keys work as in the Viewer (Space plays, J K L, the arrows);
 * Escape, F11 or a click puts the Viewer back.
 *
 * Part of riscos-reeledit. GPL version 2 or later.
 */
#include "app.h"
#include "display.h"

#include <stdio.h>
#include <string.h>

#define KEY_F11 0x1CB

static struct
{
    int win, on, w, h;
} F;

int fs_window(void)
{
    return F.win;
}

int fs_on(void)
{
    return F.on;
}

static int mode_var(int var)
{
    _kernel_swi_regs r;
    r.r[0] = -1;
    r.r[1] = var;
    return ro_swi(OS_ReadModeVariable, &r) ? 0 : (int) r.r[2];
}

static int create(void)
{
    struct
    {
        ro_box vis;
        int sx, sy, behind, flags;
        unsigned char tfg, tbg, wfg, wbg, sofg, sibg, tfocus, xflags;
        ro_box ext;
        int tflags, wbutton, sprites;
        short minw, minh;
        struct
        {
            char *text;
            const char *valid;
            int len;
        } title;
        int nicons;
    } w;
    _kernel_swi_regs r;
    static char title[] = "";
    memset(&w, 0, sizeof(w));
    w.vis.x1 = 640; w.vis.y1 = 480;
    w.behind = -1;
    w.flags = (int) 0x80000040u; /* new format; may go off the screen (its edges, exactly) */
    w.tfg = 0xFF; /* (no frame) */
    w.tbg = 2; w.wfg = 7; w.wbg = 7; /* (black) */
    w.sofg = 3; w.sibg = 1; w.tfocus = 12;
    w.ext.x0 = 0; w.ext.y0 = -8192; w.ext.x1 = 8192; w.ext.y1 = 0;
    w.wbutton = 3 << 12; /* (clicks) */
    w.sprites = 1;
    w.title.text = title;
    w.title.valid = (const char *) -1;
    w.title.len = 1;
    r.r[1] = (intptr_t) &w;
    if (ro_swi(Wimp_CreateWindow, &r))
        return -1;
    F.win = (int) r.r[0];
    return 0;
}

void fs_place(void)
{
    ro_box pic = {0, -F.h, F.w, 0};
    if (F.on)
        re_display_place(F.win, pic);
}

void fs_open(void)
{
    _kernel_swi_regs r;
    if (F.on || !A.proj || !A.e || re_project_length(A.proj) <= 0 || (!F.win && create() < 0))
        return;
    F.w = (mode_var(11) + 1) << mode_var(4);
    F.h = (mode_var(12) + 1) << mode_var(5);
    int st[8] = {F.win, 0, 0, F.w, F.h, 0, 0, -1};
    r.r[1] = (intptr_t) st;
    if (ro_swi(Wimp_OpenWindow, &r))
        return;
    F.on = 1;
    fs_place();
    r.r[0] = F.win; r.r[1] = -1; r.r[2] = 0; r.r[3] = 0; r.r[4] = 1 << 25; r.r[5] = -1; /* (the keys: an invisible caret) */
    ro_swi(Wimp_SetCaretPosition, &r);
    re_engine_refresh(A.e);
    app_log("full screen: %dx%d OS units", F.w, F.h);
}

void fs_close(void)
{
    _kernel_swi_regs r;
    if (!F.on)
        return;
    F.on = 0;
    r.r[1] = (intptr_t) &F.win;
    ro_swi(Wimp_CloseWindow, &r);
    app_viewer_display(); /* (the picture back in the Viewer) */
    app_log("full screen: off");
}

void fs_redraw(int *b)
{
    _kernel_swi_regs r;
    r.r[1] = (intptr_t) b;
    if (ro_swi(Wimp_RedrawWindow, &r) || !r.r[0])
        return;
    re_display_redraw(b);
}

void fs_click(int *b)
{
    (void) b;
    fs_close();
}

void fs_key(int *b)
{
    _kernel_swi_regs r;
    int k = b[6];
    if (k == 27 || k == KEY_F11) {
        if (k == 27 && A.e)
            app_set_speed(0);
        fs_close();
        return;
    }
    if (app_key(k))
        return;
    r.r[0] = k;
    ro_swi(Wimp_ProcessKey, &r);
}
