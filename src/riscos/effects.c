/* effects.c - giving clips effects (app.h): fades and dissolves, from the
 * Timeline's context menu (Menu over a clip or a dissolve), the Edit menu
 * and D. What they do to the project is project.h's (fade.c, dissolve.c);
 * this is the desktop's side: which clip, how long, the menu.
 *
 * The context menu, over a clip ("Clip"):
 *   Fade in, Fade out        ticked when it has one; chosen again, it goes
 *   Sound >  Mute; Fade in, Fade out (the sound alone, a second): each
 *            ticked when it's so, chosen again it goes; Volume > +12 dB
 *            to -36 dB (the level ticked); shaded for a clip without sound
 *   Speed >  400% to 25% (the speed ticked; reversed, it stays so), and
 *            Reversed (ticked when it is; chosen again, forwards); shaded
 *            for a clip beside a dissolve
 *   Dissolve from the clip before, Dissolve into the clip after
 *                            a second long, from the clips' frames beyond
 *                            the cut where they have them; shaded with no
 *                            clip there, or a dissolve there already
 *   Delete, Video information...
 * over a dissolve ("Dissolve"): Delete (the clips as they were).
 * Each effect is drawn on the Timeline as a box over the frames it covers;
 * dragging the box's inner edge makes it longer or shorter (timeline.c).
 *
 * Part of riscos-reeledit. GPL version 2 or later.
 */
#include "app.h"
#include "menu.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define Wimp_CreateMenu     0x400D4
#define Wimp_GetPointerInfo 0x400CF

/* ---- the effects ---------------------------------------------------------------------------- */

int fx_fade_toggle(int item, int end)
{
    re_item it;
    if (!A.proj || item < 0 || re_project_item(A.proj, item, &it) || it.gap || it.mix)
        return 0;
    int has = end ? it.fade_out : it.fade_in;
    if (!re_project_fade(A.proj, item, end, has ? 0 : re_project_frames(A.proj, 1.0)))
        return 0;
    app_log("fade %s on item %d: %s", end ? "out" : "in", item, has ? "taken away" : "made");
    app_edited();
    return 1;
}

int fx_mute_toggle(int item)
{
    re_item it;
    if (!A.proj || item < 0 || re_project_item(A.proj, item, &it) || it.gap || it.mix
        || !re_project_mute(A.proj, item, !it.muted))
        return 0;
    app_log("item %d: sound %s", item, it.muted ? "back" : "muted");
    app_edited();
    return 1;
}

/* A clip's sound put on an audio track, the clip muted (detach.c) */
static int fx_detach(int item)
{
    int k = -1, i = -1;
    if (!A.proj || re_project_detach_sound(A.proj, item, &k, &i))
        return 0;
    app_log("item %d: sound detached to A%d, %d", item, k + 1, i);
    app_edited();
    return 0; /* (no menu again: the clip's sound's gone) */
}

int fx_volume(int item, int db)
{
    if (!A.proj || !re_project_volume(A.proj, item, db))
        return 0;
    app_log("item %d: volume %d dB", item, db);
    app_edited();
    return 1;
}

int fx_sound_fade_toggle(int item, int end)
{
    re_item it;
    if (!A.proj || item < 0 || re_project_item(A.proj, item, &it) || it.gap || it.mix)
        return 0;
    int has = end ? it.sound_fade_out : it.sound_fade_in;
    if (!re_project_sound_fade(A.proj, item, end, has ? 0 : re_project_frames(A.proj, 1.0)))
        return 0;
    app_log("sound fade %s on item %d: %s", end ? "out" : "in", item, has ? "taken away" : "made");
    app_edited();
    return 1;
}

/* A clip's speed (%): 1 changed */
int fx_speed(int item, int percent)
{
    if (!A.proj || !re_project_speed(A.proj, item, percent)) {
        app_report("Its speed can't be changed: a picture's can't, nor a clip's in a dissolve (take the dissolve "
                   "out first).");
        return 0;
    }
    app_log("item %d: speed %d%%", item, percent);
    app_edited();
    return 1;
}

