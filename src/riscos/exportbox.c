/* exportbox.c - the Export window (app.h): the project made into a video
 * file (MP4: H.264 and AAC), or its sound alone (WAV or MP3), in the
 * background while editing carries on.
 *
 * File > Export... (Ctrl-E) opens it:
 *   the file icon, to drag to a directory display (or a full name typed
 *   and Export clicked); Preset (the usual choices at once: YouTube,
 *   web, a small file, an archive, a podcast's sound, the sound as it
 *   is; "Custom" when the choices below match none); Format (MP4 video,
 *   WAV sound, MP3 sound: the name's ending and filetype follow); Size
 *   (the project's, 1080, 720, 480 or 360 lines); Quality (Small file,
 *   Normal, High: for MP3, 128, 192 or 320 kbit/s); VideoCore encoder (the
 *   Pi's: much faster; shaded without VCHIQ, or for sound); a line saying
 *   how it's going; Export, which becomes Stop while it runs.
 *
 * The project is saved to a scrap file (a copy: it stays as modified as it
 * was), and this program run again on it with -export (export.h) in a
 * TaskWindow of its own: RISC OS multitasks a TaskWindow pre-emptively, so
 * editing and playing go on. Its output comes here as TaskWindow_Output
 * messages ("progress DONE TOTAL" lines, then "done" or "failed: why");
 * TaskWindow_Morio says it has ended. Stop sends TaskWindow_Morite (killed)
 * and deletes what it had written.
 *
 * Part of riscos-reeledit. GPL version 2 or later.
 */
#include "../export.h"
#include "app.h"
#include "menu.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define Wimp_StartTask     0x400DE
#define OS_File            0x08
/* An exported video's RISC OS filetype: AVI's (&FB2), which players and
   the Filer already know as a video (Reel plays it from a double-click);
   its name keeps "/mp4" for other systems, and programs here look at what
   it holds, not the type (MP4's &BF6 was seen by nothing) */
#define FILETYPE_VIDEO     0xFB2
#define FILETYPE_WAV       0xFB1
#define FILETYPE_MP3       0x1AD
#define FILETYPE_GIF       0x695
#define MSG_TW_OUTPUT      0x808C1
#define MSG_TW_EGO         0x808C2
#define MSG_TW_MORIO       0x808C3
#define MSG_TW_MORITE      0x808C4
#define TXT_ID             0x52454558 /* ("REEX": this program's TaskWindow) */

/* (the icons; Preset and Format added after the first nine, whose numbers the tests click) */
enum { I_FILE, I_NAME, I_SIZE_L, I_SIZE, I_QUALITY_L, I_QUALITY, I_HW, I_STATUS, I_GO, I_PRESET_L, I_PRESET,
       I_FORMAT_L, I_FORMAT, I_N };
enum { M_SIZE, M_QUALITY, M_PRESET, M_FORMAT, M_N };

#define WIDTH  760
#define HEIGHT 508
#define DOWN   128 /* (Size and the rows under it: moved down for Preset and Format) */

static const int HEIGHTS[5] = {0, 1080, 720, 480, 360};
static const char *const SIZE_NAMES[5] = {"The project's", "1080 lines", "720 lines", "480 lines", "360 lines"};
static const char *const QUALITY_NAMES[3] = {"Small file", "Normal", "High"};
static const char *const FORMAT_NAMES[RE_EXPORT_FORMATS] = {"MP4 video", "WAV sound", "MP3 sound", "MKV video",
                                                            "Animated GIF"};
static const int FORMAT_TYPES[RE_EXPORT_FORMATS] = {FILETYPE_VIDEO, FILETYPE_WAV, FILETYPE_MP3, FILETYPE_VIDEO,
                                                    FILETYPE_GIF};
static const char *const MP3_RATES[3] = {"128 kbit/s", "192 kbit/s", "320 kbit/s"}; /* (MP3's qualities) */