int fx_dissolve(int before)
{
    int m = A.proj && before >= 0 ? re_project_dissolve(A.proj, before, re_project_frames(A.proj, 1.0), 0) : -1;
    re_item it;
    if (m < 0 || re_project_item(A.proj, m, &it))
        return -1;
    app_log("dissolve: %d frames from %d", it.length, it.start);
    A.sel = m;
    app_edited();
    app_seek(it.start);
    return m;
}

int fx_dissolve_at_cut(void)
{
    return A.proj ? fx_dissolve(re_project_dissolve_cut(A.proj, app_position())) : -1;
}

/* ---- the context menu ------------------------------------------------------------------------ */

enum { C_FADE_IN, C_FADE_OUT, C_SOUND, C_SPEED, C_FROM, C_INTO, C_DELETE, C_INFO };
#define N_SPEEDS 8
static const int SPEEDS[N_SPEEDS] = {400, 200, 150, 125, 100, 75, 50, 25};
static MENU(N_SPEEDS + 1) m_speed = {"Speed", 7, 2, 7, 0, 200, 44, 0,
                                     {{0, -1, IT("400%")}, {0, -1, IT("200%")}, {0, -1, IT("150%")},
                                      {0, -1, IT("125%")}, {0, -1, IT("100%")}, {0, -1, IT("75%")},
                                      {0, -1, IT("50%")}, {2, -1, IT("25%")}, {0x80, -1, IT("Reversed")}}};
static MENU(5) m_sound = {"Sound", 7, 2, 7, 0, 300, 44, 0,
                          {{2, -1, IT("Mute")}, {0, -1, IT("Fade in")}, {2, -1, IT("Fade out")},
                           {2, 0, IT("Volume")}, {0x80, -1, IT("Detach the sound")}}};
const int FX_LEVELS[FX_N_LEVELS] = {12, 6, 3, 0, -3, -6, -12, -18, -24, -36};
static MENU(FX_N_LEVELS) m_volume = {"Volume", 7, 2, 7, 0, 200, 44, 0,
                                     {{0, -1, IT("+12 dB")}, {0, -1, IT("+6 dB")}, {0, -1, IT("+3 dB")},
                                      {0, -1, IT("0 dB")}, {0, -1, IT("-3 dB")}, {0, -1, IT("-6 dB")},
                                      {0, -1, IT("-12 dB")}, {0, -1, IT("-18 dB")}, {0, -1, IT("-24 dB")},
                                      {0x80, -1, IT("-36 dB")}}};
static MENU(8) m_clip = {"Clip", 7, 2, 7, 0, 440, 44, 0,
                         {{0, -1, IT("Fade in")}, {0, -1, IT("Fade out")}, {0, 0, IT("Sound")}, {2, 0, IT("Speed")},
                          {0, -1, IT("Dissolve from the clip before")}, {2, -1, IT("Dissolve into the clip after")},
                          {0, -1, IT("Delete")}, {0x80, -1, IT("Video information...")}}};

intptr_t fx_volume_menu(int volume)
{
    for (int k = 0; k < FX_N_LEVELS; k++)
        menu_tick(&m_volume.item[k].flags, FX_LEVELS[k] == volume);
    return (intptr_t) &m_volume;
}

intptr_t fx_sound_menu(int muted, int fade_in, int fade_out, int in_off, int out_off, int volume, int detach_off)
{
    menu_shade(&m_sound.item[S_DETACH].iflags, detach_off);
    menu_tick(&m_sound.item[S_MUTE].flags, muted);
    menu_tick(&m_sound.item[S_FADE_IN].flags, fade_in > 0);
    menu_tick(&m_sound.item[S_FADE_OUT].flags, fade_out > 0);
    menu_shade(&m_sound.item[S_FADE_IN].iflags, in_off);
    menu_shade(&m_sound.item[S_FADE_OUT].iflags, out_off);
    m_sound.item[S_VOLUME].sub = fx_volume_menu(volume);
    return (intptr_t) &m_sound;
}
static MENU(1) m_mix = {"Dissolve", 7, 2, 7, 0, 200, 44, 0, {{0x80, -1, IT("Delete")}}};

static struct
{
    int item, x, y;
} C = {-1, 0, 0};

/* A dissolve can be made at the cut between items a and a + 1 */
static int can_dissolve(int a)
{
    re_item x, y;
    return a >= 0 && !re_project_item(A.proj, a, &x) && !re_project_item(A.proj, a + 1, &y) && !x.gap && !x.mix
           && !y.gap && !y.mix;
}