/* The presets: format, size (HEIGHTS' index), quality */
typedef struct
{
    const char *name;
    int format, size, quality;
} preset;
static const preset PRESETS[] = {
    {"YouTube (1080p)", RE_EXPORT_MP4, 1, RE_EXPORT_HIGH},
    {"Web (720p)", RE_EXPORT_MP4, 2, RE_EXPORT_NORMAL},
    {"Small file (480p)", RE_EXPORT_MP4, 3, RE_EXPORT_SMALL},
    {"Archive (full size)", RE_EXPORT_MP4, 0, RE_EXPORT_HIGH},
    {"Podcast (MP3)", RE_EXPORT_MP3, 0, RE_EXPORT_NORMAL},
    {"Sound as it is (WAV)", RE_EXPORT_WAV, 0, RE_EXPORT_NORMAL},
    {"Animated GIF (480p)", RE_EXPORT_GIF, 3, RE_EXPORT_NORMAL},
};
#define PRESETS_N ((int) (sizeof(PRESETS) / sizeof(PRESETS[0])))

static struct
{
    int win;
    char name[256];       /* where it goes (a leaf until dragged, or a full name typed) */
    char sprite[16];
    int size, quality, hw, can_hw, format;
    int menu;
    char shown[M_N][24];
    char status[120];
    char go[8];
    /* the export running */
    int running, child;   /* (the TaskWindow's task, once it says so) */
    char out[256];        /* the file being written (RISC OS name) */
    int out_type;         /* its filetype */
    char line[256];       /* output not yet ended by a newline */
    int line_len, result; /* 0 running, 1 done, -1 failed */
    int done, total;
    int stalled;          /* the VideoCore's encoder stopped part way (libx264 carried on) */
    /* waiting for a proxy or a render to stop first (children.c: one at a time) */
    int waiting, wait_safe;
    char wait_path[256];
} X = {0};

int ex_busy(void)
{
    return X.running || X.waiting;
}

int ex_window(void)
{
    return X.win;
}

int ex_running(void)
{
    return X.running;
}

static void redraw_icons(void)
{
    _kernel_swi_regs r;
    int b[4];
    if (!X.win)
        return;
    for (int i = 0; i < I_N; i++) {
        b[0] = X.win; b[1] = i; b[2] = 0; b[3] = 0;
        r.r[1] = (intptr_t) b;
        ro_swi(Wimp_SetIconState, &r);
    }
}

/* The preset the choices match (-1: none, "Custom") */
static int preset_now(void)
{
    for (int i = 0; i < PRESETS_N; i++)
        if (PRESETS[i].format == X.format && PRESETS[i].quality == X.quality
            && (re_export_is_sound(X.format) || PRESETS[i].size == X.size))
            return i;
    return -1;
}

static void shade(int icon, int off)
{
    _kernel_swi_regs r;
    int b[4] = {X.win, icon, off ? 1 << 22 : 0, 1 << 22};
    r.r[1] = (intptr_t) b;
    ro_swi(Wimp_SetIconState, &r);
}

static void show(void)
{
    int p = preset_now(), sound = re_export_is_sound(X.format), no_quality = X.format == RE_EXPORT_WAV
                                                                              || X.format == RE_EXPORT_GIF;
    snprintf(X.shown[M_SIZE], 24, "%s", sound ? "-" : SIZE_NAMES[X.size]);
    snprintf(X.shown[M_QUALITY], 24, "%s", QUALITY_NAMES[X.quality]);
    snprintf(X.shown[M_PRESET], 24, "%s", p < 0 ? "Custom" : PRESETS[p].name);
    snprintf(X.shown[M_FORMAT], 24, "%s", FORMAT_NAMES[X.format]);
    if (no_quality)
        snprintf(X.shown[M_QUALITY], 24, "-");
    else if (X.format == RE_EXPORT_MP3)
        snprintf(X.shown[M_QUALITY], 24, "%s", MP3_RATES[X.quality]);
    snprintf(X.go, sizeof(X.go), "%s", ex_busy() ? "Stop" : "Export");
    redraw_icons();
    if (X.win) { /* the option's tick, and shaded without VCHIQ (or for sound) */
        _kernel_swi_regs r;
        int off = !X.can_hw || sound || X.format == RE_EXPORT_GIF;
        int b[4] = {X.win, I_HW, (X.hw ? 1 << 21 : 0) | (off ? 1 << 22 : 0), (1 << 21) | (1 << 22)};
        r.r[1] = (intptr_t) b;
        ro_swi(Wimp_SetIconState, &r);
        shade(I_SIZE, sound);
        shade(I_QUALITY, no_quality);
    }
}

/* The name's ending made the format's ("Holiday/mp4" gives "Holiday/wav"),
   and the file icon its type's */
static void name_format(void)
{
    char *dot = strrchr(X.name, '.'), *slash = strrchr(X.name, '/');
    if (slash && (!dot || slash > dot))
        *slash = 0;
    size_t n = strlen(X.name);
    snprintf(X.name + n, sizeof(X.name) - n, "/%s", re_export_format_name(X.format));
    snprintf(X.sprite, sizeof(X.sprite), "file_%03x", FORMAT_TYPES[X.format]);
    _kernel_swi_regs r;
    r.r[0] = 24; /* (the Wimp's sprite for its type: if there's none, a plain file's) */
    r.r[2] = (intptr_t) X.sprite;
    if (ro_swi(0x400E9, &r)) /* Wimp_SpriteOp */
        snprintf(X.sprite, sizeof(X.sprite), "file_xxx");
}

static void say(const char *fmt, const char *arg)
{
    snprintf(X.status, sizeof(X.status), fmt, arg ? arg : "");
    show();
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
        icon_t icon[I_N];
    } w;
    static char size_l[] = "Size", quality_l[] = "Quality", hw_text[] = "VideoCore encoder", preset_l[] = "Preset",
                format_l[] = "Format";
    _kernel_swi_regs r;
    memset(&w, 0, sizeof(w));
    w.vis.x1 = WIDTH; w.vis.y1 = HEIGHT;
    w.behind = -1;
    w.flags = (int) 0x86000012u; /* new format, moveable, title, close */
    w.tfg = 7; w.tbg = 2; w.wfg = 7; w.wbg = 1; w.sofg = 3; w.sibg = 1; w.tfocus = 12;
    w.ext.x0 = 0; w.ext.y0 = -HEIGHT; w.ext.x1 = WIDTH; w.ext.y1 = 0;
    w.tflags = 0x1 | 0x8 | 0x10;
    w.sprites = 1;
    memcpy(w.title, "Export", 7);
    w.nicons = I_N;
    const int LABEL = 0x1 | 0x10 | 0x100 | (7 << 24) | (1 << 28);
    const int WRITE = 0x1 | 0x4 | 0x10 | 0x20 | 0x100 | (15 << 12) | (7 << 24) | (0 << 28);
    const int BUTTON = 0x1 | 0x4 | 0x8 | 0x10 | 0x20 | 0x100 | (3 << 12) | (7 << 24) | (1 << 28);
    const int OPTION = 0x1 | 0x2 | 0x10 | 0x100 | (11 << 12) | (7 << 24) | (1 << 28); /* (text and sprite: option) */
    snprintf(X.sprite, sizeof(X.sprite), "file_%03x", FORMAT_TYPES[X.format]);
    r.r[0] = 24; /* (the Wimp's sprite for its type: if there's none, a plain file's) */
    r.r[2] = (intptr_t) X.sprite;
    if (ro_swi(0x400E9, &r)) /* Wimp_SpriteOp */
        snprintf(X.sprite, sizeof(X.sprite), "file_xxx");
    icon_t *ic = w.icon;
    /* (the file icon indirected: the format changes its sprite; 1, the Wimp's sprites) */
    ic[I_FILE] = (icon_t){WIDTH / 2 - 64, -124, WIDTH / 2 + 64, -20,
                          0x2 | 0x8 | 0x10 | 0x100 | (6 << 12) | (7 << 24) | (1 << 28),
                          {X.sprite, (const char *) 1, sizeof(X.sprite)}};
    ic[I_NAME] = (icon_t){16, -188, WIDTH - 16, -136, WRITE, {X.name, "Pptr_write;Ktar", sizeof(X.name)}};
    ic[I_PRESET_L] = (icon_t){16, -252, 136, -200, LABEL, {preset_l, (const char *) -1, sizeof(preset_l)}};
    ic[I_PRESET] = (icon_t){140, -252, WIDTH - 16, -200, BUTTON, {X.shown[M_PRESET], "R5,3", 24}};
    ic[I_FORMAT_L] = (icon_t){16, -316, 136, -264, LABEL, {format_l, (const char *) -1, sizeof(format_l)}};
    ic[I_FORMAT] = (icon_t){140, -316, 400, -264, BUTTON, {X.shown[M_FORMAT], "R5,3", 24}};
    ic[I_SIZE_L] = (icon_t){16, -252 - DOWN, 116, -200 - DOWN, LABEL, {size_l, (const char *) -1, sizeof(size_l)}};
    ic[I_SIZE] = (icon_t){120, -252 - DOWN, 370, -200 - DOWN, BUTTON, {X.shown[M_SIZE], "R5,3", 24}};
    ic[I_QUALITY_L] = (icon_t){390, -252 - DOWN, 500, -200 - DOWN, LABEL, {quality_l, (const char *) -1, sizeof(quality_l)}};
    ic[I_QUALITY] = (icon_t){504, -252 - DOWN, WIDTH - 16, -200 - DOWN, BUTTON, {X.shown[M_QUALITY], "R5,3", 24}};
    ic[I_HW] = (icon_t){16, -304 - DOWN, 380, -260 - DOWN, OPTION, {hw_text, "Soptoff,opton", sizeof(hw_text)}};
    ic[I_STATUS] = (icon_t){16, -364 - DOWN, WIDTH - 200, -312 - DOWN, LABEL, {X.status, (const char *) -1, sizeof(X.status)}};
    ic[I_GO] = (icon_t){WIDTH - 184, -372 - DOWN, WIDTH - 16, -300 - DOWN, BUTTON, {X.go, "R6,3", sizeof(X.go)}};
    r.r[1] = (intptr_t) &w;
    if (ro_swi(Wimp_CreateWindow, &r))
        return -1;
    X.win = (int) r.r[0];
    return 0;
}