void fx_menu_open(int x, int y, int item)
{
    re_item it;
    _kernel_swi_regs r;
    if (!A.proj || re_project_item(A.proj, item, &it) || it.gap)
        return;
    C.item = item;
    C.x = x;
    C.y = y;
    tl_select(item);
    if (it.mix) {
        r.r[1] = (intptr_t) &m_mix;
    } else {
        menu_tick(&m_clip.item[C_FADE_IN].flags, it.fade_in > 0);
        menu_tick(&m_clip.item[C_FADE_OUT].flags, it.fade_out > 0);
        /* (an end in a dissolve has no fade) */
        re_item n;
        menu_shade(&m_clip.item[C_FADE_IN].iflags, item > 0 && !re_project_item(A.proj, item - 1, &n) && n.mix);
        int in_dissolved = item > 0 && !re_project_item(A.proj, item - 1, &n) && n.mix;
        int out_dissolved = !re_project_item(A.proj, item + 1, &n) && n.mix;
        menu_shade(&m_clip.item[C_FADE_OUT].iflags, out_dissolved);
        m_clip.item[C_SOUND].sub =
            fx_sound_menu(it.muted, it.sound_fade_in, it.sound_fade_out, in_dissolved, out_dissolved, it.volume,
                          it.muted || it.countdown);
        menu_shade(&m_clip.item[C_SOUND].iflags, !it.sound);
        m_clip.item[C_SPEED].sub = (intptr_t) &m_speed;
        for (int k = 0; k < N_SPEEDS; k++)
            menu_tick(&m_speed.item[k].flags, SPEEDS[k] == abs(it.speed));
        menu_tick(&m_speed.item[N_SPEEDS].flags, it.speed < 0);
        menu_shade(&m_clip.item[C_SPEED].iflags, in_dissolved || out_dissolved);
        menu_shade(&m_clip.item[C_FROM].iflags, !can_dissolve(item - 1));
        menu_shade(&m_clip.item[C_INTO].iflags, !can_dissolve(item));
        r.r[1] = (intptr_t) &m_clip;
    }
    r.r[2] = x - 64;
    r.r[3] = y;
    _kernel_oserror *e = ro_swi(Wimp_CreateMenu, &r);
    app_log("context menu for item %d at %d,%d%s%s", item, x, y, e ? ": " : "", e ? e->errmess : "");
}

void fx_menu_select(int *b)
{
    re_item it;
    int i = C.item, again = 0;
    if (!A.proj || i < 0 || re_project_item(A.proj, i, &it) || b[0] < 0)
        return;
    if (it.mix) {
        app_delete(i, 1);
        return;
    }
    switch (b[0]) {
    case C_FADE_IN: again = fx_fade_toggle(i, 0); break;
    case C_FADE_OUT: again = fx_fade_toggle(i, 1); break;
    case C_SOUND:
        again = b[1] == S_MUTE ? fx_mute_toggle(i) : b[1] == S_FADE_IN ? fx_sound_fade_toggle(i, 0)
                : b[1] == S_FADE_OUT ? fx_sound_fade_toggle(i, 1)
                : b[1] == S_VOLUME && b[2] >= 0 && b[2] < FX_N_LEVELS ? fx_volume(i, FX_LEVELS[b[2]])
                : b[1] == S_DETACH ? fx_detach(i)
                : 0;
        break;
    case C_SPEED:
        if (b[1] >= 0 && b[1] < N_SPEEDS)
            again = fx_speed(i, it.speed < 0 ? -SPEEDS[b[1]] : SPEEDS[b[1]]);
        else if (b[1] == N_SPEEDS)
            again = fx_speed(i, -it.speed);
        break;
    case C_FROM: fx_dissolve(i - 1); break;
    case C_INTO: fx_dissolve(i); break;
    case C_DELETE: app_delete(i, 1); break;
    case C_INFO: info_open(); break;
    }
    /* Adjust: the menu stays open, for the same clip (a fade toggled) */
    int p[5];
    _kernel_swi_regs r;
    r.r[1] = (intptr_t) p;
    if (again && !ro_swi(Wimp_GetPointerInfo, &r) && (p[2] & 1))
        fx_menu_open(C.x, C.y, i);
}