/* Does the VideoCore's encoder have its way in (VCHIQ)? */
static int vchiq_there(void)
{
    _kernel_swi_regs r;
    r.r[1] = (intptr_t) "VCHIQ_MsgQueue";
    return !ro_swi(OS_SWINumberFromString, &r);
}

void ex_open(void)
{
    _kernel_swi_regs r;
    if (!A.proj || re_project_length(A.proj) <= 0) {
        app_report("There's nothing to export yet: drag a clip from a directory display to the Timeline first.");
        return;
    }
    if (!X.win) {
        X.can_hw = vchiq_there();
        X.hw = X.can_hw;
        X.quality = RE_EXPORT_NORMAL;
        if (create() < 0)
            return;
    }
    if (!X.running) {
        /* (the project's leaf, as a video's: "Holiday/mlt" gives "Holiday/mp4") */
        const char *leaf = A.path[0] ? A.path : "Video";
#ifdef __riscos__
        const char *sep = strrchr(leaf, '.'), *colon = strrchr(leaf, ':');
        if (colon && (!sep || colon > sep))
            sep = colon;
#else
        const char *sep = strrchr(leaf, '/'); /* (the Linux tests' names) */
#endif
        char base[64];
        snprintf(base, sizeof(base), "%.63s", sep ? sep + 1 : leaf);
        char *ext = strchr(base, '/');
        if (ext)
            *ext = 0;
        snprintf(X.name, sizeof(X.name), "%s/%s", base[0] ? base : "Video", re_export_format_name(X.format));
        if (!X.status[0] || X.result)
            say("Drag the icon to a directory display.", NULL);
    }
    show();
    int st[9];
    st[0] = X.win;
    r.r[1] = (intptr_t) st;
    ro_swi(Wimp_GetWindowState, &r);
    if (!(st[8] & (1 << 16))) {
        st[1] = 360; st[3] = 360 + WIDTH; st[4] = 860; st[2] = 860 - HEIGHT;
    }
    st[5] = 0; st[6] = 0; st[7] = -1;
    r.r[1] = (intptr_t) st;
    ro_swi(Wimp_OpenWindow, &r);
}

/* Started, to a full RISC OS name: 0, or -1 (said) */
static int start(const char *path, int safe)
{
    char proj[300], unix_proj[512], unix_out[512], cmd[1400], fmt[24];
    if (!safe) {
        app_report("Drag the video to a directory display: it's made in the background.");
        return -1;
    }
    if (X.running || !A.proj)
        return -1;
    if (app_child_others(TXT_ID)) { /* (a proxy or render using the VideoCore: stopped first, ex_tick) */
        snprintf(X.wait_path, sizeof(X.wait_path), "%s", path);
        X.wait_safe = safe;
        X.waiting = 1;
        px_pause();
        rr_stop();
        app_log("export to %s: waiting for a proxy or a preview to stop", path);
        say("Waiting for a proxy or preview being made to stop...", NULL);
        show();
        return 0;
    }
    snprintf(proj, sizeof(proj), "<Wimp$ScrapDir>.ReelEdExp");
    const char *uproj = app_mlt_name(proj, unix_proj, sizeof(unix_proj));
    if (re_project_save_copy(A.proj, uproj)) {
        app_report("The project couldn't be saved to a scrap file to export it: is the scrap directory full?");
        return -1;
    }
    snprintf(X.out, sizeof(X.out), "%s", path);
    X.out_type = FORMAT_TYPES[X.format];
    const char *uout = app_mlt_name(path, unix_out, sizeof(unix_out));
    char nums[3][16];
    snprintf(nums[0], 16, "%d", HEIGHTS[X.size]);
    snprintf(nums[1], 16, "%d", X.quality);
    snprintf(nums[2], 16, "%d", X.hw && X.can_hw);
    const char *args[6] = {fmt, uproj, uout, nums[0], nums[1], nums[2]};
    int other = X.format != RE_EXPORT_MP4; /* (not an MP4: "-format wav" (or mp3, mkv, gif) first) */
    snprintf(fmt, sizeof(fmt), "-format %s", re_export_format_name(X.format));
    _kernel_oserror *e = app_child_start("export", other ? args : args + 1, other ? 6 : 5, "ReelEdit export", TXT_ID,
                                         re_export_is_sound(X.format) ? 0 : 2, cmd, sizeof(cmd));
    app_log("export to %s: %s%s%s", path, cmd, e ? ": " : "", e ? e->errmess : "");
    if (e) {
        app_report("The export couldn't be started (TaskWindow).");
        return -1;
    }
    X.running = 1;
    X.child = 0;
    X.result = 0;
    X.line_len = 0;
    X.done = X.total = 0;
    X.stalled = 0;
    say("Starting...", NULL);
    return 0;
}

#ifdef RE_TEST
int re_test_export_start(const char *path) /* (as dragged to a directory) */
{
    return start(path, 1);
}

int re_test_export_waiting(void)
{
    return X.waiting;
}
#endif

static int dragged(const char *path, int safe)
{
    return start(path, safe);
}

void ex_tick(void)
{
    if (X.waiting && !app_child_others(TXT_ID)) {
        X.waiting = 0;
        if (start(X.wait_path, X.wait_safe))
            say("", NULL);
        show();
    }
}

static void stop(void)
{
    _kernel_swi_regs r;
    int m[6];
    if (X.waiting) { /* (not started yet) */
        X.waiting = 0;
        say("Stopped.", NULL);
        show();
        return;
    }
    if (!X.running)
        return;
    if (X.child) {
        memset(m, 0, sizeof(m));
        m[0] = 20; m[4] = MSG_TW_MORITE;
        r.r[0] = 17; r.r[1] = (intptr_t) m; r.r[2] = X.child;
        ro_swi(Wimp_SendMessage, &r);
    }
    X.result = -2; /* (stopped: when it has ended, its file goes) */
    say("Stopping...", NULL);
}

void ex_click(int *b)
{
    _kernel_swi_regs r;
    if (b[4] == I_GO && (b[2] & 5)) {
        if (ex_busy()) {
            stop();
        } else if (!strchr(X.name, '.') && !strchr(X.name, ':')) {
            app_report("To export, drag the icon to a directory display (or type the full name).");
        } else {
            start(X.name, 1);
        }
        return;
    }
    if (b[4] == I_HW && (b[2] & 5)) {
        X.hw = X.can_hw && !X.hw;
        show();
        return;
    }
    if (b[4] == I_FILE && (b[2] & (0x40 | 0x10))) {
        int st[9];
        st[0] = X.win;
        r.r[1] = (intptr_t) st;
        ro_swi(Wimp_GetWindowState, &r);
        int ox = st[1] - st[5], oy = st[4] - st[6];
        const char *leaf = strrchr(X.name, '.');
        sb_drag_file(X.win, ox + WIDTH / 2 - 64, oy - 124, ox + WIDTH / 2 + 64, oy - 20, leaf ? leaf + 1 : X.name,
                     FORMAT_TYPES[X.format], dragged);
        return;
    }
    if ((b[4] != I_SIZE && b[4] != I_QUALITY && b[4] != I_PRESET && b[4] != I_FORMAT) || !(b[2] & 5))
        return;
    if ((b[4] == I_SIZE && re_export_is_sound(X.format))
        || (b[4] == I_QUALITY && (X.format == RE_EXPORT_WAV || X.format == RE_EXPORT_GIF)))
        return; /* (shaded) */
    static MENU(PRESETS_N) m;
    int which = b[4] == I_SIZE ? M_SIZE : b[4] == I_QUALITY ? M_QUALITY : b[4] == I_PRESET ? M_PRESET : M_FORMAT;
    int n = which == M_SIZE ? 5 : which == M_QUALITY ? 3 : which == M_PRESET ? PRESETS_N : RE_EXPORT_FORMATS;
    int now = which == M_SIZE ? X.size : which == M_QUALITY ? X.quality : which == M_PRESET ? preset_now() : X.format;
    static const char *const TITLES[M_N] = {"Size", "Quality", "Preset", "Format"};
    memset(&m, 0, sizeof(m));
    snprintf(m.title, sizeof(m.title), "%s", TITLES[which]);
    m.tfg = 7, m.tbg = 2, m.wfg = 7, m.wbg = 0;
    m.w = which == M_PRESET ? 380 : 280, m.h = 44;
    for (int i = 0; i < n; i++) {
        const char *t = which == M_SIZE      ? SIZE_NAMES[i]
                        : which == M_QUALITY ? (X.format == RE_EXPORT_MP3 ? MP3_RATES[i] : QUALITY_NAMES[i])
                        : which == M_PRESET  ? PRESETS[i].name
                                             : FORMAT_NAMES[i];
        m.item[i].flags = (i == n - 1 ? 0x80 : 0) | (i == now ? 1 : 0);
        m.item[i].sub = -1;
        m.item[i].iflags = ITEM_FLAGS;
        m.item[i].text = t;
        m.item[i].valid = (const char *) -1;
        m.item[i].len = (int) strlen(t) + 1;
    }
    X.menu = which;
    r.r[1] = (intptr_t) &m;
    r.r[2] = b[0] - 64;
    r.r[3] = b[1] + 20;
    ro_swi(Wimp_CreateMenu, &r);
    app_export_menu_opened();
}

void ex_menu_select(int *b)
{
    if (b[0] < 0)
        return;
    int format = X.format;
    if (X.menu == M_SIZE && b[0] < 5)
        X.size = b[0];
    else if (X.menu == M_QUALITY && b[0] < 3)
        X.quality = b[0];
    else if (X.menu == M_FORMAT && b[0] < RE_EXPORT_FORMATS)
        X.format = b[0];
    else if (X.menu == M_PRESET && b[0] < PRESETS_N) {
        X.format = PRESETS[b[0]].format;
        X.size = PRESETS[b[0]].size;
        X.quality = PRESETS[b[0]].quality;
    }
    if (X.format != format && !X.running)
        name_format();
    show();
}

void ex_key(int *b)
{
    _kernel_swi_regs r;
    if (b[6] == 13 && !X.running) {
        b[2] = 4; b[4] = I_GO;
        ex_click(b);
        return;
    }
    r.r[0] = b[6];
    ro_swi(Wimp_ProcessKey, &r);
}

/* A line the export said */
static void heard(const char *line)
{
    char t[200];
    int d, n;
    if (sscanf(line, "progress %d %d", &d, &n) == 2) {
        X.done = d;
        X.total = n;
        if (n > 0) {
            snprintf(t, sizeof(t), "Exporting: %d%% (%d of %d frames)", (int) (100.0 * d / n), d, n);
            say("%.119s", t);
        }
        return;
    }
    if (app_child_said(line)) {
        X.stalled = 1;
        return;
    }
    app_log("export: %s", line);
    if (!strcmp(line, "done")) {
        X.result = 1;
    } else if (!strncmp(line, "failed: ", 8)) {
        X.result = X.result == -2 ? -2 : -1;
        snprintf(t, sizeof(t), "The export failed: %.150s", line + 8);
        say("%.119s", t);
        app_log("export: the project's copy it was given is kept, <Wimp$ScrapDir>.ReelEdExp, until the next export");
    }
}

/* It has ended: as it said */
static void ended(void)
{
    _kernel_swi_regs r;
    char t[300];
    X.running = 0;
    X.child = 0;
    app_child_ended(TXT_ID);
    const char *leaf = strrchr(X.out, '.');
    leaf = leaf ? leaf + 1 : X.out;
    if (X.result == 1) {
        r.r[0] = 18; r.r[1] = (intptr_t) X.out; r.r[2] = X.out_type;
        ro_swi(OS_File, &r);
        snprintf(t, sizeof(t), X.stalled ? "Exported (by the ARM): %.60s. Restart the Pi before the next."
                                         : "Exported: %.80s", leaf);
        say("%.119s", t);
    } else {
        char unix_out[512];
        remove(app_mlt_name(X.out, unix_out, sizeof(unix_out))); /* (a part made: gone) */
        if (X.result == -2) {
            say("Stopped.", NULL);
        } else {
            if (X.result == 0)
                say("The export ended without finishing.", NULL);
            app_report(X.status);
        }
    }
    app_log("export ended: %s", X.status);
}

int ex_message(int *b)
{
    if (b[4] == MSG_TW_EGO && X.running && b[5] == TXT_ID) {
        X.child = b[1];
        return 1;
    }
    if (b[4] == MSG_TW_OUTPUT && X.running && b[1] == X.child) {
        int n = b[5];
        const char *d = (const char *) &b[6];
        for (int i = 0; i < n && i < 232; i++) {
            if (d[i] == '\n' || d[i] == '\r') {
                X.line[X.line_len] = 0;
                if (X.line_len)
                    heard(X.line);
                X.line_len = 0;
            } else if (X.line_len < (int) sizeof(X.line) - 1) {
                X.line[X.line_len++] = d[i];
            }
        }
        return 1;
    }
    if (b[4] == MSG_TW_MORIO && X.running && b[1] == X.child) {
        if (X.line_len) {
            X.line[X.line_len] = 0;
            heard(X.line);
            X.line_len = 0;
        }
        ended();
        return 1;
    }
    return 0;
}

const char *ex_help(int icon)
{
    switch (icon) {
    case I_FILE: return "Drag this to a directory display to export the project there.";
    case I_PRESET: return "Click to choose the usual settings at once: for YouTube, the web, a small file, keeping, "
                          "or the sound alone.";
    case I_FORMAT: return "Click to choose what's made: an MP4 video, or the sound alone as a WAV or an MP3.";
    case I_NAME: return "The video's name: drag the icon to save it, or type a full name and click Export.";
    case I_SIZE: return "Click to choose the video's size: the project's, or fewer lines (the shape kept).";
    case I_QUALITY: return "Click to choose the quality: a small file, normal, or high (a bigger file).";
    case I_HW: return "Click to make the video with the Pi's VideoCore: several times faster than the ARM.|M"
                      "Shaded without the VCHIQ module.";
    case I_GO: return X.running ? "Click to stop the export (the part made is deleted)."
                                : "Click to export to the full name typed.";
    default: return "This is the Export window: the project made into a video or a sound file, while you carry on editing.";
    }
}

#ifdef RE_TEST
char *re_test_export_name(void) { return X.name; }
void re_test_export_choices(int *format, int *size, int *quality)
{
    *format = X.format;
    *size = X.size;
    *quality = X.quality;
}
const char *re_test_export_status(void) { return X.status; }
#endif
