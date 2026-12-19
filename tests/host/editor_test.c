/* editor_test - !ReelEdit's editor (src/riscos: viewer.c, timeline.c,
 * savebox.c, display.c, sound.c) driven by a scripted fake Wimp, with the
 * real MLT and FFmpeg, and fake VideoOverlay, SharedSoundBuffer and clock.
 *
 *   editor_test numbered-snd.mp4 numbered.mp4
 * numbered-snd.mp4: 320x180, 25 fps, 75 frames, frame n a grey of luma
 * 16 + 2n, a 440 Hz tone at 44.1 kHz; numbered.mp4 the same, silent.
 *
 * The script:
 *   - a directory dropped on the icon is refused; Select on the icon opens
 *     the editor (the Viewer and the Timeline under it) on an empty
 *     project, with no null events;
 *   - a clip dropped on the Timeline goes in, the Viewer shows its first
 *     frame (a sprite), the title says <Untitled> *, and the Timeline
 *     draws it with its name;
 *   - playing: at the clock through the overlay, Wimp_PollIdle between
 *     pictures, the sound 0.4 s ahead; a window over the picture hides the
 *     overlay; Space stops (drawn in the window, the sound cleared); L, J,
 *     K, Escape, Home, End; Select on the icon brings the Viewer to the
 *     front; playing to the end stops there;
 *   - editing: a second clip dropped on the Timeline near the start of the
 *     first goes before it; a click
 *     on the ruler moves the playhead; S splits there; a click on a clip
 *     selects it (drawn in orange) and Delete removes it, the rest closing
 *     up; View > Zoom in (the menu) widens the Timeline;
 *   - saving: F3 opens the save box (never saved); a full name typed and
 *     Return saves there (MLT XML, filetype &F80), the title the name
 *     without a star; the file icon dragged to a directory display: the
 *     Message_DataSave / DataSaveAck / DataLoad exchange, saved there;
 *   - closing with changes asks: Cancel keeps it open, Discard closes it
 *     (the engine and the overlay with it);
 *   - the project saved by the drag (type XML, no extension) dropped on the
 *     icon opens again, the same; changed, then the desktop shutting down
 *     (Message_PreQuit): asked, Discard, the shutdown started again
 *     (Ctrl-Shift-F12 to the task that began it), quit.
 *
 * Part of riscos-reeledit. GPL version 2 or later.
 */
#include <kernel.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include "project.h"
#include "export.h"
#include "riscos/menu.h"
#include "sprites.h"
#include "still.h"
#include "fake/screens.h"
#include "riscos/sound.h"
int app_position(void); /* (viewer.c's) */
int re_test_previews(int *thumbs, int *wave_rects); /* (previews.c's) */
int re_test_previews_stand_ins(void);
int re_test_previews_pending(void);
int re_test_renders(void); /* (renders.c's) */
int re_test_previews_playing(void);
int rr_stretches(int i, int *start, int *length, int *made);
static int render_starts, render_jobs, render_progress_seen, proxy_starts;
static char proxy_made[300];
const char *re_test_tl_title(void);
re_project *re_test_project(void);
static int big_item(void) /* (the big clip's item: -1 none) */
{
    for (int i = 0; i < re_project_items(re_test_project()); i++) {
        re_item it;
        if (!re_project_item(re_test_project(), i, &it) && !strcmp(it.name, "big.mp4"))
            return i;
    }
    return -1;
}
static int thumb_plots; /* (the Timeline's thumbnails plotted) */

int reeledit_main(int argc, char **argv);
int re_test_position(void);
int re_display_window(void);
double re_test_speed(void);
int re_test_open(void);
re_project *re_test_project(void);
int re_test_selected(void);
int re_test_overlay_selected(void);
int re_test_mark(int out);
int re_test_snap(void);
int re_test_measuring(void);
int re_test_busy(void);
const char *re_test_title(void);
void re_test_crash(void);
#define AUTOSAVE "<Choices$Write>.ReelEdit.Autosave" /* (the RISC OS name, as a file here) */
char *re_test_savebox_name(void);
char *re_test_title_line(int n);
void re_test_shape(int w, int h);
int re_test_meter_x(int c);
int re_test_meter_left(void);
static int meter_playing;
void re_test_title_settings(int *anim, int *place, char *preset, int size);
char *re_test_export_name(void);
void re_test_export_choices(int *format, int *size, int *quality);
char *re_test_marker_name(void);
int re_test_pointer(void);
enum { PTR_DEFAULT, PTR_TRIM, PTR_MOVE, PTR_ROLL, PTR_SIZE }; /* (pointers.c's shapes) */
typedef struct { int x0, y0, x1, y1; } pic_box;
int app_picture_box(pic_box *box);
int re_test_ov_selected(void);
int re_test_inspector_value(int row);
int re_test_clips_selected(void);
int re_test_audio_selected(int *track);
static int au_track_sel(void) { int t; re_test_audio_selected(&t); return t; }
static int au_sel(void) { int t; return re_test_audio_selected(&t); }
const char *re_test_export_status(void);

static int fails;
static int phase, phase_cs;
#define CHECK(c, ...)                                                                                              \
    do {                                                                                                           \
        if (!(c)) {                                                                                                \
            fails++;                                                                                               \
            printf("FAIL (phase %d): ", phase);                                                                    \
            printf(__VA_ARGS__);                                                                                   \
            printf("\n");                                                                                          \
        }                                                                                                          \
    } while (0)

static const char *clip, *clip2, *clip3, *clip4;
static char typed_path[300], dragged_path[300], frame_path[300];

/* ---- the fake machine ------------------------------------------------------- */

#define VIEWER 0x1000 /* the windows, in the order the program makes them */
#define TL     0x1100
#define INSPW  0x1200 /* (the Inspector: made with the editor) */
#define INFO   0x1300 /* (made before the save box in this script) */
#define SAVEB  0x1400
#define TITLEW 0x1500 /* (the Title window: drawn by the Wimp) */
#define EXPW   0x1600 /* (the Export window: drawn by the Wimp) */
#define CLIPW  0x1700 /* (the Clips window) */
#define FULLW  0x1800 /* (the full screen window) */
#define COVER  0x2000
#define FILER  0x3000 /* a directory display */
#define TASK   0x4321
#define BAR_ICON 7
#define VO_BASE 0x5A000
static const char *const vo_names[] = {
    "VideoOverlay_Create", "VideoOverlay_Destroy", "VideoOverlay_DisplayBuffer", "VideoOverlay_MapBuffer",
    "VideoOverlay_UnmapBuffer", "VideoOverlay_SetScale", "VideoOverlay_SetWindow", "VideoOverlay_SetPosition",
    "VideoOverlay_RedrawWindow"};

typedef struct
{
    int open, box[4], scroll_x, behind, redraw, extent_w;
} fwin;
static fwin W[9]; /* VIEWER, TL, INSPW, INFO, SAVEB, TITLEW, EXPW, CLIPW, FULLW */
static int windows_made;
static fwin *win(int h)
{
    int i = (h - VIEWER) / 0x100;
    return h >= VIEWER && i < 9 && (h - VIEWER) % 0x100 == 0 ? &W[i] : NULL;
}

static unsigned fake_cs = 1000;
static unsigned slept;
static int polls, idle_polls, null_events, last_mask;
static int covered, shift_key, ctrl_key;
static char help_text[256], drag_name0[64];
static int whole_redraws;
static int starts, guide_starts, morites, exports_typed, mark2_reports;
static int other_type, other_types; /* (filetypes set but a project's and a video's) */
static int pointer_shape = 1, pointers_defined; /* (OS_Byte 106, OS_Word 21) */
static int last_drag[10]; /* (Wimp_DragBox's block) */
static char other_type_path[300];
static char saved_layout[256], saved_title[300];
static char start_cmd[1500];
/* A child's arguments (children.c: in a scrap file, !RunImage -MODE @file):
   how many, read into a (the file then gone), or -1 */
const char *re_test_own_decoders(void);
int re_test_export_start(const char *path);
int re_test_export_waiting(void);
int ex_busy(void);
static char child_decoders[64]; /* (the last child's "-decoders" share, from child_args) */
static int child_args(const char *mode, char a[][300], int max)
{
    char key[32], file[600];
    snprintf(key, sizeof(key), "-%s @", mode);
    const char *x = strstr(start_cmd, key);
    if (!x)
        return -1;
    x += strlen(key);
    int n = 0;
    while (x[n] && x[n] != '"' && n < (int) sizeof(file) - 1) {
        file[n] = x[n];
        n++;
    }
    file[n] = 0;
    char **args;
    int k = re_export_args(file, &args), skip = 0;
    child_decoders[0] = 0;
    if (k > 0 && !strncmp(args[0], "-decoders ", 10)) { /* (children.c's share of the VideoCore) */
        snprintf(child_decoders, sizeof(child_decoders), "%s", args[0] + 10);
        skip = 1;
    }
    for (int i = skip; i < k && i - skip < max; i++)
        snprintf(a[i - skip], 300, "%s", args[i]);
    if (k >= 0)
        re_export_args_free(args, k);
    return k < 0 ? k : k - skip;
}

static int plots, reports, questions, answer = 3, closedown, acks, menus, menu_count, savebox_opens, drags;
static int filetypes_set, dataloads_sent, plots_tl, prequit_acks, key_sent;
void tl_refresh(void);
static int moritas_sent; /* (TaskWindow_Morite: a child killed) */
static int plots_wide; /* (OS_Plot given a coordinate past the VDU's 16 bits) */
static char last_text[128], filetype_path[300], all_text[16384];
static char watch_text[64]; /* (a text whose x is noted: watch_x; and the playhead's timecode's, tc_x) */
static int watch_x = -99999, tc_x = -99999;
static char last_report[300]; /* (the last Wimp_ReportError's text, with no buttons) */
static int reports_mark;
static unsigned colours_seen; /* bit 0: the selected clip's orange set */
static int ptr[5];            /* Wimp_GetPointerInfo */
static int datasave_ref, ref_next = 900;
static char datasave_leaf[64];
static int *plot_area;
static int ov_made, ov_destroyed, ov_shown_bank = -1, ov_displays, ov_w, ov_h;
static uint8_t *ov_buf[3];
static int ov_block[6], ov_redraws, ov_redraws_outside;
static int ssb_closes, ssb_playing;
static unsigned ssb_bytes, ssb_added, ssb_played, ssb_play_cs;
static double ssb_level;
static uint32_t ssb_first_word; /* (the last block's first sample pair, as queued) */
static _kernel_oserror err = {1, "fake: not here"};

static void fail_quit(const char *why, ...) __attribute__((format(printf, 1, 2)));
static void fail_quit(const char *why, ...)
{
    va_list ap;
    printf("FAIL (phase %d): ", phase);
    va_start(ap, why);
    vprintf(why, ap);
    va_end(ap);
    printf("\n");
    exit(1);
}

static void window_state(int *b)
{
    int h = b[0];
    fwin *w = win(h);
    if (w) {
        b[1] = w->box[0]; b[2] = w->box[1]; b[3] = w->box[2]; b[4] = w->box[3];
        b[5] = w->scroll_x; b[6] = 0;
        b[7] = h == VIEWER && covered ? COVER : -1;
        b[8] = w->open ? 1 << 16 : 0;
    } else if (h == COVER) { /* over the middle of the Viewer's picture */
        int cx = (W[0].box[0] + W[0].box[2]) / 2, cy = (W[0].box[1] + W[0].box[3]) / 2;
        b[1] = cx - 100; b[2] = cy - 100; b[3] = cx + 100; b[4] = cy + 100;
        b[5] = b[6] = 0;
        b[7] = -1;
        b[8] = 1 << 16;
    }
}

/* one rectangle: the window's visible area (redraw) or the box asked for (update) */
static void rect_block(int *b, int update)
{
    fwin *w = win(b[0]);
    if (!w)
        fail_quit("a redraw of a window that isn't ours");
    int ox = w->box[0] - w->scroll_x, oy = w->box[3];
    int c[4] = {w->box[0], w->box[1], w->box[2], w->box[3]};
    if (update) {
        c[0] = ox + b[1]; c[1] = oy + b[2]; c[2] = ox + b[3]; c[3] = oy + b[4];
    }
    b[1] = w->box[0]; b[2] = w->box[1]; b[3] = w->box[2]; b[4] = w->box[3];
    b[5] = w->scroll_x; b[6] = 0;
    b[7] = c[0]; b[8] = c[1]; b[9] = c[2]; b[10] = c[3];
}

static unsigned ssb_heard(void)
{
    unsigned p = ssb_played;
    if (ssb_playing)
        p += (unsigned) ((fake_cs - ssb_play_cs) * 1920) / 8192 * 8192;
    return p < ssb_added ? p : ssb_added;
}

/* (the titles' row, over V2: shown while there are titles on their track) */
#define TL_T (re_test_project() && re_project_track_overlays(re_test_project(), 3) > 0 ? 48 + 8 : 0)
#define TL_V2_MID (48 + 8 + TL_T + 32) /* (the middle of V2's row, down from the top) */
#define TL_V1_TOP (48 + 8 + TL_T + 64 + 8) /* (the ruler, the titles' and V2's rows, the gaps: down to V1) */
static int script(int *b, int mask);
int re_test_inspector_controls(void);
const unsigned char *pv_peaks(const char *file, int *n, int *done);
void app_edited(void);
void lg_start(void);
int lg_on(void);
void lg_said(void);
void lg_end(void);
void app_log(const char *fmt, ...);
#define LOG_CHOICE "<Choices$Write>.ReelEdit.Logging" /* (the RISC OS name, as a file here) */
static int choice_is(const char *want)
{
    char t[16] = "";
    FILE *f = fopen(LOG_CHOICE, "r");
    if (f) {
        if (!fgets(t, sizeof(t), f))
            t[0] = 0;
        fclose(f);
    }
    return !strncmp(t, want, strlen(want)) && t[strlen(want)] == '\n';
}

_kernel_oserror *_kernel_swi(int no, _kernel_swi_regs *in, _kernel_swi_regs *out)
{
    _kernel_swi_regs *r = out;
    if (in != out)
        *out = *in;
    no &= ~0x20000;
    if (no >= VO_BASE && no < VO_BASE + 9) {
        switch (no - VO_BASE) {
        case 0:
            ov_made++;
            ov_w = ((int *) r->r[0])[1];
            ov_h = ((int *) r->r[0])[2];
            for (int i = 0; i < 3; i++) {
                if (ov_buf[i])
                    munmap(ov_buf[i], 8 << 20);
                ov_buf[i] = mmap(NULL, 8 << 20, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_32BIT,
                                 -1, 0);
            }
            r->r[0] = 77; r->r[1] = 1; r->r[2] = 16; r->r[3] = 16; r->r[4] = 4096; r->r[5] = 4096;
            break;
        case 1: ov_destroyed++; ov_shown_bank = -1; break;
        case 2: ov_displays++; ov_shown_bank = (int) r->r[1]; break;
        case 5: S.ov_w = (int) r->r[1]; S.ov_h = (int) r->r[2]; break;         /* SetScale */
        case 7: S.ov_x = (int) r->r[1]; S.ov_y = (int) r->r[2]; break;         /* SetPosition */
        case 8: { /* RedrawWindow: given the picture's part of the rectangle only (it clears all it's given) */
            const int *rb = (const int *) r->r[1];
            ov_redraws++;
            if (rb[8] < W[0].box[1] + 2 * 64 || rb[7] < W[0].box[0] || rb[9] > W[0].box[2] || rb[10] > W[0].box[3])
                ov_redraws_outside++;
            break;
        }
        case 3: {
            int bank = (int) r->r[1], pitch = (ov_w + 31) & ~31;
            uint8_t *p = ov_buf[bank];
            ov_block[0] = (int) (intptr_t) p; ov_block[1] = pitch;
            ov_block[2] = (int) (intptr_t) (p + pitch * ov_h); ov_block[3] = pitch / 2;
            ov_block[4] = (int) (intptr_t) (p + pitch * ov_h * 5 / 4); ov_block[5] = pitch / 2;
            r->r[0] = (intptr_t) ov_block;
            break;
        }
        default: break;
        }
        return NULL;
    }
    switch (no) {
    case 0x06: /* OS_Byte: 176 the vsync counter (50 Hz), 121 a key down (Shift) */
        if (r->r[0] == 176)
            r->r[1] = (fake_cs / 2) & 0xFF;
        else if (r->r[0] == 121)
            r->r[1] = ((r->r[1] & 0x7F) == 0 ? shift_key : (r->r[1] & 0x7F) == 1 ? ctrl_key : 0) ? 0xFF : 0;
        else if (r->r[0] == 106) /* (the pointer's shape chosen) */
            pointer_shape = (int) r->r[1];
        break;
    case 0x07: /* OS_Word 21 0: a pointer shape defined (its number, 4 bytes wide, 16 high) */
        if (r->r[0] == 21 && ((unsigned char *) r->r[1])[0] == 0) {
            const unsigned char *pb = (const unsigned char *) r->r[1];
            CHECK(pb[1] == 2 && pb[2] == 4 && pb[3] == 16, "a pointer shape %d, %dx%d", pb[1], pb[2], pb[3]);
            pointers_defined++;
        }
        break;
    case 0x08: /* OS_File 18: a filetype set */
        if (r->r[0] == 18 && r->r[2] == 0xFB2) { /* (an export made: AVI's type, which players know) */
            exports_typed++;
            break;
        }
        if (r->r[0] == 18 && (r->r[2] == 0xFB1 || r->r[2] == 0x1AD || r->r[2] == 0xB60 || r->r[2] == 0xFF9 || r->r[2] == 0xFFF || r->r[2] == 0x695)) {
            other_type = (int) r->r[2]; /* (a sound exported, a frame or subtitles saved) */
            other_types++;
            snprintf(other_type_path, sizeof(other_type_path), "%s", (const char *) r->r[1]);
            break;
        }
        if (r->r[0] == 18) {
            filetypes_set++;
            CHECK(r->r[2] == 0xF80, "filetype &%X set, not &F80", (int) r->r[2]);
            snprintf(filetype_path, sizeof(filetype_path), "%s", (const char *) r->r[1]);
        }
        break;
    case 0x2E:
        if (!memcmp((const char *) ((int *) r->r[2] + 1), "thumbs", 6)) { /* (the Timeline's thumbnails: previews.c) */
            if ((r->r[0] & 0xFF) == 52)
                scr_sprite((const int *) r->r[2], (int) r->r[3], (int) r->r[4]);
            thumb_plots++;
            break;
        }
        plots++;
        plot_area = (int *) r->r[1];
        if ((r->r[0] & 0xFF) == 52)
            scr_sprite((const int *) r->r[2], (int) r->r[3], (int) r->r[4]);
        break;
    case 0x35: {
        static const int v[13] = {0, 0, 0, 0, 1, 1, 0, 0, 0, 5, 0, 1919, 1079};
        r->r[2] = r->r[1] < 13 ? v[r->r[1]] : 0;
        break;
    }
    case 0x39: {
        const char *n = (const char *) r->r[1];
        for (int i = 0; i < 9; i++)
            if (!strcmp(n, vo_names[i])) {
                r->r[0] = VO_BASE + i;
                return NULL;
            }
        if (!strcmp(n, "SharedSoundBuffer_OpenStream") || !strcmp(n, "StreamManager_AddBlock")) {
            r->r[0] = 1;
            return NULL;
        }
        return &err;
    }
    case 0x42: r->r[0] = fake_cs; break;
    case 0x45: /* OS_Plot */
        plots_tl++;
        if (abs((int) r->r[1]) > 32767 || abs((int) r->r[2]) > 32767)
            plots_wide++;
        scr_plot((int) r->r[0], (int) r->r[1], (int) r->r[2]);
        break;
    case 0x46: scr_vdu((const unsigned char *) r->r[0], (int) r->r[1]); break;        /* OS_WriteN */
    case 0x65: break;
    case 0x40743:                                  /* ColourTrans_SetGCOL */
        scr_colour((unsigned) r->r[0]);
        if ((unsigned) r->r[0] == 0x2080F000u)
            colours_seen |= 1;
        if ((unsigned) r->r[0] == 0xF0C89000u) /* (a V1 clip's waveform: timeline.c's WAVE_COLOUR) */
            colours_seen |= 2;
        if ((unsigned) r->r[0] == 0x40B04000u) /* (a rendered stretch: RENDERED_COLOUR) */
            colours_seen |= 4;
        if ((unsigned) r->r[0] == 0x00A0F000u) /* (a marker: MARKER_COLOUR) */
            colours_seen |= 8;
        if ((unsigned) r->r[0] == 0x00E0FF00u) /* (volume keys: VKEY_COLOUR) */
            colours_seen |= 16;
        break;
    case 0x55FC0: r->r[0] = 5; ssb_playing = 0; ssb_added = ssb_played = 0; break;
    case 0x55FC1: ssb_closes++; ssb_playing = 0; break;
    case 0x55FC9:
        if ((r->r[1] & 1) && !ssb_playing)
            ssb_play_cs = fake_cs;
        else if (!(r->r[1] & 1) && ssb_playing)
            ssb_played = ssb_heard();
        ssb_playing = r->r[1] & 1;
        break;
    case 0x55FCE: r->r[0] = 9; break;
    case 0x55FC5: case 0x57287: break;
    case 0x57282: {
        const int16_t *smp = (const int16_t *) r->r[1];
        for (int i = 0; i < (int) r->r[2] / 2; i++)
            if (abs(smp[i]) > ssb_level)
                ssb_level = abs(smp[i]);
        ssb_bytes += (unsigned) r->r[2];
        ssb_added += (unsigned) r->r[2];
        ssb_first_word = *(const uint32_t *) r->r[1];
        break;
    }
    case 0x57288: r->r[0] = ssb_added; r->r[1] = ssb_heard(); break;
    case 0x400C0: r->r[0] = 380; r->r[1] = TASK; break;
    case 0x400C1:                                                   /* CreateWindow */
        if (windows_made >= 9)
            fail_quit("more than nine windows made");
        scr_create_window(windows_made, (const void *) r->r[1]);
        r->r[0] = VIEWER + 0x100 * windows_made++;
        break;
    case 0x400C2: r->r[0] = BAR_ICON; break;
    case 0x400E9: break; /* Wimp_SpriteOp 24: the sprite is there */
    case 0x400DE: /* StartTask: an export's TaskWindow (the script plays its part) */
        if (!strncmp((const char *) r->r[0], "Filer_Run ", 10))
            guide_starts++; /* (the User Guide: counted apart from the TaskWindows) */
        else
            starts++;
        snprintf(start_cmd, sizeof(start_cmd), "%s", (const char *) r->r[0]);
        break;
    case 0x400C5: {                                                 /* OpenWindow */
        int *b = (int *) r->r[1];
        fwin *w = win(b[0]);
        if (!w)
            break;
        w->box[0] = b[1]; w->box[1] = b[2]; w->box[2] = b[3]; w->box[3] = b[4];
        w->scroll_x = b[5];
        w->behind = b[7];
        w->open = 1;
        w->redraw = 1;
        break;
    }
    case 0x400C6: {                                                 /* CloseWindow */
        fwin *w = win(*(int *) r->r[1]);
        if (w)
            w->open = 0;
        if (w == &W[0])
            plot_area = NULL; /* (its sprite goes) */
        break;
    }
    case 0x400C7: case 0x400E1: {
        int *b = (int *) r->r[1], ev;
        last_mask = (int) r->r[0];
        if (++polls > 40000)
            fail_quit("too many polls: the script is stuck");
        for (int i = 0; i < 9; i++)
            if (W[i].redraw && W[i].open && i != 4 && i != 5 && i != 6) { /* (the save box is drawn by the Wimp) */
                W[i].redraw = 0;
                b[0] = VIEWER + 0x100 * i;
                r->r[0] = 1;
                fake_cs++;
                return NULL;
            }
        /* (a Wimp_PollIdle 1.5 s or more ahead: the editor watching a proxy or a render, idle otherwise; the
           script sees it as idle) */
        int watch = no == 0x400E1 && !(last_mask & 1) && (int) (r->r[2] - fake_cs) >= 150;
        ev = script(b, watch ? last_mask | 1 : last_mask);
        if (ev == 9 || ev == 6)
            S.menu = NULL;
        if (ev == 0) {
            if ((last_mask & 1) && !watch)
                fail_quit("the script wanted a null event, but they're masked out");
            null_events++;
            if (no == 0x400E1) {
                idle_polls++;
                if ((int) (r->r[2] - fake_cs) > 0) {
                    slept += r->r[2] - fake_cs;
                    fake_cs = (unsigned) r->r[2];
                }
            }
        }
        fake_cs++;
        r->r[0] = ev;
        break;
    }
    case 0x400C8: case 0x400C9: { /* RedrawWindow, UpdateWindow */
        int *b = (int *) r->r[1];
        rect_block(b, no == 0x400C9);
        scr_begin((b[0] - VIEWER) / 0x100, no == 0x400C8, b[7], b[8], b[9], b[10]);
        r->r[0] = 1;
        break;
    }
    case 0x400CA: r->r[0] = 0; S.cur = -1; break;
    case 0x400CB: window_state((int *) r->r[1]); break;
    case 0x400CF: memcpy((int *) r->r[1], ptr, sizeof(ptr)); break; /* GetPointerInfo */
    case 0x400D0: drags++; memcpy(last_drag, (int *) r->r[1], sizeof(last_drag)); break; /* DragBox */
    case 0x400D1:                                                   /* ForceRedraw */
        if (r->r[1] != 0x4B534154 && win((int) r->r[0])) {
            win((int) r->r[0])->redraw = 1;
            if (r->r[0] == VIEWER) {
                fwin *w = &W[0];
                if (r->r[1] <= 0 && r->r[2] <= -(w->box[3] - w->box[1]) && r->r[3] >= w->box[2] - w->box[0] &&
                    r->r[4] >= 0)
                    whole_redraws++;
            }
        }
        break;
    case 0x400D4:                                                   /* CreateMenu */
        if (r->r[1] == SAVEB) {
            savebox_opens++;
            W[4].open = 1;
            W[4].box[0] = (int) r->r[2]; W[4].box[3] = (int) r->r[3]; /* (its top left) */
            W[4].box[2] = W[4].box[0] + S.w[3].vw; W[4].box[1] = W[4].box[3] - S.w[3].vh;
            S.menu = NULL;
        } else if (r->r[1] == -1) {
            W[4].open = 0;
            S.menu = NULL;
        } else {
            menus++;
            const MENU(64) *m = (const void *) r->r[1]; /* (its items: as this machine lays them out) */
            for (menu_count = 1; menu_count < 64 && !(m->item[menu_count - 1].flags & 0x80); menu_count++)
                ;
            scr_menu_open((const void *) r->r[1], (int) r->r[2], (int) r->r[3]);
        }
        break;
    case 0x400D7: {                                                 /* SetExtent */
        fwin *w = win((int) r->r[0]);
        int *b = (int *) r->r[1];
        if (w)
            w->extent_w = b[2] - b[0];
        break;
    }
    case 0x400FC: /* ResizeIcon */
        if (win((int) r->r[0]))
            scr_resize_icon(((int) r->r[0] - VIEWER) / 0x100, (int) r->r[1], (int) r->r[2], (int) r->r[3],
                            (int) r->r[4], (int) r->r[5]);
        break;
    case 0x400CD: /* SetIconState */
        if (win(((int *) r->r[1])[0]))
            scr_set_icon_state((((int *) r->r[1])[0] - VIEWER) / 0x100, ((int *) r->r[1])[1], ((int *) r->r[1])[2],
                               ((int *) r->r[1])[3]);
        break;
    case 0x400D2: case 0x400DC: break;
    case 0x400F9:                                                   /* Wimp_TextOp: 2 plots */
        scr_textop((int) r->r[0], r->r[1], r->r[2], (int) r->r[4], (int) r->r[5]);
        if ((r->r[0] & 0xFF) == 1) { /* the width: 16 OS units a character */
            size_t n = strlen((const char *) r->r[1]);
            r->r[0] = 16 * (intptr_t) (r->r[2] > 0 && (size_t) r->r[2] < n ? (size_t) r->r[2] : n);
            break;
        }
        if ((r->r[0] & 0xFF) == 2) {
            snprintf(last_text, sizeof(last_text), "%s", (const char *) r->r[1]);
            if (watch_text[0] && !strcmp(last_text, watch_text))
                watch_x = (int) r->r[4];
            if (!strncmp(last_text, "00:", 3) && strlen(last_text) == 11)
                tc_x = (int) r->r[4];
            if (strlen(all_text) + strlen(last_text) + 2 < sizeof(all_text)) {
                strcat(all_text, last_text);
                strcat(all_text, "|");
            }
        }
        break;
    case 0x400E0: {                                                 /* GetWindowOutline: a 40 title bar */
        int *b = (int *) r->r[1];
        fwin *w = win(b[0]);
        if (w) {
            b[1] = w->box[0]; b[2] = w->box[1] - (b[0] == TL ? 40 : 0); b[3] = w->box[2]; b[4] = w->box[3] + 40;
        }
        break;
    }
    case 0x400DD: closedown++; break;
    case 0x400DF:                                                   /* ReportError */
        if (r->r[5]) {
            questions++;
            r->r[1] = answer;
        } else {
            reports++;
            if (r->r[0])
                snprintf(last_report, sizeof(last_report), "%s", (const char *) r->r[0] + 4);
            r->r[1] = 1;
        }
        break;
    case 0x400D3: memset((int *) r->r[1], 0, 24); break;            /* GetCaretPosition */
    case 0x400E7: {                                                 /* SendMessage */
        int *b = (int *) r->r[1];
        if (r->r[0] == 19) {
            prequit_acks++;
            break;
        }
        if (r->r[0] == 8) {
            key_sent = b[6];
            break;
        }
        b[2] = ++ref_next;
        if (b[4] == 0x808C4)
            moritas_sent++;
        if (b[4] == 0x503)
            snprintf(help_text, sizeof(help_text), "%s", (char *) &b[5]);
        else if (b[4] == 4)
            acks++;
        else if (b[4] == 0x808C4)
            morites++;
        else if (b[4] == 1) {
            datasave_ref = b[2];
            snprintf(datasave_leaf, sizeof(datasave_leaf), "%s", (char *) &b[11]);
        } else if (b[4] == 3)
            dataloads_sent++;
        break;
    }
    default:
        printf("(fake: SWI &%X not handled)\n", no);
        break;
    }
    return NULL;
}

/* ---- what's on show ----------------------------------------------------------- */

static int sprite_middle(void)
{
    if (!plot_area)
        return -1;
    int *spr = plot_area + 4, w = spr[4] + 1;
    int ph = (W[0].box[3] - W[0].box[1] - 128) >> 1;
    uint8_t *px = (uint8_t *) spr + spr[8];
    return px[((size_t) (ph / 2) * w + w / 2) * 4];
}

static int overlay_middle(void)
{
    if (ov_shown_bank < 0)
        return -1;
    int pitch = (ov_w + 31) & ~31;
    return ov_buf[ov_shown_bank][(size_t) (ov_h / 2) * pitch + ov_w / 2];
}

/* A screenshot (SCREENS=dir): the desktop as the editor has drawn it */
static int shot_box(int i, int b[5])
{
    if (!W[i].open)
        return 0;
    b[0] = W[i].box[0]; b[1] = W[i].box[1]; b[2] = W[i].box[2]; b[3] = W[i].box[3]; b[4] = W[i].scroll_x;
    return 1;
}
static void shot(const char *name)
{
    static const int order[7] = {0, 1, 2, 3, 4, 5, 6};
    int pitch = (ov_w + 31) & ~31;
    snap(name, order, 7, shot_box, ov_shown_bank >= 0 ? ov_buf[ov_shown_bank] : NULL, ov_w, ov_h, pitch);
}

static int grey(int frame)
{
    return (int) ((2.0 * frame) * 255 / 219 + 0.5);
}

static const char *layout(void)
{
    static char s[256];
    re_project *p = re_test_project();
    s[0] = 0;
    for (int i = 0; p && i < re_project_items(p); i++) {
        re_item it;
        re_project_item(p, i, &it);
        snprintf(s + strlen(s), sizeof(s) - strlen(s), "%s%c%d", i ? " " : "", it.gap ? 'g' : it.mix ? 'm' : 'c',
                 it.length);
    }
    return s;
}

/* ---- the script ----------------------------------------------------------------- */

static void data_load(int *b, int w, int x, int type, const char *file)
{
    memset(b, 0, 256);
    b[1] = 0x999; b[2] = 55; b[3] = 0; b[4] = 3;
    b[5] = w; b[6] = w == -2 ? BAR_ICON : -1;
    b[7] = x; b[8] = 0;
    b[10] = type;
    snprintf((char *) &b[11], 200, "%.199s", file);
    b[0] = (44 + (int) strlen(file) + 1 + 3) & ~3;
}

/* a drop on V2's row of the Timeline, at a frame */
static void data_load_v2(int *b, int frame, int type, const char *file)
{
    data_load(b, TL, W[1].box[0] - W[1].scroll_x + 16 + (int) (frame * 4), type, file);
    b[8] = W[1].box[3] - TL_V2_MID;
}

/* A sprite file of two sprites, "first" and "second", 4x2 32-bit (new
   format, 90 dpi), the second white */
static void two_sprites(const char *file)
{
    FILE *f = fopen(file, "wb");
    uint32_t w[3 + 2 * (11 + 8)];
    int k = 0;
    w[k++] = 2;
    w[k++] = 16;
    w[k++] = 16 + 2 * (44 + 32);
    for (int s = 0; s < 2; s++) {
        w[k++] = 44 + 32;
        char name[12] = {0};
        strcpy(name, s ? "second" : "first");
        memcpy(&w[k], name, 12);
        k += 3;
        w[k++] = 3;  /* 4 words wide */
        w[k++] = 1;  /* 2 high */
        w[k++] = 0;
        w[k++] = 31;
        w[k++] = 44; /* the picture */
        w[k++] = 44; /* no mask */
        w[k++] = 6u << 27 | 90 << 14 | 90 << 1 | 1;
        for (int i = 0; i < 8; i++)
            w[k++] = s ? 0x00FFFFFF : 0x000000FF;
    }
    fwrite(w, 4, (size_t) k, f);
    fclose(f);
}

static int key_to(int *b, int w, int k)
{
    memset(b, 0, 28);
    b[0] = w;
    b[6] = k;
    return 8;
}
static int key(int *b, int k) { return key_to(b, VIEWER, k); }

static int click_icon(int *b, int icon)
{
    b[0] = W[0].box[0] + 10; b[1] = W[0].box[1] + 10; b[2] = 4; b[3] = VIEWER; b[4] = icon;
    return 6;
}

static double tl_scale = 4; /* the Timeline's OS units a frame, as it should be */

/* a click (Select: 0x400 for this window's button type) on the Timeline at a frame: the ruler (1), V1 (0),
   or V2 (2) */
#define TL_V1_H 160 /* (V1's row) */
#define TL_A_TOP(k) (TL_V1_TOP + TL_V1_H + 8 + (k) * (56 + 8)) /* (an audio track's row: below V1) */
static int click_audio(int *b, int frame, int k, int buttons)
{
    b[0] = W[1].box[0] - W[1].scroll_x + 16 + (int) (frame * tl_scale);
    b[1] = W[1].box[3] - TL_A_TOP(k) - 28;
    b[2] = buttons; b[3] = TL; b[4] = -1;
    return 6;
}
static int drop_audio(int *b, int frame, int k, const char *file)
{
    data_load(b, TL, W[1].box[0] - W[1].scroll_x + 16 + (int) (frame * tl_scale), 0xFB1, file);
    b[8] = W[1].box[3] - TL_A_TOP(k) - 28;
    return 17;
}
/* A click on the Inspector's control row (from 0), at x of its work area */
#define IN_W (W[2].open ? 600 + 8 : 0) /* (the Inspector beside the Viewer: the two centred over the Timeline) */
static int in_row(int *b, int row, int x, int buttons)
{
    b[0] = W[2].box[0] - W[2].scroll_x + x;
    b[1] = W[2].box[3] - 64 - row * 52 - 26;
    b[2] = buttons; b[3] = INSPW; b[4] = -1;
    return 6;
}

static int click_tl(int *b, int frame, int on_ruler, int buttons)
{
    b[0] = W[1].box[0] - W[1].scroll_x + 16 + (int) (frame * tl_scale);
    b[1] = on_ruler == 1   ? W[1].box[3] - 10
           : on_ruler == 2 ? W[1].box[3] - TL_V2_MID
           : on_ruler == 3 ? W[1].box[3] - (48 + 8 + 24) /* (the titles' row) */
                           : W[1].box[3] - TL_V1_TOP - 48;
    b[2] = buttons; b[3] = TL; b[4] = -1;
    return 6;
}

static void next(int p)
{
    phase = p;
    phase_cs = fake_cs;
}

static char saved_layout[256];
static int menus_mark;
static int sl_in, sl_len; /* (slip and slide) */
static int plots_mark, ovd_mark, ssb_mark, closes_mark, pos_mark, pos_min = 1000, mark, scroll_mark, rec, th, wr;

static int script(int *b, int mask)
{
    int nulls = !(mask & 1), pos = re_test_position();
    switch (phase) {
    case 0: /* a directory: refused */
        data_load(b, -2, 0, 0x1000, "/tmp");
        next(1);
        return 17;
    case 1: /* Select on the icon: the editor, empty */
        CHECK(reports == 1, "a directory dropped wasn't refused");
        /* ---- logging (on here: ReelEdit$Log): the icon bar menu's Logging turns it off, then on ---- */
        CHECK(lg_on(), "logging isn't on with ReelEdit$Log set");
        remove(LOG_CHOICE);
        menus_mark = menus;
        next(3000);
        b[0] = 100; b[1] = 20; b[2] = 2; b[3] = -2; b[4] = BAR_ICON; /* Menu on the icon */
        return 6;
    case 3000:
        CHECK(menus == menus_mark + 1, "Menu on the icon: %d menus", menus - menus_mark);
        next(3001);
        b[0] = 2; b[1] = -1; /* Logging */
        return 9;
    case 3001:
        CHECK(!lg_on() && choice_is("off"), "Logging: still on (%d), or the choice not kept", lg_on());
        app_log("not to be logged");
        next(3002);
        b[0] = 100; b[1] = 20; b[2] = 2; b[3] = -2; b[4] = BAR_ICON;
        return 6;
    case 3002:
        reports_mark = reports;
        next(3003);
        b[0] = 2; b[1] = -1; /* Logging again */
        return 9;
    case 3003: {
        CHECK(lg_on() && choice_is("on"), "Logging again: not on (%d), or the choice not kept", lg_on());
        /* (where it goes, said: ReelEdit$Log can send it elsewhere) */
        CHECK(reports == reports_mark + 1 && !strcmp(last_report, "Logging to editor_test.log"),
              "Logging again: %d reports, \"%s\"", reports - reports_mark, last_report);
        FILE *f = fopen("editor_test.log", "r");
        char t[300];
        int off = 0, on = 0, quiet = 1, header = 0;
        while (f && fgets(t, sizeof(t), f)) {
            off += strstr(t, "logging off") != NULL;
            on += strstr(t, "logging on") != NULL;
            header += strstr(t, "ReelEdit ") != NULL;
            if (strstr(t, "not to be logged"))
                quiet = 0;
        }
        if (f)
            fclose(f);
        CHECK(off == 1 && on == 1 && quiet && header == 2, "the log: off %d, on %d, quiet %d, headers %d (kept, added to)",
              off, on, quiet, header);
        /* ---- the icon bar menu's User guide: with no browser known, said so; with one, run by the Filer ---- */
        setenv("Alias$@RunType_FAF", "Run <Edit$Dir>.!Run %*0", 1); /* (HTML opened as text: no good) */
        mark = reports;
        menus_mark = guide_starts;
        next(3004);
        b[0] = 100; b[1] = 20; b[2] = 2; b[3] = -2; b[4] = BAR_ICON;
        return 6;
    }
    case 3004:
        next(3005);
        b[0] = 1; b[1] = -1; /* User guide */
        return 9;
    case 3005:
        CHECK(reports == mark + 1 && guide_starts == menus_mark, "User guide, no browser: %d reports, %d started",
              reports - mark, guide_starts - menus_mark);
        setenv("Alias$@RunType_FAF", "Run <NetSurf$Dir>.!Run %*0", 1);
        next(3006);
        b[0] = 100; b[1] = 20; b[2] = 2; b[3] = -2; b[4] = BAR_ICON;
        return 6;
    case 3006:
        next(3007);
        b[0] = 1; b[1] = -1; /* User guide */
        return 9;
    case 3007:
        CHECK(guide_starts == menus_mark + 1 && !strcmp(start_cmd, "Filer_Run <ReelEdit$Dir>.Guide.index/html"),
              "User guide: %d started, \"%s\"", guide_starts - menus_mark, start_cmd);
        next(2);
        b[0] = 100; b[1] = 20; b[2] = 4; b[3] = -2; b[4] = BAR_ICON;
        return 6;
    case 2:
        shot("01-empty");
        CHECK(W[0].open && W[1].open, "the editor's windows aren't open (%d, %d)", W[0].open, W[1].open);
        CHECK(re_test_project() && re_project_items(re_test_project()) == 0, "not an empty project");
        CHECK(!re_test_open(), "an engine with nothing to play");
        CHECK(!strcmp(re_test_title(), "<Untitled>"), "title \"%s\"", re_test_title());
        CHECK(!nulls, "null events with nothing to play");
        CHECK(W[1].box[3] + 40 == W[0].box[1] && abs((W[1].box[0] + W[1].box[2]) - (W[0].box[0] + W[0].box[2] + IN_W)) <= 2
                  && W[1].box[2] - W[1].box[0] > W[0].box[2] - W[0].box[0],
              "the Timeline isn't attached under the Viewer (%d,%d,%d,%d under %d,%d,%d,%d)", W[1].box[0], W[1].box[1],
              W[1].box[2], W[1].box[3], W[0].box[0], W[0].box[1], W[0].box[2], W[0].box[3]);
        next(60);
        /* the user drags the Timeline: the Viewer comes with it */
        b[0] = TL; b[1] = W[1].box[0] + 100; b[2] = W[1].box[1] - 50; b[3] = W[1].box[2] + 100; b[4] = W[1].box[3] - 50;
        b[5] = 0; b[6] = 0; b[7] = -1;
        mark = W[0].box[0];
        return 2;
    case 60:
        CHECK(W[0].box[0] == mark + 100 && W[1].box[3] + 40 == W[0].box[1]
                  && abs((W[1].box[0] + W[1].box[2]) - (W[0].box[0] + W[0].box[2] + IN_W)) <= 2,
              "dragging the Timeline didn't bring the Viewer (Viewer x %d, was %d)", W[0].box[0], mark);
        next(3);
        data_load(b, TL, W[1].box[0] + 100, 0xFFD, clip);
        return 17;
    case 3: /* the clip: in, its first frame drawn */
        CHECK(acks == 1, "the clip's DataLoad wasn't acknowledged (%d)", acks);
        if (plots > 0 && pos == 0) {
            CHECK(!strcmp(layout(), "c75"), "items %s", layout());
            CHECK(abs(sprite_middle() - grey(0)) <= 2, "frame 0 drawn as %d, not %d", sprite_middle(), grey(0));
            CHECK(ov_displays == 0, "the overlay was used while stopped");
            CHECK(!strcmp(re_test_title(), "<Untitled> *"), "title \"%s\"", re_test_title());
            next(4);
            return script(b, mask);
        }
        if (!nulls)
            fail_quit("no null events before the first picture");
        if (fake_cs - phase_cs > 200)
            fail_quit("no picture after 2 s");
        return 0;
    case 4: /* the Timeline drew it, with its name; stopped: no nulls */
        if (nulls) {
            if (fake_cs - phase_cs > 5)
                CHECK(0, "null events still asked for while stopped");
            return 0;
        }
        CHECK(plots_tl > 0 && strstr(all_text, "numbered") != NULL, "the Timeline didn't draw the clip (\"%s\")",
              all_text);
        CHECK(strstr(all_text, "0:00:00") != NULL, "no timecode beside the playhead (\"%s\")", all_text);
        plots_mark = plots;
        shot("02-first-clip");
        next(5);
        return key(b, 0x18D);
    case 5:
        if (plots > plots_mark && pos == 1 && (mask & 1)) {
            CHECK(abs(sprite_middle() - grey(1)) <= 2, "frame 1 drawn as %d, not %d", sprite_middle(), grey(1));
            next(6);
            ssb_mark = ssb_bytes;
            return click_icon(b, 3); /* Play */
        }
        if (fake_cs - phase_cs > 100)
            fail_quit("Right didn't draw frame 1");
        return nulls ? 0 : key(b, 0x18D);
    case 6: /* playing for 1 s */
        if (fake_cs - phase_cs >= 100) {
            CHECK(re_test_speed() == 1, "not playing (%g)", re_test_speed());
            CHECK(pos >= 24 && pos <= 28, "after 1 s at frame %d, not about 26", pos);
            CHECK(ov_made == 1 && ov_shown_bank >= 0, "the overlay isn't showing");
            CHECK(ov_displays >= 20, "%d pictures through the overlay in 1 s", ov_displays);
            CHECK(abs(overlay_middle() - (16 + 2 * pos)) <= 2, "the overlay shows luma %d at frame %d",
                  overlay_middle(), pos);
            CHECK(idle_polls >= 20, "Wimp_PollIdle used only %d times", idle_polls);
            CHECK(slept > 50, "asleep only %u cs of 100 while playing", slept);
            CHECK(ssb_bytes > (unsigned) ssb_mark && ssb_playing, "no sound given, or not playing");
            CHECK(ssb_level > 1000, "the sound given is silent (loudest %g)", ssb_level);
            meter_playing = re_test_meter_x(0);
            CHECK(meter_playing > re_test_meter_left() + 100 && re_test_meter_x(1) > re_test_meter_left() + 100,
                  "the meters show no sound while playing: %d, %d (from %d)", re_test_meter_x(0), re_test_meter_x(1),
                  re_test_meter_left());
            shot("03-playing");
            covered = 1;
            plots_mark = plots;
            next(7);
        }
        return nulls ? 0 : (fail_quit("stopped playing by itself"), 0);
    case 7: /* a window over the picture: drawn in the window */
        if (fake_cs - phase_cs >= 40) {
            CHECK(ov_shown_bank < 0, "the overlay still shows with a window over it");
            CHECK(plots > plots_mark + 5, "not drawn in the window while covered (%d)", plots - plots_mark);
            covered = 0;
            next(8);
        }
        return nulls ? 0 : (fail_quit("stopped playing by itself"), 0);
    case 8: /* uncovered: the overlay again */
        if (fake_cs - phase_cs >= 30) {
            CHECK(ov_shown_bank >= 0, "the overlay didn't come back");
            CHECK(ov_redraws > 0 && ov_redraws_outside == 0,
                  "VideoOverlay_RedrawWindow given the controls: %d of %d redraws", ov_redraws_outside, ov_redraws);
            double ahead = (ssb_bytes - ssb_mark) / (1920.0 * 4) - (pos - 1);
            CHECK(ahead > 5 && ahead < 14, "the sound is %.1f frames ahead of the picture, not about 10", ahead);
            next(5000);
            b[0] = VIEWER;
            window_state(b);
            b[2] += 200; /* (the bottom edge up while playing: the overlay's old place over the controls) */
            return 2;
        }
        return 0;
    case 5000: /* resized while the overlay shows: not left where it was */
        CHECK(ov_shown_bank < 0, "resized, the overlay still shows at its old place (%d,%d %dx%d)", S.ov_x, S.ov_y,
              S.ov_w, S.ov_h);
        next(5001);
        return 0;
    case 5001: /* and placed again by the next pictures: inside the picture, above the controls */
        if (fake_cs - phase_cs >= 30) {
            int pic_h = (W[0].box[3] - W[0].box[1]) - 2 * 64; /* (OS units: the window less two rows of controls) */
            CHECK(ov_shown_bank >= 0 && S.ov_y <= 0 && S.ov_y - (S.ov_h << 1) >= -pic_h
                      && (S.ov_w << 1) <= W[0].box[2] - W[0].box[0],
                  "resized, the overlay not placed again in the picture: %d,%d %dx%d in %d high (shown %d)", S.ov_x,
                  S.ov_y, S.ov_w, S.ov_h, pic_h, ov_shown_bank);
            closes_mark = ssb_closes;
            plots_mark = plots;
            next(9);
            return key(b, ' ');
        }
        return nulls ? 0 : (fail_quit("stopped playing by itself"), 0);
    case 9: /* stopped */
        if (nulls) {
            if (fake_cs - phase_cs > 20)
                fail_quit("still asking for null events after stopping");
            return 0;
        }
        CHECK(re_test_speed() == 0, "Space didn't stop it");
        CHECK(ov_shown_bank < 0, "the overlay shows while stopped");
        CHECK(plots > plots_mark && abs(sprite_middle() - grey(pos)) <= 2,
              "the stopped frame (%d) isn't drawn in the window (%d)", pos, sprite_middle());
        CHECK(ssb_closes > closes_mark && !ssb_playing, "the sound wasn't stopped and cleared");
        CHECK(re_test_meter_x(0) < meter_playing - 40, "the meters still up when stopped: %d (%d playing)",
              re_test_meter_x(0), meter_playing);
        next(10);
        return key(b, ' ');
    case 10:
        next(11);
        return key(b, 'L');
    case 11:
        CHECK(re_test_speed() == 2, "Space then L: speed %g, not 2", re_test_speed());
        next(12);
        return key(b, 'k');
    case 12:
        CHECK(re_test_speed() == 0, "K didn't stop it");
        if (nulls)
            return 0;
        pos_mark = pos;
        next(13);
        return key(b, 'j');
    case 13:
        CHECK(re_test_speed() == -1, "J: speed %g, not -1", re_test_speed());
        if (fake_cs - phase_cs >= 80) {
            CHECK(pos < pos_mark - 2, "J: from %d to %d, not backwards", pos_mark, pos);
            next(14);
            return key(b, 27); /* Escape */
        }
        return 0;
    case 14:
        CHECK(re_test_speed() == 0, "Escape didn't stop it");
        if (nulls)
            return 0;
        next(15);
        return key_to(b, TL, 0x1E); /* Home, the caret in the Timeline */
    case 15:
        if (nulls)
            return 0;
        CHECK(pos == 0, "Home: frame %d, not 0", pos);
        covered = 1;
        next(16);
        b[0] = 100; b[1] = 20; b[2] = 4; b[3] = -2; b[4] = BAR_ICON;
        return 6;
    case 16:
        CHECK(W[0].open && W[0].behind == -1, "Select on the icon didn't bring the Viewer to the front");
        covered = 0;
        if (nulls)
            return 0;
        next(17);
        return key(b, 0x18B); /* End */
    case 17:
        if (nulls)
            return 0;
        CHECK(pos == 74, "End: frame %d, not 74", pos);
        next(18);
        return key(b, ' ');
    case 18: /* from the start to the end, stopped there */
        if (pos >= 0 && pos < pos_min)
            pos_min = pos;
        if (nulls) {
            if (fake_cs - phase_cs > 500)
                fail_quit("didn't stop at the end");
            return 0;
        }
        CHECK(pos_min < 5, "Play at the end didn't start from the beginning (from %d)", pos_min);
        CHECK(pos == 74 && re_test_speed() == 0, "stopped at %d (speed %g), not 74", pos, re_test_speed());
        CHECK(ov_shown_bank < 0, "the overlay shows after the end");
        next(19);
        /* the second clip, dropped on the Timeline at frame 10: before the first */
        data_load(b, TL, W[1].box[0] - W[1].scroll_x + 16 + 10 * 4, 0xFFD, clip2);
        return 17;
    /* ---- editing ---- */
    case 19:
        if (nulls)
            return 0;
        CHECK(!strcmp(layout(), "c75 c75"), "after the second clip: %s", layout());
        CHECK(re_test_selected() == 0, "the new clip (dropped at frame 10) isn't first (%d)", re_test_selected());
        CHECK(pos == 0, "not at the new clip's start (%d)", pos);
        next(20);
        return click_tl(b, 30, 1, 0x400); /* the ruler at frame 30 */
    case 20:
        if (nulls)
            return 0;
        CHECK(pos == 30, "a click on the ruler at frame 30: at %d", pos);
        CHECK(abs(sprite_middle() - grey(30)) <= 2, "frame 30 drawn as %d", sprite_middle());
        next(61);
        return click_tl(b, 30, 1, 0x40); /* a drag on the ruler: the playhead follows the pointer */
    case 61:
        CHECK(drags == 1, "dragging on the ruler didn't start a drag");
        ptr[0] = W[1].box[0] - W[1].scroll_x + 16 + 60 * 4; ptr[1] = W[1].box[3] - 10;
        next(62);
        return script(b, mask);
    case 62:
        if (pos == 60 && !re_test_busy()) {
            CHECK(nulls, "no null events while dragging the playhead");
            next(63);
            return 7; /* the drag ends */
        }
        if (fake_cs - phase_cs > 100)
            fail_quit("the playhead didn't follow the pointer to frame 60");
        return nulls ? 0 : (fail_quit("null events masked while dragging the playhead"), 0);
    case 63:
        if (nulls)
            return 0;
        CHECK(pos == 60 && abs(sprite_middle() - grey(60)) <= 2, "after the drag: at %d, drawn as %d", pos,
              sprite_middle());
        next(64);
        return click_tl(b, 30, 1, 0x400); /* back to 30 */
    case 64:
        if (nulls)
            return 0;
        CHECK(pos == 30, "back to 30: %d", pos);
        next(21);
        return key_to(b, TL, 's');
    case 21:
        if (nulls)
            return 0;
        CHECK(!strcmp(layout(), "c30 c45 c75"), "S at 30: %s", layout());
        colours_seen = 0;
        next(22);
        return click_tl(b, 40, 0, 0x400); /* the second piece */
    case 22:
        CHECK(re_test_selected() == 1, "a click on the second piece selected %d", re_test_selected());
        CHECK(pos == 30, "a click on a clip moved the playhead (to %d)", pos);
        CHECK(colours_seen & 1, "the selected clip isn't drawn orange"); /* (the redraw came first) */
        shot("04-split-and-selected");
        shift_key = 0;
        next(23);
        return key_to(b, TL, 0x7F); /* Delete */
    case 23:
        if (nulls)
            return 0;
        CHECK(!strcmp(layout(), "c30 c75"), "Delete: %s", layout());
        CHECK(re_test_selected() == -1, "still selected after Delete");
        CHECK(pos == 30, "after Delete: at %d, not 30", pos);
        plots_mark = plots;
        next(70);
        return key_to(b, TL, 0x188); /* F8: undo */
    /* ---- undo, redo, cuts, trims, snapping, help, the wheel ---- */
    case 70:
        if (nulls)
            return 0;
        if (plots == plots_mark) { /* (the picture made again: the old sprite's gone) */
            if (fake_cs - phase_cs > 100)
                fail_quit("after undo, the Viewer isn't drawn");
            return 0;
        }
        CHECK(!strcmp(layout(), "c30 c45 c75") && pos == 30, "F8 (undo the Delete): %s, at %d", layout(), pos);
        CHECK(abs(sprite_middle() - grey(30)) <= 2, "after undo, frame 30 drawn as %d", sprite_middle());
        next(71);
        return key_to(b, TL, 0x189); /* F9: redo */
    case 71:
        if (nulls)
            return 0;
        CHECK(!strcmp(layout(), "c30 c75") && pos == 30, "F9 (redo the Delete): %s, at %d", layout(), pos);
        next(72);
        return key(b, 0x18F); /* Up: the cut before */
    case 72:
        if (nulls)
            return 0;
        CHECK(pos == 0, "Up from 30: at %d, not 0", pos);
        next(73);
        return key(b, 0x18E); /* Down */
    case 73:
        if (nulls)
            return 0;
        CHECK(pos == 30, "Down from 0: at %d, not 30", pos);
        next(74);
        return key(b, 0x18E);
    case 74:
        if (nulls)
            return 0;
        CHECK(pos == 104, "Down from 30: at %d, not the last frame (104)", pos);
        next(75);
        return click_tl(b, 40, 1, 0x400);
    case 75:
        if (nulls)
            return 0;
        CHECK(pos == 40, "the ruler at 40: %d", pos);
        next(76);
        return key_to(b, TL, 'q'); /* Q: the start trimmed to the playhead */
    case 76:
        if (nulls)
            return 0;
        CHECK(!strcmp(layout(), "c30 c65") && pos == 30, "Q at 40: %s, at %d", layout(), pos);
        next(77);
        return key_to(b, TL, 0x188);
    case 77:
        if (nulls)
            return 0;
        CHECK(!strcmp(layout(), "c30 c75"), "undo Q: %s", layout());
        next(78);
        return click_tl(b, 40, 1, 0x400);
    case 78:
        if (nulls)
            return 0;
        next(79);
        return key_to(b, TL, 'W'); /* W: the end trimmed to the playhead */
    case 79:
        if (nulls)
            return 0;
        CHECK(!strcmp(layout(), "c30 c10") && (pos == 39 || pos == 40), "W at 40: %s, at %d", layout(), pos);
        next(80);
        return key_to(b, TL, 0x188);
    case 80:
        if (nulls)
            return 0;
        CHECK(!strcmp(layout(), "c30 c75"), "undo W: %s", layout());
        CHECK(re_test_snap() == 1, "snapping not on to start with");
        next(81);
        return click_tl(b, 32, 1, 0x400); /* 8 OS units from the cut at 30 */
    case 81:
        if (nulls)
            return 0;
        CHECK(pos == 30, "snapping: the ruler at 32 gave %d, not the cut at 30", pos);
        next(82);
        return key_to(b, TL, 'n');
    case 82:
        CHECK(re_test_snap() == 0, "N didn't turn snapping off");
        next(83);
        return click_tl(b, 32, 1, 0x400);
    case 83:
        if (nulls)
            return 0;
        CHECK(pos == 32, "not snapping: the ruler at 32 gave %d", pos);
        next(84);
        return click_icon(b, 16); /* the Snap button */
    case 84:
        CHECK(re_test_snap() == 1, "the Snap button didn't turn snapping on");
        help_text[0] = 0;
        memset(b, 0, 256);
        b[0] = 40; b[1] = 0x555; b[2] = 55; b[4] = 0x502; b[8] = VIEWER; b[9] = 9; /* help on Split */
        next(85);
        return 17;
    case 85:
        CHECK(strstr(help_text, "split") != NULL, "help on Split: \"%s\"", help_text);
        help_text[0] = 0;
        b[8] = TL; b[9] = -1;
        b[5] = W[1].box[0] + 100; b[6] = W[1].box[3] - 10; /* (on the ruler) */
        b[0] = 40; b[1] = 0x555; b[2] = 56; b[4] = 0x502;
        next(86);
        return 17;
    case 86:
        CHECK(strstr(help_text, "The ruler") && strstr(help_text, "Ctrl-R renders") && strstr(help_text, "M adds a marker"), "help on the Timeline's ruler: \"%s\"", help_text);
        mark = W[1].extent_w;
        ctrl_key = 1;
        ptr[0] = W[1].box[0] + 100; ptr[1] = W[1].box[3] - 60; ptr[2] = 0; ptr[3] = TL; ptr[4] = -1;
        next(87);
        goto wheel_up;
    case 87:
        next(287);
        goto wheel_up;
    case 287: /* (three notches: the Timeline is the workspace's width, wider than a short project) */
        next(88);
        goto wheel_up;
    case 88:
        CHECK(W[1].extent_w > mark, "Ctrl+wheel didn't zoom in (extent %d, was %d)", W[1].extent_w, mark);
        ctrl_key = 0;
        /* a clip long at this zoom (slowed to 10%: ten times as long), its end far past 32767 OS units: drawn */
        CHECK(re_project_speed(re_test_project(), 1, 10) == 1 && re_project_speed(re_test_project(), 0, 10) == 1,
              "the clips not slowed to 10%%");
        tl_refresh();
        plots_wide = 0;
        next(5002);
        return 0;
    case 5002:
        if (W[1].redraw)
            return 1;
        CHECK(W[1].extent_w > 34000 && plots_wide == 0,
              "a long clip zoomed in: %d plots past 16 bits (the Timeline %d OS units wide)", plots_wide, W[1].extent_w);
        shot("49-long-clip");
        re_project_undo(re_test_project());
        re_project_undo(re_test_project());
        tl_refresh();
        next(5003);
        return 0;
    case 5003:
        if (W[1].redraw)
            return 1;
        scroll_mark = W[1].scroll_x;
        next(89);
        b[0] = TL; window_state(b);
        b[8] = 0; b[9] = -1; /* the wheel down: on in time */
        return 10;
    case 89:
        CHECK(W[1].scroll_x > scroll_mark, "the wheel didn't scroll the Timeline (%d, was %d)", W[1].scroll_x,
              scroll_mark);
        ctrl_key = 1;
        next(90);
        goto wheel_down;
    case 90:
        next(290);
        goto wheel_down;
    case 290:
        next(91);
        goto wheel_down;
    case 91:
        ctrl_key = 0;
        CHECK(W[1].extent_w == mark, "Ctrl+wheel didn't zoom out again (extent %d, was %d)", W[1].extent_w, mark);
        next(92);
        data_load(b, VIEWER, W[0].box[0] + 50, 0xBF8, clip3); /* raw MPEG-2: no length */
        return 17;
    /* ---- a clip that doesn't say how long it is: measured, then added ---- */
    case 92:
        CHECK(re_test_measuring() && !strcmp(layout(), "c30 c75"), "the .m2v: measuring %d, %s", re_test_measuring(),
              layout());
        next(93);
        data_load(b, VIEWER, W[0].box[0] + 50, 0xFFD, clip2); /* (dropped meanwhile: after it) */
        return 17;
    case 93:
        if (re_test_measuring()) {
            if (!nulls)
                fail_quit("no null events while measuring");
            if (fake_cs - phase_cs > 300)
                fail_quit("still measuring after 3 s");
            return 0;
        }
        if (nulls)
            return 0;
        CHECK(!strcmp(layout(), "c30 c75 c75 c75"), "the .m2v measured (75 frames) and the clip dropped meanwhile: %s",
              layout());
        {
            re_item i2, i3;
            re_project *pj = re_test_project();
            CHECK(!re_project_item(pj, 2, &i2) && !re_project_item(pj, 3, &i3) && strstr(i2.name, ".m2v") &&
                      strstr(i3.name, ".mp4"),
                  "the clip dropped while measuring didn't follow the .m2v");
        }
        next(94);
        return key(b, 0x188);
    case 94:
        if (nulls)
            return 0;
        next(95);
        return key(b, 0x188);
    case 95:
        if (nulls)
            return 0;
        CHECK(!strcmp(layout(), "c30 c75"), "the two undone: %s", layout());
        next(96);
        data_load(b, VIEWER, W[0].box[0] + 50, 0xBF8, clip3);
        return 17;
    case 96:
        CHECK(re_test_measuring(), "not measuring the .m2v again");
        next(97);
        return key(b, 27); /* Escape: measuring stopped */
    case 97:
        if (nulls && fake_cs - phase_cs < 20)
            return 0;
        CHECK(!re_test_measuring() && !strcmp(layout(), "c30 c75"), "Escape while measuring: %d, %s",
              re_test_measuring(), layout());
        whole_redraws = 0;
        next(98);
        b[0] = VIEWER; window_state(b);
        b[2] += 120; /* (the bottom edge up: smaller) */
        return 2;
    case 98:
        CHECK(whole_redraws == 1, "resized, the Viewer wasn't all drawn again (%d)", whole_redraws);
        whole_redraws = 0;
        next(99);
        b[0] = VIEWER; window_state(b);
        b[1] += 40; b[3] += 40; /* (moved, the same size) */
        return 2;
    case 99:
        CHECK(whole_redraws == 0, "moved, the Viewer was all drawn again");
        next(100);
        return click_tl(b, 104, 1, 0x400); /* (the playhead at the end: its line is at the edge to be dragged) */
    /* ---- dragging on the Timeline: trimming an edge, moving a clip ---- */
    case 100:
        if (nulls)
            return 0;
        mark = drags;
        CHECK(pos == 104, "the playhead not at the end (%d)", pos);
        next(101);
        /* a drag just past the second clip's end (105), where the playhead's
           line is too: trims the end, not the playhead */
        b[0] = W[1].box[0] - W[1].scroll_x + 16 + 105 * 4 + 6; b[1] = W[1].box[3] - TL_V1_TOP - 48; b[2] = 0x40;
        b[3] = TL; b[4] = -1;
        return 6;
    case 101:
        CHECK(drags == mark + 1, "a drag at a clip's edge didn't start a drag");
        ptr[0] = W[1].box[0] - W[1].scroll_x + 16 + 105 * 4 + 6 - 5 * 4; ptr[1] = W[1].box[3] - 100; /* (5 back; in two steps) */
        next(201);
        return script(b, mask);
    case 201:
        if (strcmp(layout(), "c30 c70")) {
            if (fake_cs - phase_cs > 100)
                fail_quit("dragging the end 5 frames back: not trimmed");
            return 0;
        }
        ptr[0] = W[1].box[0] - W[1].scroll_x + 16 + 105 * 4 + 6 - 10 * 4;
        next(102);
        return script(b, mask);
    case 102:
        if (!strcmp(layout(), "c30 c65") && pos == 94 && !re_test_busy() && plots > 0) {
            CHECK(nulls, "no null events while dragging an edge");
            CHECK(abs(sprite_middle() - grey(64)) <= 2, "the Viewer shows %d at the dragged end, not its last frame (%d)",
                  sprite_middle(), grey(64));
            shot("05-trimming-an-end");
            next(103);
            return 7; /* the drag ends */
        }
        if (fake_cs - phase_cs > 100)
            fail_quit("dragging the end 10 frames back: not trimmed (or not shown)");
        return nulls ? 0 : (fail_quit("null events masked while dragging an edge"), 0);
    case 103:
        if (nulls)
            return 0;
        CHECK(!strcmp(layout(), "c30 c65"), "after dragging the end: %s", layout());
        next(104);
        return key_to(b, TL, 0x188);
    case 104:
        if (nulls)
            return 0;
        CHECK(!strcmp(layout(), "c30 c75"), "one F8 for the whole drag: %s", layout());
        next(105);
        return click_tl(b, 30, 0, 0x40); /* the second clip's start: trim its start */
    case 105:
        ptr[0] = W[1].box[0] - W[1].scroll_x + 16 + 40 * 4;
        next(106);
        return script(b, mask);
    case 106:
        if (!strcmp(layout(), "c30 c65") && pos == 30 && !re_test_busy()) {
            CHECK(abs(sprite_middle() - grey(10)) <= 2, "the Viewer shows %d at the dragged start, not frame 10's %d",
                  sprite_middle(), grey(10));
            next(107);
            return 7;
        }
        if (fake_cs - phase_cs > 100)
            fail_quit("dragging the start 10 frames on: not trimmed (or not shown)");
        return 0;
    case 107:
        if (nulls)
            return 0;
        next(108);
        return key_to(b, TL, 0x188);
    case 108:
        if (nulls)
            return 0;
        CHECK(!strcmp(layout(), "c30 c75"), "undoing the start's trim: %s", layout());
        {
            re_item i0;
            re_project_item(re_test_project(), 0, &i0);
            snprintf(drag_name0, sizeof(drag_name0), "%s", i0.name);
        }
        next(109);
        return click_tl(b, 15, 0, 0x40); /* the first clip's middle: move it */
    case 109:
        ptr[0] = W[1].box[0] - W[1].scroll_x + 16 + 101 * 4; /* (nearest the end, 105) */
        next(110);
        return script(b, mask);
    case 110:
        if (fake_cs - phase_cs < 10)
            return 0;
        shot("06-moving-a-clip");
        next(111);
        return 7; /* dropped */
    case 111:
        if (nulls)
            return 0;
        {
            re_item i1;
            re_project_item(re_test_project(), 1, &i1);
            CHECK(!strcmp(layout(), "c75 c30") && !strcmp(i1.name, drag_name0) && re_test_selected() == 1,
                  "the first clip dragged to the end: %s, the second %s (sel %d)", layout(), i1.name,
                  re_test_selected());
            CHECK(pos == 75, "after the move, at %d, not its new start (75)", pos);
        }
        next(112);
        return key_to(b, TL, 0x188);
    case 112:
        if (nulls)
            return 0;
        CHECK(!strcmp(layout(), "c30 c75"), "undoing the move: %s", layout());
        next(113);
        return click_tl(b, 50, 1, 0x400);
    /* ---- the playhead moves only from the ruler: on the track, its line is passed over ---- */
    case 113:
        if (nulls)
            return 0;
        CHECK(pos == 50, "the ruler at 50: %d", pos);
        next(114);
        return click_tl(b, 150, 0, 0x400); /* empty track, past the end */
    case 114:
        if (nulls && fake_cs - phase_cs < 20)
            return 0;
        CHECK(pos == 50 && re_test_selected() == -1, "a click on empty track: at %d (not 50), selected %d", pos,
              re_test_selected());
        mark = drags;
        ptr[0] = W[1].box[0] - W[1].scroll_x + 16 + 50 * 4; ptr[1] = W[1].box[3] - 100;
        next(115);
        return click_tl(b, 50, 0, 0x40); /* a drag on the track, on the playhead's line: the clip */
    case 115:
        CHECK(drags == mark + 1 && re_test_selected() == 1, "a drag on a clip at the playhead: drags %d, selected %d",
              drags - mark, re_test_selected());
        next(116);
        return 7; /* dropped where it was */
    case 116:
        if (nulls && fake_cs - phase_cs < 20)
            return 0;
        CHECK(pos == 50 && !strcmp(layout(), "c30 c75"), "after a drag on a clip at the playhead: at %d, %s", pos,
              layout());
        next(117);
        return key_to(b, TL, 'd');
    /* ---- dissolves: D at the cut nearest the playhead; dragged from a cut's corner; a dissolve's end dragged;
       selected and deleted ---- */
    case 117:
        if (nulls)
            return 0;
        CHECK(!strcmp(layout(), "c30 m25 c50") && re_test_selected() == 1 && pos == 30,
              "D at 50: %s (from the first clip's spare frames, the length kept), selected %d, at %d", layout(),
              re_test_selected(), pos);
        shot("11-dissolve-by-key");
        next(118);
        return key_to(b, TL, 0x188);
    case 118:
        if (nulls)
            return 0;
        CHECK(!strcmp(layout(), "c30 c75"), "undoing D: %s", layout());
        mark = drags;
        /* (the cut's mark: the bottom of the track, at the cut) */
        b[0] = W[1].box[0] - W[1].scroll_x + 16 + 30 * 4 + 2; b[1] = W[1].box[3] - TL_V1_TOP - TL_V1_H + 10; b[2] = 0x40;
        b[3] = TL; b[4] = -1;
        ptr[0] = b[0] + 10 * 4; ptr[1] = b[1];
        next(119);
        return 6;
    case 119: /* (the pointer resting: the Viewer shows the dissolve's middle) */
        if (strcmp(layout(), "c20 m10 c65") || pos < 20 || pos >= 30) {
            if (fake_cs - phase_cs > 100)
                fail_quit("dragging from a cut's mark 10 frames: %s, drags %d, at %d (not in the dissolve)", layout(),
                          drags - mark, pos);
            return 0;
        }
        CHECK(re_test_selected() == 1, "dragging a dissolve: selected %d", re_test_selected());
        shot("12-dissolve-by-dragging");
        next(120);
        return 7; /* dropped */
    case 120:
        if (nulls)
            return 0;
        CHECK(!strcmp(layout(), "c20 m10 c65"), "after dragging a dissolve: %s", layout());
        mark = drags;
        b[0] = W[1].box[0] - W[1].scroll_x + 16 + 30 * 4 - 6; b[1] = W[1].box[3] - TL_V1_TOP - 48; b[2] = 0x40;
        b[3] = TL; b[4] = -1; /* (its end) */
        ptr[0] = b[0] + 5 * 4; ptr[1] = b[1];
        next(121);
        return 6;
    case 121:
        if (strcmp(layout(), "c15 m15 c60")) {
            if (fake_cs - phase_cs > 100)
                fail_quit("dragging a dissolve's end 5 frames: %s", layout());
            return 0;
        }
        next(122);
        return 7;
    case 122:
        if (nulls)
            return 0;
        next(123);
        return key_to(b, TL, 0x188);
    case 123:
        if (nulls)
            return 0;
        CHECK(!strcmp(layout(), "c20 m10 c65"), "one F8 for dragging a dissolve's end: %s", layout());
        next(124);
        return click_tl(b, 25, 0, 0x400);
    case 124:
        CHECK(re_test_selected() == 1, "a click on a dissolve selected %d", re_test_selected());
        next(125);
        return key_to(b, TL, 0x7F);
    case 125:
        if (nulls)
            return 0;
        CHECK(!strcmp(layout(), "c30 c75") && re_test_selected() == -1, "a dissolve deleted: %s", layout());
        next(126);
        return click_tl(b, 50, 1, 0x400); /* (the playhead back on the second clip, for Video information) */
    case 126:
        if (nulls)
            return 0;
        next(127);
        return click_tl(b, 60, 0, 0x400);
    /* ---- fades: Edit > Fade out on the selected clip; a fade handle dragged; one undo ---- */
    case 127:
        CHECK(re_test_selected() == 1, "fades: a click on the second clip selected %d", re_test_selected());
        next(128);
        b[0] = W[1].box[0] + 300; b[1] = W[1].box[3] - 100; b[2] = 2; b[3] = TL; b[4] = -1;
        return 6; /* Menu */
    case 128:
        next(129);
        b[0] = 1; b[1] = 11; b[2] = -1; /* Edit > Fade out */
        return 9;
    case 129: {
        if (nulls)
            return 0;
        re_item it;
        re_project_item(re_test_project(), 1, &it);
        CHECK(it.fade_out == 25 && it.fade_in == 0, "Edit > Fade out: fades %d, %d", it.fade_in, it.fade_out);
        shot("13-fade-out");
        next(140);
        menus_mark = menus;
        return click_tl(b, 15, 0, 2); /* Menu over the first clip: its context menu */
    }
    /* ---- the context menu: Fade in on the first clip; its box's edge dragged; one undo ---- */
    case 140:
        CHECK(menus == menus_mark + 1 && re_test_selected() == 0, "Menu over a clip: menus %d, selected %d",
              menus - menus_mark, re_test_selected());
        shot("15-clip-context-menu");
        next(141);
        b[0] = 0; b[1] = -1; /* Fade in */
        return 9;
    case 141: {
        if (nulls)
            return 0;
        re_item it;
        re_project_item(re_test_project(), 0, &it);
        CHECK(it.fade_in == 25, "the context menu's Fade in: %d", it.fade_in);
        mark = drags;
        /* its box's inner edge (frame 25), at the top of the track; dragged to frame 10 */
        b[0] = W[1].box[0] - W[1].scroll_x + 16 + 25 * 4 - 2; b[1] = W[1].box[3] - TL_V1_TOP - 10; b[2] = 0x40;
        b[3] = TL; b[4] = -1;
        ptr[0] = b[0] - 15 * 4; ptr[1] = b[1];
        next(130);
        return 6;
    }
    case 130: {
        re_item it;
        re_project_item(re_test_project(), 0, &it);
        if (it.fade_in != 10) {
            if (fake_cs - phase_cs > 100)
                fail_quit("dragging a fade's box's edge back 15 frames: fade %d (drags %d)", it.fade_in, drags - mark);
            return 0;
        }
        CHECK(!strcmp(layout(), "c30 c75"), "a fade dragged changed the clips: %s", layout());
        shot("14-fade-in-by-dragging");
        next(131);
        return 7;
    }
    case 131:
        if (nulls)
            return 0;
        next(132);
        return key_to(b, TL, 0x188);
    case 132: {
        if (nulls)
            return 0;
        re_item it, it1;
        re_project_item(re_test_project(), 0, &it);
        re_project_item(re_test_project(), 1, &it1);
        CHECK(it.fade_in == 25 && it1.fade_out == 25, "one F8 for a fade dragged: %d, %d", it.fade_in, it1.fade_out);
        next(142);
        return click_tl(b, 15, 0, 2);
    }
    case 142:
        next(143);
        b[0] = 0; b[1] = -1; /* Fade in again: taken away */
        return 9;
    case 143: {
        if (nulls)
            return 0;
        re_item it;
        re_project_item(re_test_project(), 0, &it);
        CHECK(it.fade_in == 0, "the context menu's Fade in again: %d (not taken away)", it.fade_in);
        next(230);
        return click_tl(b, 60, 0, 2); /* (the second clip: numbered-snd, faded out by Edit > Fade out) */
    }
    /* ---- the context menu's Sound, on the second clip: Mute; its sound's
       fade out taken away alone, then back; Mute again ---- */
    case 230:
        next(231);
        b[0] = 2; b[1] = 0; b[2] = -1; /* Sound > Mute */
        return 9;
    case 231: {
        if (nulls)
            return 0;
        re_item it;
        re_project_item(re_test_project(), 1, &it);
        CHECK(it.sound && it.muted, "Sound > Mute: sound %d, muted %d", it.sound, it.muted);
        shot("21-muted");
        next(232);
        return click_tl(b, 60, 0, 2);
    }
    case 232:
        next(233);
        b[0] = 2; b[1] = 2; b[2] = -1; /* Sound > Fade out: the sound's taken away */
        return 9;
    case 233: {
        if (nulls)
            return 0;
        re_item it;
        re_project_item(re_test_project(), 1, &it);
        CHECK(it.sound_fade_out == 0 && it.fade_out == 25, "Sound > Fade out: the sound's %d, the picture's %d",
              it.sound_fade_out, it.fade_out);
        next(234);
        return click_tl(b, 60, 0, 2);
    }
    case 234:
        next(235);
        b[0] = 2; b[1] = 2; b[2] = -1; /* Sound > Fade out: back */
        return 9;
    case 235: {
        if (nulls)
            return 0;
        re_item it;
        re_project_item(re_test_project(), 1, &it);
        CHECK(it.sound_fade_out == 25, "Sound > Fade out again: %d", it.sound_fade_out);
        next(236);
        return click_tl(b, 60, 0, 2);
    }
    case 236:
        next(237);
        b[0] = 2; b[1] = 0; b[2] = -1; /* Sound > Mute again: heard */
        return 9;
    case 237: {
        if (nulls)
            return 0;
        re_item it;
        re_project_item(re_test_project(), 1, &it);
        CHECK(!it.muted, "Sound > Mute again: muted %d", it.muted);
        shot("22-sound-fade");
        next(238);
        return click_tl(b, 60, 0, 2);
    }
    case 238:
        next(239);
        b[0] = 2; b[1] = 3; b[2] = 5; b[3] = -1; /* Sound > Volume > -6 dB */
        return 9;
    case 239: {
        if (nulls)
            return 0;
        re_item it;
        re_project_item(re_test_project(), 1, &it);
        CHECK(it.volume == -6, "Sound > Volume > -6 dB: %d", it.volume);
        next(5150);
        return click_tl(b, 60, 0, 2);
    }
    case 5150:
        next(5151);
        b[0] = 2; b[1] = 4; b[2] = -1; /* Sound > Detach the sound */
        return 9;
    case 5151: {
        if (nulls)
            return 0;
        re_item it;
        re_audio a;
        re_project_item(re_test_project(), 1, &it);
        CHECK(it.muted && re_project_audio_tracks(re_test_project()) == 1
                  && !re_project_audio(re_test_project(), 0, 0, &a) && a.start == it.start && a.volume == -6,
              "Sound > Detach the sound: muted %d, %d tracks, at %d (%d)", it.muted,
              re_project_audio_tracks(re_test_project()), a.start, it.start);
        next(5152);
        return key_to(b, TL, 0x188); /* F8 */
    }
    case 5152: {
        if (nulls)
            return 0;
        re_item it;
        re_project_item(re_test_project(), 1, &it);
        CHECK(!it.muted && re_project_audio_tracks(re_test_project()) == 0, "Detach: undone: muted %d, %d tracks",
              it.muted, re_project_audio_tracks(re_test_project()));
        /* ---- the Inspector: open with the editor; the second clip selected; Brightness
           clicked at its end; Saturation dragged to 0 (one undo); Look > Warm; Reset; Mute;
           Ctrl-I closes and opens it ---- */
        CHECK(W[2].open && W[2].box[0] >= W[0].box[2], "the Inspector: open %d, at %d (the Viewer's right %d)",
              W[2].open, W[2].box[0], W[0].box[2]);
        next(4000);
        return click_tl(b, it.start + 5, 0, 0x400);
    }
    case 4000: {
        if (nulls)
            return 0;
        CHECK(re_test_selected() == 1 && re_test_inspector_controls() >= 8, "the Inspector: sel %d, %d controls",
              re_test_selected(), re_test_inspector_controls());
        shot("36-inspector");
        next(4001);
        return in_row(b, 2, 480, 0x400); /* Brightness, past its right end: 100 */
    }
    case 4001: {
        if (nulls)
            return 0;
        re_colour c;
        re_project_colour(re_test_project(), 1, &c);
        CHECK(c.brightness == 100 && c.contrast == 100, "Inspector: Brightness clicked: %d", c.brightness);
        mark = drags;
        next(4002);
        return in_row(b, 4, 345, 0x40); /* Saturation: a drag from its middle */
    }
    case 4002:
        CHECK(drags == mark + 1, "Inspector: a drag on Saturation not started");
        ptr[0] = W[2].box[0] - W[2].scroll_x + 220 + 250 / 4; /* (a quarter along: 50%; then 0, in two steps) */
        ptr[1] = W[2].box[3] - 64 - 4 * 52 - 26;
        next(4013);
        return script(b, mask);
    case 4013: {
        re_colour c;
        re_project_colour(re_test_project(), 1, &c);
        if (c.saturation != 50) {
            if (fake_cs - phase_cs > 100)
                fail_quit("Inspector: Saturation dragged to half: not set while dragging");
            return nulls ? 0 : (fail_quit("Inspector: null events masked while dragging a slider"), 0);
        }
        ptr[0] = W[2].box[0] - W[2].scroll_x + 220 - 40; /* (past its left end: 0) */
        next(4003);
        return script(b, mask);
    }
    case 4003: {
        re_colour c;
        re_project_colour(re_test_project(), 1, &c);
        if (c.saturation != 0) {
            if (fake_cs - phase_cs > 100)
                fail_quit("Inspector: Saturation dragged to 0: not set while dragging");
            return nulls ? 0 : (fail_quit("Inspector: null events masked while dragging a slider"), 0);
        }
        next(4004);
        return 7; /* the drag ends */
    }
    case 4004:
        if (nulls)
            return 0;
        next(4005);
        return key_to(b, TL, 0x188); /* F8: the drag undone in one */
    case 4005: {
        if (nulls)
            return 0;
        re_colour c;
        re_project_colour(re_test_project(), 1, &c);
        CHECK(c.saturation == 100 && c.brightness == 100, "Inspector: one F8 for the drag: saturation %d, brightness %d",
              c.saturation, c.brightness);
        re_item it;
        re_project_item(re_test_project(), 1, &it);
        next(4012);
        return click_tl(b, it.start + 5, 0, 0x400); /* (undo cleared the selection: the clip again) */
    }
    case 4012:
        if (nulls)
            return 0;
        mark = menus;
        next(4006);
        return in_row(b, 1, 300, 0x400); /* Look: its menu */
    case 4006:
        CHECK(menus == mark + 1, "Inspector: Look gave no menu");
        next(4007);
        b[0] = 2; b[1] = -1; /* Warm */
        return 9;
    case 4007: {
        if (nulls)
            return 0;
        re_colour c, warm;
        re_project_colour(re_test_project(), 1, &c);
        re_colour_look(2, &warm);
        CHECK(!memcmp(&c, &warm, sizeof(c)), "Inspector: Look > Warm: warmth %d", c.warmth);
        mark = menus;
        next(4070);
        return in_row(b, 7, 300, 0x400); /* Effect: its menu */
    }
    case 4070:
        CHECK(menus == mark + 1 && menu_count == RE_EFFECTS, "Inspector: Effect gave no menu, or %d items",
              menu_count);
        next(4071);
        b[0] = 6; b[1] = -1; /* Vignette (fx.c's, past plus's) */
        return 9;
    case 4071: {
        if (nulls)
            return 0;
        CHECK(re_project_effect(re_test_project(), 1) == 6, "Inspector: Effect > Vignette: %d",
              re_project_effect(re_test_project(), 1));
        re_project_set_effect(re_test_project(), 1, 0); /* (as it was) */
        app_edited();
        next(4008);
        return in_row(b, 8, 300, 0x400); /* Reset the colour */
    }
    case 4008: {
        if (nulls)
            return 0;
        re_colour c;
        re_project_colour(re_test_project(), 1, &c);
        re_item it;
        re_project_item(re_test_project(), 1, &it);
        CHECK(re_colour_is_none(&c) && !it.coloured, "Inspector: Reset: brightness %d", c.brightness);
        FILE *f = fopen("bad-ed.cube", "w");
        if (f) {
            fputs("LUT_3D_SIZE 2\n0 0 0\n", f); /* (1 line of 8) */
            fclose(f);
        }
        if ((f = fopen("look-ed.cube", "w"))) { /* (inverted) */
            fputs("LUT_3D_SIZE 2\n", f);
            for (int k = 0; k < 8; k++)
                fprintf(f, "%d %d %d\n", !(k & 1), !(k & 2), !(k & 4));
            fclose(f);
        }
        reports_mark = reports;
        next(4130);
        data_load(b, INSPW, 0, 0xFFF, "bad-ed.cube"); /* a LUT that isn't whole, dropped on the Inspector */
        return 17;
    }
    /* ---- a colour LUT dropped on the Inspector: Strength, Take off ---- */
    case 4130: {
        if (nulls)
            return 0;
        char file[256];
        int st;
        re_project_lut(re_test_project(), 1, file, sizeof(file), &st);
        CHECK(reports == reports_mark + 1 && strstr(last_report, "can't be used") && !file[0],
              "a bad LUT dropped: %d reports, \"%s\"; \"%s\"", reports - reports_mark, last_report, file);
        next(4131);
        data_load(b, INSPW, 0, 0xFFF, "look-ed.cube");
        return 17;
    }
    case 4131: {
        if (nulls)
            return 0;
        char file[256];
        int st;
        re_project_lut(re_test_project(), 1, file, sizeof(file), &st);
        CHECK(!strcmp(file, "look-ed.cube") && st == 100 && re_test_selected() == 1 && re_test_inspector_value(10) == 100,
              "a LUT dropped on the Inspector: \"%s\" %d, sel %d", file, st, re_test_selected());
        shot("36b-lut");
        next(4132);
        return in_row(b, 10, 345, 0x400); /* Strength: half */
    }
    case 4132: {
        if (nulls)
            return 0;
        char file[256];
        int st;
        re_project_lut(re_test_project(), 1, file, sizeof(file), &st);
        CHECK(!strcmp(file, "look-ed.cube") && st == 50, "the LUT's Strength: %d", st);
        next(4133);
        return in_row(b, 11, 300, 0x400); /* Take off the LUT */
    }
    case 4133: {
        if (nulls)
            return 0;
        char file[256];
        int st;
        re_project_lut(re_test_project(), 1, file, sizeof(file), &st);
        CHECK(!file[0], "the LUT taken off: \"%s\"", file);
        next(4140);
        return in_row(b, 10, 300, 0x400); /* Colour keys: on */
    }
    /* ---- colour keys: on (one at the start, one at the playhead), Brightness to its end at the playhead, off ---- */
    case 4140: {
        if (nulls)
            return 0;
        re_ckey k[RE_CKEYS];
        int n = re_project_ckeys(re_test_project(), 1, k, RE_CKEYS);
        CHECK(n >= 1 && k[0].frame == 0, "Colour keys on: %d keys", n);
        mark = n;
        next(4141);
        return in_row(b, 2, 470, 0x400); /* Brightness: its end, at the playhead */
    }
    case 4141: {
        if (nulls)
            return 0;
        re_ckey k[RE_CKEYS];
        re_item it;
        re_project_item(re_test_project(), 1, &it);
        int n = re_project_ckeys(re_test_project(), 1, k, RE_CKEYS), f = re_test_position() - it.start, at = -1;
        for (int j = 0; j < n; j++)
            if (k[j].frame == (f < 0 ? 0 : f))
                at = j;
        CHECK(at >= 0 && k[at].c.brightness == 100 && (n == 1 || k[0].c.brightness == 0),
              "Brightness with colour keys: a key at the playhead (%d): %d keys, %d", f, n, at >= 0 ? k[at].c.brightness : -1);
        next(4142);
        return in_row(b, 10, 300, 0x400); /* Colour keys: off */
    }
    case 4142: {
        if (nulls)
            return 0;
        re_ckey k[1];
        CHECK(re_project_ckeys(re_test_project(), 1, k, 1) == 0, "Colour keys off: still there");
        re_project_undo(re_test_project()); /* (the colour as it was: three edits) */
        re_project_undo(re_test_project());
        re_project_undo(re_test_project());
        app_edited();
        re_item it;
        re_project_item(re_test_project(), 0, &it);
        next(4134);
        data_load(b, TL, W[1].box[0] - W[1].scroll_x + 16 + (int) ((it.start + 5) * tl_scale), 0xFFF, "look-ed.cube");
        b[8] = W[1].box[3] - TL_V1_TOP - 48; /* on the first clip (the second selected) */
        return 17;
    }
    case 4134: {
        if (nulls)
            return 0;
        char f0[256], f1[256];
        int st;
        re_project_lut(re_test_project(), 0, f0, sizeof(f0), &st);
        re_project_lut(re_test_project(), 1, f1, sizeof(f1), &st);
        CHECK(!strcmp(f0, "look-ed.cube") && !f1[0] && re_test_selected() == 0,
              "a LUT dropped on the Timeline's first clip: \"%s\", \"%s\", sel %d", f0, f1, re_test_selected());
        re_project_set_lut(re_test_project(), 0, NULL, 100); /* (as it was) */
        app_edited();
        remove("bad-ed.cube");
        remove("look-ed.cube");
        re_item it;
        re_project_item(re_test_project(), 1, &it);
        next(4135);
        return click_tl(b, it.start + 5, 0, 0x400); /* the second clip selected again */
    }
    case 4135: {
        if (nulls)
            return 0;
        re_item it;
        re_project_item(re_test_project(), 1, &it);
        mark = it.muted;
        next(4020);
        return in_row(b, 0, 300, 0x400); /* the Sound page (Colour, Sound, Motion) */
    }
    case 4020:
        if (nulls)
            return 0;
        next(4009);
        return in_row(b, 2, 300, 0x400); /* Mute */
    case 4009: {
        if (nulls)
            return 0;
        re_item it;
        re_project_item(re_test_project(), 1, &it);
        CHECK(it.muted == !mark, "Inspector: Mute: %d (was %d)", it.muted, mark);
        re_project_mute(re_test_project(), 1, mark); /* (back as it was) */
        app_edited();
        next(4014);
        return in_row(b, 3, 212, 0x400); /* Pan, at its left end */
    }
    case 4014: {
        if (nulls)
            return 0;
        re_sound_fx fx;
        re_project_sound_fx(re_test_project(), 1, &fx);
        CHECK(fx.pan == -100 && !fx.rumble, "Inspector: Pan to the left: %d", fx.pan);
        next(4015);
        return in_row(b, 4, 300, 0x400); /* Rumble: cut */
    }
    case 4015: {
        if (nulls)
            return 0;
        re_sound_fx fx;
        re_project_sound_fx(re_test_project(), 1, &fx);
        CHECK(fx.rumble && !fx.voice && !fx.gate && fx.pan == -100, "Inspector: Rumble cut: %d", fx.rumble);
        re_item it;
        re_project_item(re_test_project(), 1, &it);
        mark = it.volume;
        mark2_reports = reports;
        next(4016);
        return in_row(b, 7, 300, 0x400); /* Normalise */
    }
    case 4016: {
        if (nulls)
            return 0;
        re_item it;
        re_project_item(re_test_project(), 1, &it);
        CHECK(reports == mark2_reports + 1 || it.volume != mark,
              "Inspector: Normalise: neither a level (%d, was %d) nor a word why", it.volume, mark);
        re_sound_fx none;
        re_sound_fx_none(&none);
        re_project_set_sound_fx(re_test_project(), 1, &none); /* (back as it was) */
        re_project_volume(re_test_project(), 1, mark);
        app_edited();
        re_project_item(re_test_project(), 1, &it);
        next(4106);
        return click_tl(b, it.start + 10, 1, 0x400); /* (the playhead into the clip) */
    }
    case 4106:
        if (nulls)
            return 0;
        next(4100);
        return in_row(b, 8, 300, 0x400); /* Volume keys: on */
    /* ---- volume keyframes in the Inspector: on (two keys, at its start and the playhead); the Volume
       slider sets the key at the playhead; drawn over the waveform; Next key; Delete; off ---- */
    case 4100: {
        if (nulls)
            return 0;
        re_vkey k[4];
        re_item it;
        re_project_item(re_test_project(), 1, &it);
        int n = re_project_vkeys(re_test_project(), RE_SOUND_CLIP, 0, 1, k, 4), f = re_test_position() - it.start;
        CHECK(n == 2 && k[0].frame == 0 && k[1].frame == f, "Inspector: Volume keys on: %d keys (the playhead %d in)", n, f);
        mark = f;
        next(4101);
        return in_row(b, 1, 212, 0x400); /* Volume, at its left end: -36 dB, a key at the playhead */
    }
    case 4101: {
        if (nulls)
            return 0;
        re_item it;
        re_project_item(re_test_project(), 1, &it);
        int lv = re_project_vkey_level(re_test_project(), RE_SOUND_CLIP, 0, 1, mark);
        CHECK(lv == -36 && re_test_inspector_value(1) == -36 && re_project_vkey_level(re_test_project(), RE_SOUND_CLIP, 0, 1, 0) == it.volume,
              "Inspector: Volume with keys: the key here %d dB, at its start %d", lv,
              re_project_vkey_level(re_test_project(), RE_SOUND_CLIP, 0, 1, 0));
        all_text[0] = 0;
        colours_seen = 0;
        next(4102);
        b[0] = TL;
        return 1;
    }
    case 4102:
        CHECK(colours_seen & 16, "the volume keys not drawn over the waveform");
        shot("40-volume-keys");
        next(4103);
        return in_row(b, 9, 300, 0x400); /* Go to the next volume key (from the last: the first) */
    case 4103: {
        if (nulls)
            return 0;
        re_item it;
        re_project_item(re_test_project(), 1, &it);
        CHECK(re_test_position() == it.start && re_test_inspector_value(1) == it.volume,
              "Inspector: Next volume key: at %d, not %d; the Volume %d", re_test_position(), it.start,
              re_test_inspector_value(1));
        next(4104);
        return in_row(b, 10, 300, 0x400); /* Delete the volume key here */
    }
    case 4104: {
        if (nulls)
            return 0;
        re_vkey k[4];
        int n = re_project_vkeys(re_test_project(), RE_SOUND_CLIP, 0, 1, k, 4);
        CHECK(n == 1 && k[0].frame == mark, "Inspector: the key deleted: %d left", n);
        next(4105);
        return in_row(b, 8, 300, 0x400); /* Volume keys: off */
    }
    case 4105: {
        if (nulls)
            return 0;
        re_vkey k[4];
        int n = re_project_vkeys(re_test_project(), RE_SOUND_CLIP, 0, 1, k, 4);
        CHECK(n == 0, "Inspector: Volume keys off: %d left (%d at %d)", n, n ? k[0].frame : -1, n ? k[0].db : 0);
        next(4010);
        return key_to(b, TL, 9); /* Ctrl-I: closed */
    }
    case 4010:
        CHECK(!W[2].open, "Ctrl-I didn't close the Inspector");
        next(4011);
        return key_to(b, TL, 9); /* and open */
    case 4011:
        CHECK(W[2].open, "Ctrl-I didn't open the Inspector again");
        {
            int k = 0, i = 0; /* (a sound on an audio track too: normalised with the clips) */
            re_project_audio_add(re_test_project(), "tone880.wav", 0, 0, &k, &i);
            app_edited();
        }
        next(4017);
        b[0] = W[0].box[0] + 200; b[1] = W[0].box[3] - 100; b[2] = 2; b[3] = VIEWER; b[4] = -1; /* Menu */
        return 6;
    case 4017: {
        int n = 0, done = 0;
        pv_peaks(re_project_audio_file(re_test_project(), 0, 0), &n, &done);
        if (!done) { /* (its waveform made first: on null events) */
            if (fake_cs - phase_cs > 3000)
                fail_quit("the sound's waveform never made");
            return 0;
        }
        next(4018);
        b[0] = 1; b[1] = 21; b[2] = -1; /* Edit > Normalise all the sound */
        return 9;
    }
    case 4018: {
        if (nulls)
            return 0;
        re_item it;
        re_project_item(re_test_project(), 1, &it);
        re_audio a;
        re_project_audio(re_test_project(), 0, 0, &a);
        CHECK(it.volume == 12 && a.volume != 0, "Edit > Normalise all the sound: the clip at %+d dB, the sound %+d dB",
              it.volume, a.volume);
        next(4019);
        return key_to(b, TL, 0x188); /* F8: all of it undone in one */
    }
    case 4019: {
        if (nulls)
            return 0;
        re_item it;
        re_project_item(re_test_project(), 1, &it);
        re_audio a;
        re_project_audio(re_test_project(), 0, 0, &a);
        CHECK(it.volume == -6 && a.volume == 0, "Normalise all undone in one: the clip %+d dB, the sound %+d dB",
              it.volume, a.volume);
        re_project_audio_remove(re_test_project(), 0, 0); /* (as it was) */
        app_edited();
        next(4030);
        re_project_item(re_test_project(), 1, &it);
        return click_tl(b, it.start + 5, 0, 0x400);
    }
    /* ---- the Motion page: Zoom in from its menu, How far to its end; F freezes the frame at the playhead; Edit >
       Colour clip, its Fill from the Inspector's menu ---- */
    case 4030:
        if (nulls)
            return 0;
        next(4031);
        return in_row(b, 0, 500, 0x400); /* the Motion page */
    case 4031:
        if (nulls)
            return 0;
        mark = menus;
        next(4032);
        return in_row(b, 1, 300, 0x400); /* Motion: its menu */
    case 4032:
        CHECK(menus == mark + 1, "Inspector: Motion gave no menu");
        next(4033);
        b[0] = 1; b[1] = -1; /* Zoom in */
        return 9;
    case 4033: {
        if (nulls)
            return 0;
        re_motion m;
        re_project_motion(re_test_project(), 1, &m);
        CHECK(m.kind == 1 && m.amount == RE_MOTION_AMOUNT, "Inspector: Motion > Zoom in: %d, %d", m.kind, m.amount);
        shot("37-motion");
        next(4034);
        return in_row(b, 2, 480, 0x400); /* How far: its end */
    }
    case 4034: {
        if (nulls)
            return 0;
        re_motion m;
        re_project_motion(re_test_project(), 1, &m);
        CHECK(m.kind == 1 && m.amount == 100, "Inspector: How far to its end: %d", m.amount);
        re_motion_none(&m);
        re_project_set_motion(re_test_project(), 1, &m); /* (as it was) */
        app_edited();
        next(4120);
        return in_row(b, 5, 300, 0x400); /* Turn a quarter clockwise */
    }
    /* ---- crop and turn on the Motion page: a quarter turn, Turn at its left end (-180: half round),
       Crop left at its end, Reset ---- */
    case 4120: {
        if (nulls)
            return 0;
        re_framing f;
        re_project_framing(re_test_project(), 1, &f);
        CHECK(f.rotate == 90 && !f.left, "Inspector: Turn a quarter: %d", f.rotate);
        next(4121);
        return in_row(b, 5, 300, 0x400); /* again: half round */
    }
    case 4121: {
        if (nulls)
            return 0;
        re_framing f;
        re_project_framing(re_test_project(), 1, &f);
        CHECK(f.rotate == 180 && re_test_inspector_value(4) == 180, "Inspector: Turn a quarter again: %d (%d shown)",
              f.rotate, re_test_inspector_value(4));
        next(4122);
        return in_row(b, 4, 212, 0x400); /* Turn: its left end, -180 (half round) */
    }
    case 4122: {
        if (nulls)
            return 0;
        re_framing f;
        re_project_framing(re_test_project(), 1, &f);
        CHECK(f.rotate == 180, "Inspector: Turn at its left end: %d", f.rotate);
        next(4123);
        return in_row(b, 6, 480, 0x400); /* Crop left: its end */
    }
    case 4123: {
        if (nulls)
            return 0;
        re_framing f;
        re_project_framing(re_test_project(), 1, &f);
        CHECK(f.left == RE_CROP_MAX && f.rotate == 180 && re_test_inspector_value(6) == RE_CROP_MAX,
              "Inspector: Crop left to its end: %d", f.left);
        shot("37b-crop");
        next(4124);
        return in_row(b, 10, 300, 0x400); /* Reset the crop and turn */
    }
    case 4124: {
        if (nulls)
            return 0;
        re_framing f;
        re_project_framing(re_test_project(), 1, &f);
        CHECK(re_framing_none(&f), "Inspector: crop and turn reset: %d %d", f.left, f.rotate);
        next(4035);
        return click_tl(b, 40, 1, 0x400); /* the playhead to 40, in the second clip */
    }
    case 4035:
        if (nulls)
            return 0;
        CHECK(pos == 40 && !strcmp(layout(), "c30 c75"), "before freezing: at %d, %s", pos, layout());
        next(4036);
        return key_to(b, TL, 'F');
    case 4036: {
        if (nulls)
            return 0;
        re_item it;
        re_project_item(re_test_project(), 2, &it);
        CHECK(!strcmp(layout(), "c30 c10 c50 c65") && it.held && it.held_frame == 10 && re_test_selected() == 2,
              "F: frozen: %s, held %d at %d, sel %d", layout(), it.held, it.held_frame, re_test_selected());
        shot("38-freeze");
        next(4037);
        return key_to(b, TL, 0x188); /* F8 */
    }
    case 4037:
        if (nulls)
            return 0;
        CHECK(!strcmp(layout(), "c30 c75"), "the freeze undone: %s", layout());
        next(4043);
        b[0] = W[0].box[0] + 200; b[1] = W[0].box[3] - 100; b[2] = 2; b[3] = VIEWER; b[4] = -1; /* Menu */
        return 6;
    case 4043:
        next(4038);
        b[0] = 1; b[1] = 19; b[2] = -1; /* Edit > Colour clip at the playhead */
        return 9;
    case 4038: {
        if (nulls)
            return 0;
        re_item it;
        re_project_item(re_test_project(), 2, &it);
        CHECK(!strcmp(layout(), "c30 c10 c50 c65") && it.fill == 0 && re_test_selected() == 2,
              "Edit > Colour clip: %s, colour %d, sel %d", layout(), it.fill, re_test_selected());
        mark = menus;
        next(4039);
        return in_row(b, 1, 300, 0x400); /* Fill: its menu (the Colour page) */
    }
    case 4039:
        CHECK(menus == mark + 1, "Inspector: Fill gave no menu");
        next(4040);
        b[0] = 7; b[1] = -1; /* Blue */
        return 9;
    case 4040: {
        if (nulls)
            return 0;
        re_item it;
        re_project_item(re_test_project(), 2, &it);
        CHECK(it.fill == 0x2050C0 && !strcmp(it.name, "Blue"), "Inspector: Fill > Blue: %06x (%s)", it.fill, it.name);
        shot("39-colour-clip");
        next(4041);
        return key_to(b, TL, 0x188);
    }
    case 4041:
        if (nulls)
            return 0;
        next(4042);
        return key_to(b, TL, 0x188);
    case 4042:
        if (nulls)
            return 0;
        CHECK(!strcmp(layout(), "c30 c75"), "the colour clip undone: %s", layout());
        next(4060);
        return key_to(b, TL, 0x1A); /* ^Z: nothing selected, the project's page */
    /* ---- the project's Loudness; Edit > Countdown at the playhead ---- */
    case 4060:
        if (nulls)
            return 0;
        mark = menus;
        next(4061);
        return in_row(b, 1, 300, 0x400); /* Loudness: its menu */
    case 4061:
        CHECK(menus == mark + 1 && re_test_selected() < 0, "Inspector: Loudness gave no menu");
        next(4062);
        b[0] = 1; b[1] = -1; /* for the web */
        return 9;
    case 4062:
        if (nulls)
            return 0;
        CHECK(re_project_loudness(re_test_project()) == RE_LOUDNESS_WEB, "Inspector: Loudness for the web: %d",
              re_project_loudness(re_test_project()));
        shot("41-loudness");
        next(4063);
        return key_to(b, TL, 0x188); /* F8 */
    case 4063:
        if (nulls)
            return 0;
        CHECK(re_project_loudness(re_test_project()) == 0, "the loudness undone");
        next(4064);
        b[0] = W[0].box[0] + 200; b[1] = W[0].box[3] - 100; b[2] = 2; b[3] = VIEWER; b[4] = -1; /* Menu */
        return 6;
    case 4064:
        next(4065);
        b[0] = 1; b[1] = 20; b[2] = -1; /* Edit > Countdown at the playhead */
        return 9;
    case 4065: {
        if (nulls)
            return 0;
        re_item it;
        re_project_item(re_test_project(), 2, &it);
        CHECK(!strcmp(layout(), "c30 c10 c125 c65") && it.countdown && re_test_selected() == 2,
              "Edit > Countdown: %s, countdown %d, sel %d", layout(), it.countdown, re_test_selected());
        next(4066);
        return key_to(b, TL, 0x188);
    }
    case 4066:
        if (nulls)
            return 0;
        CHECK(!strcmp(layout(), "c30 c75"), "the countdown undone: %s", layout());
        next(144);
        return click_tl(b, 15, 0, 2);
    case 144:
        next(145);
        b[0] = 5; b[1] = -1; /* Dissolve into the clip after */
        return 9;
    case 145:
        if (nulls)
            return 0;
        CHECK(!strcmp(layout(), "c30 m25 c50") && re_test_selected() == 1, "the context menu's dissolve: %s, sel %d",
              layout(), re_test_selected());
        mark = menus;
        next(4050);
        return in_row(b, 0, 300, 0x400); /* the Inspector: Transition, its menu */
    /* ---- a dissolve in the Inspector: Transition > Circle, Softness to its end, Direction ---- */
    case 4050:
        CHECK(menus == mark + 1, "Inspector: Transition gave no menu");
        next(4051);
        b[0] = 5; b[1] = -1; /* Circle */
        return 9;
    case 4051: {
        if (nulls)
            return 0;
        re_wipe w;
        re_project_wipe(re_test_project(), 1, &w);
        CHECK(w.kind == 5 && !w.softness && !w.reverse, "Inspector: Transition > Circle: %d", w.kind);
        next(4052);
        return in_row(b, 1, 480, 0x400); /* Softness: its end */
    }
    case 4052: {
        if (nulls)
            return 0;
        re_wipe w;
        re_project_wipe(re_test_project(), 1, &w);
        CHECK(w.kind == 5 && w.softness == 100, "Inspector: Softness to its end: %d", w.softness);
        next(4053);
        return in_row(b, 2, 300, 0x400); /* Direction */
    }
    case 4053: {
        if (nulls)
            return 0;
        re_wipe w;
        re_project_wipe(re_test_project(), 1, &w);
        CHECK(w.kind == 5 && w.reverse, "Inspector: Direction: %d", w.reverse);
        shot("40-wipe");
        mark = menus;
        next(4054);
        return in_row(b, 0, 300, 0x400); /* Transition again */
    }
    case 4054:
        CHECK(menus == mark + 1, "Inspector: Transition gave no menu the second time");
        next(4055);
        b[0] = RE_WIPE_PUSH; b[1] = -1; /* Push */
        return 9;
    case 4055: {
        if (nulls)
            return 0;
        re_wipe w;
        re_item m;
        re_project_wipe(re_test_project(), 1, &w);
        re_project_item(re_test_project(), 1, &m);
        CHECK(w.kind == RE_WIPE_PUSH && !strcmp(m.name, "Push"), "Inspector: Transition > Push: %d, \"%s\"", w.kind,
              m.name);
        next(146);
        return click_tl(b, 40, 0, 2); /* Menu over the dissolve */
    }
    case 146:
        next(147);
        b[0] = 0; b[1] = -1; /* Delete */
        return 9;
    case 147:
        if (nulls)
            return 0;
        CHECK(!strcmp(layout(), "c30 c75"), "the dissolve's context menu: Delete: %s", layout());
        next(148);
        return click_tl(b, 60, 0, 2);
    case 148:
        next(149);
        b[0] = 0; b[1] = -1; /* Fade in on the second clip, where it meets the first */
        return 9;
    case 149:
        if (nulls)
            return 0;
        next(134);
        return click_tl(b, 50, 1, 0x400);
    /* the second clip's fade (where it meets the first) dragged a frame at a time: the box follows each step,
       the Viewer's picture only once the pointer rests */
    case 134: {
        if (nulls)
            return 0;
        re_item it;
        re_project_item(re_test_project(), 1, &it);
        CHECK(pos == 50 && it.fade_in == 25, "the second clip's fade in: %d, at %d", it.fade_in, pos);
        mark = drags;
        b[0] = W[1].box[0] - W[1].scroll_x + 16 + (30 + 25) * 4 - 2; b[1] = W[1].box[3] - TL_V1_TOP - 10; b[2] = 0x40;
        b[3] = TL; b[4] = -1;
        ptr[0] = b[0]; ptr[1] = b[1];
        scroll_mark = 0;
        next(135);
        return 6;
    }
    case 135: {
        re_item it;
        re_project_item(re_test_project(), 1, &it);
        if (scroll_mark > 0)
            CHECK(it.fade_in <= 25 - scroll_mark + 1 && pos == 50,
                  "a fade dragged a frame a step: step %d, fade %d, at %d (the picture made while moving)", scroll_mark,
                  it.fade_in, pos);
        if (scroll_mark < 8) {
            scroll_mark++;
            ptr[0] -= 4; /* (a frame back) */
            if (!nulls)
                fail_quit("no null events while dragging a fade");
            return 0;
        }
        CHECK(drags == mark + 1 && it.fade_in <= 18, "the second clip's fade at the cut, dragged: fade %d", it.fade_in);
        next(136);
        return 0;
    }
    case 136: { /* (resting: the fade's middle shown) */
        re_item it;
        re_project_item(re_test_project(), 1, &it);
        if (pos == 50) {
            if (fake_cs - phase_cs > 100)
                fail_quit("the pointer rested, but the Viewer didn't show the fade (at %d)", pos);
            return 0;
        }
        CHECK(pos >= 30 && pos < 30 + it.fade_in, "rested: at %d, not in the fade (30, %d frames)", pos, it.fade_in);
        next(137);
        return 7;
    }
    case 137:
        if (nulls)
            return 0;
        next(138);
        return key_to(b, TL, 0x188);
    case 138: {
        if (nulls)
            return 0;
        re_item it;
        re_project_item(re_test_project(), 1, &it);
        CHECK(it.fade_in == 25 && it.fade_out == 25, "undoing the drag of the fade at the cut: %d, %d", it.fade_in,
              it.fade_out);
        next(139);
        return key_to(b, TL, 0x188);
    }
    case 139: {
        if (nulls)
            return 0;
        re_item it;
        re_project_item(re_test_project(), 1, &it);
        CHECK(it.fade_in == 0, "undoing the context menu's fade in: %d", it.fade_in);
        next(150);
        return click_tl(b, 10, 1, 0x400);
    }
    /* ---- I/O marks: I at 10, O at 40; Return plays 10 to 40 and stops on 40; Shift-I goes to 10;
       ' (Extract) takes 10-40 out, one undo; ; (Lift) leaves a gap ---- */
    case 150:
        if (nulls)
            return 0;
        next(151);
        return key_to(b, TL, 'i');
    case 151:
        CHECK(re_test_mark(0) == 10 && re_test_mark(1) == -1, "I at 10: marks %d, %d", re_test_mark(0), re_test_mark(1));
        next(152);
        return click_tl(b, 40, 1, 0x400);
    case 152:
        if (nulls)
            return 0;
        next(153);
        return key_to(b, TL, 'o');
    case 153:
        CHECK(re_test_mark(0) == 10 && re_test_mark(1) == 40, "O at 40: marks %d, %d", re_test_mark(0), re_test_mark(1));
        shot("16-marks");
        next(154);
        return key_to(b, TL, 13); /* Return */
    case 154: /* (playing from 10; stopped on 40) */
        if (re_test_speed() != 0 || pos != 40) {
            if (fake_cs - phase_cs > 400)
                fail_quit("Return: playing the marks didn't stop on 40 (at %d, speed %g)", pos, re_test_speed());
            return 0;
        }
        CHECK(fake_cs - phase_cs >= 100, "Return: 10 to 40 played in %u cs (not about 120)", fake_cs - phase_cs);
        next(155);
        return key_to(b, TL, 'I');
    case 155:
        if (nulls)
            return 0;
        CHECK(pos == 10, "Shift-I: at %d, not the in mark (10)", pos);
        next(156);
        return key_to(b, TL, '\'');
    case 156:
        if (nulls)
            return 0;
        CHECK(!strcmp(layout(), "c10 c64") && pos == 10 && re_test_mark(0) == -1, "' (Extract) 10-40: %s, at %d, mark %d",
              layout(), pos, re_test_mark(0));
        next(157);
        return key_to(b, TL, 0x188);
    case 157:
        if (nulls)
            return 0;
        CHECK(!strcmp(layout(), "c30 c75"), "one F8 for an extract: %s", layout());
        next(158);
        return key_to(b, TL, 'i'); /* (at 10) */
    case 158:
        next(159);
        return click_tl(b, 40, 1, 0x400);
    case 159:
        if (nulls)
            return 0;
        next(160);
        return key_to(b, TL, 'o');
    case 160:
        next(161);
        return key_to(b, TL, ';');
    case 161:
        if (nulls)
            return 0;
        CHECK(!strcmp(layout(), "c10 g31 c64"), "; (Lift) 10-40: %s", layout());
        next(162);
        return key_to(b, TL, 0x188);
    case 162:
        if (nulls)
            return 0;
        CHECK(!strcmp(layout(), "c30 c75"), "undoing a lift: %s", layout());
        menus_mark = menus;
        next(170);
        data_load_v2(b, 20, 0xB60, "full.png"); /* a PNG on V2 at frame 20: an overlay */
        return 17;
    /* ---- overlays: a picture dropped on V2; its menu; dragged; deleted; a sprite file's sprite ---- */
    case 170: {
        if (nulls)
            return 0;
        re_overlay o;
        CHECK(re_project_overlays(re_test_project()) == 1 && !re_project_overlay(re_test_project(), 0, &o)
                  && o.start == 20 && o.length == 85 && o.place == RE_PLACE_FULL,
              "overlays: a PNG dropped on V2: %d, at %d for %d, place %d", re_project_overlays(re_test_project()),
              o.start, o.length, o.place);
        CHECK(re_test_overlay_selected() == 0 && re_test_selected() == -1 && !strcmp(layout(), "c30 c75"),
              "overlays: dropped: selected %d (%d), %s", re_test_overlay_selected(), re_test_selected(), layout());
        CHECK(pos == 20, "overlays: dropped: the playhead at %d, not its start", pos);
        shot("17-overlay-dropped");
        next(171);
        return click_tl(b, 30, 2, 2); /* Menu over it */
    }
    case 171:
        CHECK(menus == menus_mark + 1, "overlays: Menu over it: no menu");
        next(172);
        b[0] = 0; b[1] = 3; b[2] = -1; /* Place > Top right */
        return 9;
    case 172: {
        if (nulls)
            return 0;
        re_overlay o;
        re_project_overlay(re_test_project(), 0, &o);
        CHECK(o.place == RE_PLACE_TOP_RIGHT && o.size == 33, "overlays: Place > Top right: %d, size %d", o.place,
              o.size);
        next(173);
        b[0] = 2; b[1] = 2; b[2] = -1; /* Opacity > 50% */
        return 9;
    }
    case 173: {
        if (nulls)
            return 0;
        re_overlay o;
        re_project_overlay(re_test_project(), 0, &o);
        CHECK(o.opacity == 50, "overlays: Opacity > 50%%: %d", o.opacity);
        next(174);
        b[0] = 3; b[1] = -1; /* Fade in */
        return 9;
    }
    case 174: {
        if (nulls)
            return 0;
        re_overlay o;
        re_project_overlay(re_test_project(), 0, &o);
        CHECK(o.fade_in == 25, "overlays: Fade in: %d", o.fade_in);
        shot("18-overlay-placed");
        next(175);
        return click_tl(b, 60, 2, 0x40); /* its middle dragged */
    }
    case 175:
        ptr[0] = W[1].box[0] - W[1].scroll_x + 16 + 50 * 4; /* (10 frames back) */
        ptr[1] = W[1].box[3] - TL_V2_MID;
        next(176);
        return script(b, mask);
    case 176: {
        re_overlay o;
        re_project_overlay(re_test_project(), 0, &o);
        if (o.start == 10) {
            next(177);
            return 7; /* dropped */
        }
        if (fake_cs - phase_cs > 100)
            fail_quit("overlays: dragged 10 frames back: at %d", o.start);
        return 0;
    }
    case 177: {
        if (nulls)
            return 0;
        re_overlay o;
        re_project_overlay(re_test_project(), 0, &o);
        CHECK(o.start == 10 && o.length == 85 && o.fade_in == 25, "overlays: moved: at %d for %d, fade %d", o.start,
              o.length, o.fade_in);
        next(178);
        return key_to(b, TL, 0x188); /* F8 */
    }
    case 178: {
        if (nulls)
            return 0;
        re_overlay o;
        re_project_overlay(re_test_project(), 0, &o);
        CHECK(o.start == 20, "overlays: the move undone in one: at %d", o.start);
        help_text[0] = 0;
        memset(b, 0, 256);
        b[0] = 40; b[1] = 0x555; b[2] = 57; b[4] = 0x502;
        b[5] = W[1].box[0] + 100; b[6] = W[1].box[3] - TL_V2_MID; b[8] = TL; b[9] = -1; /* help on V2 */
        next(179);
        return 17;
    }
    case 179:
        CHECK(strstr(help_text, "V2") && strstr(help_text, "PNG"), "help on V2: \"%s\"", help_text);
        next(180);
        return click_tl(b, 30, 2, 0x400); /* selected */
    case 180:
        if (nulls)
            return 0;
        CHECK(re_test_overlay_selected() == 0, "overlays: a click on it selected %d", re_test_overlay_selected());
        mark = menus;
        next(4080);
        return in_row(b, 4, 300, 0x400); /* the Inspector: Green screen, its menu */
    case 4080:
        CHECK(menus == mark + 1, "Inspector: Green screen gave no menu");
        next(4081);
        b[0] = 1; b[1] = -1; /* Green */
        return 9;
    case 4081: {
        if (nulls)
            return 0;
        re_key k;
        re_project_overlay_key(re_test_project(), 0, &k);
        CHECK(k.kind == 1 && k.tolerance == RE_KEY_TOLERANCE, "Inspector: Green screen > Green: %d", k.kind);
        next(4082);
        return in_row(b, 5, 480, 0x400); /* Tolerance: its end */
    }
    case 4082: {
        if (nulls)
            return 0;
        re_key k;
        re_project_overlay_key(re_test_project(), 0, &k);
        CHECK(k.kind == 1 && k.tolerance == 60, "Inspector: Tolerance to its end: %d", k.tolerance);
        next(4083);
        return click_tl(b, 40, 1, 0x400); /* the playhead to 40 (into the overlay: it's selected still) */
    }
    /* ---- keyframes: on (at its start and at the playhead), Opacity at the playhead a keyframe's, the next one,
       off ---- */
    case 4083:
        if (nulls)
            return 0;
        next(4084);
        return in_row(b, 6, 300, 0x400); /* Keyframes: on */
    case 4084: {
        if (nulls)
            return 0;
        re_overlay o;
        re_okey k[RE_OKEYS];
        re_project_overlay(re_test_project(), 0, &o);
        int n = re_project_overlay_keys(re_test_project(), 0, k, RE_OKEYS);
        CHECK(re_test_overlay_selected() == 0 && n == 2 && k[0].frame == 0 && k[1].frame == 40 - o.start,
              "Inspector: Keyframes on: %d (at %d, %d; the overlay from %d)", n, k[0].frame, n > 1 ? k[1].frame : -1,
              o.start);
        mark = o.opacity;
        next(4085);
        return in_row(b, 3, 220 + 250 / 4, 0x400); /* Opacity: a quarter */
    }
    case 4085: {
        if (nulls)
            return 0;
        re_overlay o;
        re_okey k[RE_OKEYS];
        re_project_overlay(re_test_project(), 0, &o);
        int n = re_project_overlay_keys(re_test_project(), 0, k, RE_OKEYS);
        CHECK(n == 2 && k[1].opacity == 25 && k[0].opacity == mark && o.opacity == mark,
              "Inspector: Opacity at the playhead: the keyframe's %d (the first's %d)", n > 1 ? k[1].opacity : -1,
              k[0].opacity);
        shot("42-keyframes");
        next(4086);
        return in_row(b, 7, 300, 0x400); /* Go to the next keyframe (past the last: the first) */
    }
    case 4086: {
        if (nulls)
            return 0;
        re_overlay o;
        re_project_overlay(re_test_project(), 0, &o);
        CHECK(pos == o.start, "Inspector: the next keyframe: at %d (the first, %d)", pos, o.start);
        next(4087);
        return in_row(b, 6, 300, 0x400); /* Keyframes: off */
    }
    case 4087: {
        if (nulls)
            return 0;
        re_overlay o;
        re_project_overlay(re_test_project(), 0, &o);
        CHECK(o.keys == 0 && o.opacity == mark, "Inspector: Keyframes off: %d left, opacity %d", o.keys, o.opacity);
        next(181);
        return key_to(b, TL, 0x7F); /* Delete */
    }
    case 181:
        if (nulls)
            return 0;
        CHECK(re_project_overlays(re_test_project()) == 0 && !strcmp(layout(), "c30 c75")
                  && re_test_overlay_selected() == -1,
              "overlays: Delete: %d left, V1 %s", re_project_overlays(re_test_project()), layout());
        two_sprites("spr2");
        remove("spr2_second.png");
        menus_mark = menus;
        next(182);
        data_load_v2(b, 0, 0xFF9, "spr2"); /* a sprite file of two: a menu of them */
        return 17;
    case 182:
        CHECK(menus == menus_mark + 1, "overlays: a sprite file of two: no menu");
        next(183);
        b[0] = 1; b[1] = -1; /* "second" */
        return 9;
    case 183: {
        if (nulls)
            return 0;
        re_overlay o;
        FILE *f = fopen("spr2_second.png", "rb");
        CHECK(f != NULL, "overlays: the sprite wasn't saved as spr2_second.png");
        if (f)
            fclose(f);
        CHECK(re_project_overlays(re_test_project()) == 1 && !re_project_overlay(re_test_project(), 0, &o)
                  && o.start == 0 && o.place == RE_PLACE_TOP_RIGHT && o.size == 20 && !strcmp(o.name, "spr2_second"),
              "overlays: the sprite: %d, at %d, place %d, size %d, \"%s\"", re_project_overlays(re_test_project()),
              o.start, o.place, o.size, o.name);
        shot("19-sprite-overlay");
        next(184);
        data_load(b, TL, W[1].box[0] - W[1].scroll_x + 16 + 104 * 4, 0xB60, "full.png"); /* on V1: a clip */
        return 17;
    }
    case 184:
        if (nulls)
            return 0;
        CHECK(!strcmp(layout(), "c30 c75 c125"), "overlays: a picture on V1: %s", layout());
        next(185);
        return key_to(b, TL, 0x188);
    case 185:
        if (nulls)
            return 0;
        next(186);
        return key_to(b, TL, 0x188);
    case 186:
        if (nulls)
            return 0;
        CHECK(!strcmp(layout(), "c30 c75") && re_project_overlays(re_test_project()) == 0,
              "overlays: undone: %s, %d overlays", layout(), re_project_overlays(re_test_project()));
        next(187);
        data_load_v2(b, 5, 0xFFD, clip2); /* a video on V2: a picture in the picture */
        return 17;
    case 187: {
        if (nulls)
            return 0;
        re_overlay o;
        CHECK(re_project_overlays(re_test_project()) == 1 && !re_project_overlay(re_test_project(), 0, &o) && o.video
                  && o.start == 5 && o.length == 75 && o.place == RE_PLACE_BOTTOM_RIGHT && !strcmp(layout(), "c30 c75"),
              "overlays: a video on V2: %d, video %d, at %d for %d, place %d; V1 %s",
              re_project_overlays(re_test_project()), o.video, o.start, o.length, o.place, layout());
        shot("20-video-overlay");
        next(188);
        return click_tl(b, 6, 2, 0x40); /* by its start: trimmed */
    }
    case 188:
        ptr[0] = W[1].box[0] - W[1].scroll_x + 16 + 16 * 4; /* (10 frames on) */
        ptr[1] = W[1].box[3] - TL_V2_MID;
        next(189);
        return script(b, mask);
    case 189: {
        re_overlay o;
        re_project_overlay(re_test_project(), 0, &o);
        if (o.start == 15) {
            CHECK(o.in == 10 && o.length == 65, "overlays: the video's start trimmed: in %d, %d long", o.in, o.length);
            next(190);
            return 7;
        }
        if (fake_cs - phase_cs > 100)
            fail_quit("overlays: the video's start dragged 10 frames on: at %d", o.start);
        return 0;
    }
    case 190:
        if (nulls)
            return 0;
        next(191);
        return key_to(b, TL, 0x188);
    case 191:
        if (nulls)
            return 0;
        next(192);
        return key_to(b, TL, 0x188);
    case 192:
        if (nulls)
            return 0;
        CHECK(re_project_overlays(re_test_project()) == 0 && !strcmp(layout(), "c30 c75"),
              "overlays: the video undone: %d, %s", re_project_overlays(re_test_project()), layout());
        next(133);
        return click_tl(b, 50, 1, 0x400);
    case 133:
        if (nulls)
            return 0;
        next(24);
        b[0] = W[0].box[0] + 50; b[1] = W[0].box[3] - 50; b[2] = 2; b[3] = VIEWER; b[4] = -1;
        return 6; /* Menu */
    wheel_up:
        b[0] = TL; window_state(b);
        b[8] = 0; b[9] = 1;
        return 10;
    wheel_down:
        b[0] = TL; window_state(b);
        b[8] = 0; b[9] = -1;
        return 10;
    case 24:
        CHECK(menus >= 1, "Menu didn't open the menu");
        shot("07-menu");
        next(25);
        b[0] = 3; b[1] = 0; b[2] = -1; /* View > Zoom in */
        return 9;
    case 25:
        tl_scale = 8; /* (zoomed in: the clicks from now on show it) */
        all_text[0] = 0;
        next(66);
        b[0] = 4; b[1] = -1; /* Video information */
        return 9;
    case 66:
        if (W[3].redraw)
            return nulls ? 0 : 1;
        CHECK(windows_made == 4 && W[3].open, "Video information didn't open");
        CHECK(strstr(all_text, "H.264") && strstr(all_text, "Decoded by") && strstr(all_text, "320x180") &&
                  strstr(all_text, "AAC"),
              "Video information: \"%.300s\"", all_text);
        shot("08-video-information");
        all_text[0] = 0;
        next(5160);
        b[0] = 6; b[1] = -1; /* Keys and mouse... */
        return 9;
    case 5160:
        if (W[3].redraw)
            return nulls ? 0 : 1;
        CHECK(windows_made == 4 && W[3].open && strstr(all_text, "play, stop") && strstr(all_text, "Ctrl: slip")
                  && strstr(all_text, "F11|full screen")
                  && !strstr(all_text, "H.264"),
              "Keys and mouse: \"%.300s\"", all_text);
        all_text[0] = 0;
        next(5161);
        b[0] = 4; b[1] = -1; /* Video information again */
        return 9;
    case 5161:
        if (W[3].redraw)
            return nulls ? 0 : 1;
        CHECK(strstr(all_text, "H.264") && !strstr(all_text, "play, stop"), "Video information after the keys: \"%.300s\"",
              all_text);
        mark = reports;
        remove("-1");
        next(5162);
        b[0] = 0; b[1] = 7; b[2] = -1; /* File > Save a snapshot: not saved yet */
        return 9;
    case 5162: {
        FILE *f = fopen("-1", "r");
        CHECK(reports == mark + 1 && !f, "a snapshot of an unsaved project: %d reports, a file %d", reports - mark, !!f);
        if (f)
            fclose(f), remove("-1");
        next(67);
        b[0] = 3; b[1] = 3; b[2] = -1; /* View > Attach the Timeline: off */
        return 9;
    }
    case 67:
        mark = W[0].box[0];
        next(68);
        b[0] = TL; b[1] = W[1].box[0] + 60; b[2] = W[1].box[1]; b[3] = W[1].box[2] + 60; b[4] = W[1].box[3];
        b[5] = W[1].scroll_x; b[6] = 0; b[7] = -1;
        return 2;
    case 68:
        CHECK(W[0].box[0] == mark, "detached, the Viewer still moved with the Timeline");
        shot("09-detached-zoomed");
        next(26);
        return key(b, 0x183); /* F3 */
    /* ---- saving ---- */
    case 26:
        CHECK(savebox_opens == 1 && W[4].open, "F3 didn't open the save box");
        shot("10-save-box");
        snprintf(re_test_savebox_name(), 256, "%.255s", typed_path);
        next(27);
        return key_to(b, SAVEB, 13);
    case 27: {
        CHECK(!W[4].open, "the save box still open after saving");
        FILE *f = fopen(typed_path, "r");
        char x[8192] = "";
        if (f) {
            size_t n = fread(x, 1, sizeof(x) - 1, f);
            x[n] = 0;
            fclose(f);
        }
        CHECK(f && strstr(x, "<playlist") && strstr(x, "<tractor"), "%s isn't an MLT project", typed_path);
        CHECK(filetypes_set == 1 && !strcmp(filetype_path, typed_path), "the filetype wasn't set");
        CHECK(!strcmp(re_test_title(), typed_path), "title after saving: \"%s\"", re_test_title());
        next(28);
        return click_tl(b, 50, 1, 0x400); /* (then a change: a split at 50) */
    }
    case 28:
        if (nulls)
            return 0;
        next(29);
        return key_to(b, TL, 's');
    case 29:
        if (nulls)
            return 0;
        CHECK(!strcmp(layout(), "c30 c20 c55"), "S at 50 (zoomed in): %s", layout());
        CHECK(strstr(re_test_title(), " *") != NULL, "no star after a change: \"%s\"", re_test_title());
        /* ---- File > Save a snapshot, twice: Name-1, Name-2 beside it; the project still unsaved ---- */
        mark = reports;
        next(5170);
        b[0] = 0; b[1] = 7; b[2] = -1; /* File > Save a snapshot */
        return 9;
    case 5170: {
        char name[320], x[4096] = "";
        snprintf(name, sizeof(name), "%s-1", typed_path);
        FILE *f = fopen(name, "r");
        if (f) {
            x[fread(x, 1, sizeof(x) - 1, f)] = 0;
            fclose(f);
        }
        CHECK(reports == mark + 1 && strstr(x, "<tractor") && re_project_modified(re_test_project()),
              "a snapshot: %d reports, %s %s, title \"%s\"", reports - mark, name, x[0] ? "made" : "not made",
              re_test_title());
        next(5171);
        b[0] = 0; b[1] = 7; b[2] = -1; /* again */
        return 9;
    }
    case 5171: {
        char name[320];
        snprintf(name, sizeof(name), "%s-2", typed_path);
        FILE *f = fopen(name, "r");
        CHECK(f && reports == mark + 2, "a second snapshot: %s %s", name, f ? "made" : "not made");
        if (f)
            fclose(f);
        remove(name);
        snprintf(name, sizeof(name), "%s-1", typed_path);
        remove(name);
        filetypes_set -= 2; /* (the snapshots' &F80s: the count's the saves') */
        next(30);
        return key(b, 0x183); /* F3 again: the box with the saved name */
    }
    case 30:
        CHECK(savebox_opens == 1, "F3 opened the box with somewhere to save");
        CHECK(!strstr(re_test_title(), " *"), "F3 didn't save to %s: \"%s\"", typed_path, re_test_title());
        next(31);
        return key_to(b, TL, 's'); /* a change (a split at 50 again: none; so Right first) */
    case 31:
        next(32);
        return key_to(b, TL, 0x18D);
    case 32:
        if (nulls)
            return 0;
        next(33);
        return key_to(b, TL, 's');
    case 33:
        if (nulls)
            return 0;
        CHECK(strstr(re_test_title(), " *") != NULL, "no star after another change");
        /* File > Save as, by the menu: the box, with the name */
        next(35);
        b[0] = 0; b[1] = 2; b[2] = -1;
        return 9;
    case 35:
        CHECK(savebox_opens == 2 && W[4].open && !strcmp(re_test_savebox_name(), typed_path),
              "File > Save as: the box (%d) with \"%s\"", savebox_opens, re_test_savebox_name());
        next(36);
        mark = drags;
        b[0] = 0; b[1] = 0; b[2] = 0x40; b[3] = SAVEB; b[4] = 0; /* a drag of the file icon */
        return 6;
    case 36:
        CHECK(drags == mark + 1, "no drag started");
        ptr[0] = 500; ptr[1] = 500; ptr[2] = 0; ptr[3] = FILER; ptr[4] = 0;
        next(37);
        return 7; /* the drag ends over a directory display */
    case 37:
        CHECK(datasave_ref != 0 && strstr(typed_path, datasave_leaf), "no Message_DataSave sent, or leaf \"%s\"",
              datasave_leaf);
        /* the Filer's Message_DataSaveAck: the full name */
        memset(b, 0, 256);
        b[1] = 0x777; b[2] = 77; b[3] = datasave_ref; b[4] = 2;
        b[5] = FILER; b[9] = 4096; b[10] = 0xF80;
        snprintf((char *) &b[11], 200, "%.199s", dragged_path);
        b[0] = (44 + (int) strlen(dragged_path) + 1 + 3) & ~3;
        next(38);
        return 17;
    case 38: {
        FILE *f = fopen(dragged_path, "r");
        CHECK(f != NULL, "not saved to %s by the drag", dragged_path);
        if (f)
            fclose(f);
        CHECK(dataloads_sent == 1, "no Message_DataLoad after saving");
        CHECK(!strcmp(re_test_title(), dragged_path), "title after the drag: \"%s\"", re_test_title());
        next(39);
        return key_to(b, TL, 0x18D);
    }
    case 39:
        if (nulls)
            return 0;
        next(40);
        return key_to(b, TL, 's'); /* a change */
    /* ---- closing ---- */
    case 40:
        if (nulls)
            return 0;
        CHECK(strstr(re_test_title(), " *") != NULL, "no star after the change");
        answer = 4; /* Cancel: a project dropped while this one has changes */
        snprintf(saved_layout, sizeof(saved_layout), "%s", layout());
        next(51);
        data_load(b, -2, 0, 0xF80, typed_path);
        return 17;
    case 51:
        CHECK(questions == 1 && re_test_project() && !strcmp(layout(), saved_layout),
              "a project dropped, Cancel: %d questions, %s", questions, layout());
        next(41);
        b[0] = VIEWER;
        return 3;
    case 41:
        CHECK(questions == 2, "closing with changes didn't ask");
        CHECK(W[0].open && re_test_project(), "Cancel closed it");
        answer = 3; /* Discard */
        ovd_mark = ov_destroyed;
        next(42);
        b[0] = TL;
        return 3;
    case 42:
        CHECK(questions == 3 && !W[0].open && !W[1].open && !re_test_project() && !re_test_open(),
              "Discard didn't close the editor");
        CHECK(!nulls, "null events with nothing open");
        mark = reports;
        next(50);
        {
            FILE *f = fopen("not-a-project", "w"); /* type XML, but not a project */
            if (f) {
                fputs("this isn't MLT\n", f);
                fclose(f);
            }
        }
        data_load(b, -2, 0, 0xF80, "not-a-project");
        return 17;
    case 50:
        CHECK(reports == mark + 1 && !re_test_project() && !W[0].open, "a file that isn't a project: not refused");
        next(43);
        data_load(b, -2, 0, 0xF80, dragged_path); /* (type XML, no extension) */
        return 17;
    case 43: /* the project saved by the drag, opened again */
        if (nulls)
            return 0;
        CHECK(W[0].open && W[1].open, "the editor isn't open for the project");
        CHECK(!strcmp(layout(), "c30 c20 c1 c54"), "opened again: %s", layout());
        CHECK(!strcmp(re_test_title(), dragged_path), "opened: title \"%s\"", re_test_title());
        CHECK(abs(sprite_middle() - grey(0)) <= 2, "opened: frame 0 drawn as %d", sprite_middle());
        next(44);
        return key_to(b, TL, 0x18D);
    case 44:
        if (nulls)
            return 0;
        next(240);
        return key_to(b, TL, 's'); /* a change */
    /* ---- titles: T opens the Title window; two lines typed, Size > Large, Create; the overlay
       menu's Edit title..., changed ---- */
    case 240:
        if (nulls)
            return 0;
        next(241);
        return key_to(b, TL, 't');
    case 241:
        if (nulls)
            return 0;
        CHECK(windows_made == 6 && W[5].open, "T didn't open the Title window (%d windows, open %d)", windows_made,
              W[5].open);
        strcpy(re_test_title_line(0), "Hello");
        strcpy(re_test_title_line(1), "ReelEdit");
        mark = menus;
        next(242);
        b[0] = W[5].box[0] + 600; b[1] = W[5].box[3] - 170; b[2] = 4; b[3] = TITLEW; b[4] = 6; /* Size: its menu */
        return 6;
    case 242:
        CHECK(menus == mark + 1, "the Size button gave no menu");
        next(243);
        b[0] = 3; b[1] = -1; /* Large */
        return 9;
    case 243:
        shot("23-title-window");
        mark = re_project_overlays(re_test_project());
        next(244);
        b[0] = W[5].box[2] - 50; b[1] = W[5].box[1] + 50; b[2] = 4; b[3] = TITLEW; b[4] = 16; /* Create */
        return 6;
    case 244: {
        if (nulls)
            return 0;
        re_overlay o;
        re_title t;
        int i = re_project_overlays(re_test_project()) - 1;
        CHECK(i == mark && !re_project_overlay(re_test_project(), i, &o) && o.title && !strcmp(o.name, "Hello")
                  && !re_project_title(re_test_project(), i, &t) && !strcmp(t.text, "Hello\nReelEdit") && t.size == 11
                  && o.place == RE_PLACE_LOWER_THIRD && !W[5].open,
              "Create: %d overlays (%d before), \"%s\", size %d, place %d, window open %d", i + 1, mark, o.name, t.size,
              o.place, W[5].open);
        shot("24-title");
        next(245);
        return click_tl(b, o.start + 10, 3, 2); /* Menu over the title, on the titles' row */
    }
    case 245:
        next(246);
        b[0] = 6; b[1] = -1; /* Edit title... */
        return 9;
    case 246:
        if (nulls)
            return 0;
        CHECK(W[5].open && !strcmp(re_test_title_line(0), "Hello") && !strcmp(re_test_title_line(1), "ReelEdit"),
              "Edit title...: open %d, \"%s\" / \"%s\"", W[5].open, re_test_title_line(0), re_test_title_line(1));
        strcpy(re_test_title_line(0), "Bye");
        next(247);
        return key_to(b, TITLEW, 13); /* (Return on the second line: changed) */
    case 247: {
        if (nulls)
            return 0;
        re_overlay o;
        int i = re_project_overlays(re_test_project()) - 1;
        CHECK(!re_project_overlay(re_test_project(), i, &o) && !strcmp(o.name, "Bye") && i == mark && !W[5].open,
              "Edit title... changed: \"%s\", %d overlays, open %d", o.name, i + 1, W[5].open);
        mark = guide_starts;
        start_cmd[0] = 0;
        next(248);
        return key_to(b, TL, 0x181); /* F1: the User Guide */
    }
    case 248:
        CHECK(guide_starts == mark + 1 && !strcmp(start_cmd, "Filer_Run <ReelEdit$Dir>.Guide.index/html"),
              "F1: %d started, \"%s\"", guide_starts - mark, start_cmd);
        next(250);
        return key_to(b, TL, 0x18D); /* (Right: a frame on) */
    /* ---- export: Ctrl-E, Size > 720 lines, a full name, Export: the TaskWindow started with
       -export; its output (progress, done) and its end shown; again, and stopped ---- */
    case 250:
        if (nulls)
            return 0;
        mark2_reports = reports;
        next(251);
        return key_to(b, TL, 5);
    case 251: {
        if (nulls)
            return 0;
        const char *nm = re_test_export_name();
        CHECK(windows_made == 7 && W[6].open && strlen(nm) > 4 && !strcmp(nm + strlen(nm) - 4, "/mp4")
                  && strstr(re_test_export_status(), "Drag"),
              "Ctrl-E: %d windows, open %d, \"%s\", \"%s\"", windows_made, W[6].open, nm, re_test_export_status());
        mark = menus;
        next(252);
        b[0] = W[6].box[0] + 200; b[1] = W[6].box[3] - 226; b[2] = 4; b[3] = EXPW; b[4] = 3; /* Size: its menu */
        return 6;
    }
    case 252:
        CHECK(menus == mark + 1, "the export's Size button gave no menu");
        next(253);
        b[0] = 2; b[1] = -1; /* 720 lines */
        return 9;
    case 253:
        shot("25-export");
        snprintf(re_test_export_name(), 256, "ADFS::Disc.$.My Video/mp4"); /* (a space in it: one argument still) */
        next(254);
        b[0] = W[6].box[2] - 50; b[1] = W[6].box[1] + 40; b[2] = 4; b[3] = EXPW; b[4] = 8; /* Export */
        return 6;
    case 254: {
        char a[8][300];
        int n = child_args("export", a, 8);
        CHECK(starts == 1 && strstr(start_cmd, "TaskWindow") && n == 5 && !strcmp(a[1], "ADFS::Disc.$.My Video/mp4")
                  && !strcmp(a[2], "720") && !strcmp(a[3], "1") && !strcmp(a[4], "0") && re_project_modified(re_test_project()),
              "Export: %d tasks started, \"%s\" (%d arguments: %s), modified %d", starts, start_cmd, n, n > 1 ? a[1] : "-",
              re_project_modified(re_test_project()));
        CHECK(!strcmp(child_decoders, "h264_reelhw=2,hevc_hwdec=1"), "Export: given decoders \"%s\"", child_decoders);
        next(255);
        memset(b, 0, 24);
        b[0] = 24; b[1] = 0x777; b[2] = 70; b[4] = 0x808C2; b[5] = 0x52454558; /* TaskWindow_Ego */
        return 17;
    }
    case 255:
        next(256);
        memset(b, 0, 64);
        b[1] = 0x777; b[2] = 71; b[4] = 0x808C1;
        b[5] = (int) strlen("progress 5 10\nprog");
        memcpy(&b[6], "progress 5 10\nprog", b[5]);
        b[0] = 24 + ((b[5] + 3) & ~3);
        return 17;
    case 256:
        CHECK(strstr(re_test_export_status(), "50%") != NULL, "the export's progress: \"%s\"", re_test_export_status());
        next(257);
        memset(b, 0, 64);
        b[1] = 0x777; b[2] = 72; b[4] = 0x808C1;
        b[5] = (int) strlen("ress 10 10\ndone\n");
        memcpy(&b[6], "ress 10 10\ndone\n", b[5]);
        b[0] = 24 + ((b[5] + 3) & ~3);
        return 17;
    case 257:
        next(258);
        memset(b, 0, 24);
        b[0] = 20; b[1] = 0x777; b[2] = 73; b[4] = 0x808C3; /* TaskWindow_Morio */
        return 17;
    case 258:
        CHECK(exports_typed == 1 && !strcmp(re_test_export_status(), "Exported: My Video/mp4") && W[6].open,
              "the export done: typed %d, \"%s\"", exports_typed, re_test_export_status());
        next(259);
        b[0] = W[6].box[2] - 50; b[1] = W[6].box[1] + 40; b[2] = 4; b[3] = EXPW; b[4] = 8; /* Export again */
        return 6;
    case 259:
        CHECK(starts == 2, "Export again: %d tasks started", starts);
        next(260);
        memset(b, 0, 24);
        b[0] = 24; b[1] = 0x778; b[2] = 74; b[4] = 0x808C2; b[5] = 0x52454558;
        return 17;
    case 260:
        next(261);
        b[0] = W[6].box[2] - 50; b[1] = W[6].box[1] + 40; b[2] = 4; b[3] = EXPW; b[4] = 8; /* Stop */
        return 6;
    case 261:
        CHECK(morites == 1 && strstr(re_test_export_status(), "Stopping"), "Stop: %d killed, \"%s\"", morites,
              re_test_export_status());
        next(262);
        memset(b, 0, 24);
        b[0] = 20; b[1] = 0x778; b[2] = 75; b[4] = 0x808C3;
        return 17;
    case 262:
        CHECK(!strcmp(re_test_export_status(), "Stopped.") && exports_typed == 1 && reports == mark2_reports,
              "stopped: \"%s\", typed %d, reports %d", re_test_export_status(), exports_typed, reports - mark2_reports);
        next(5030);
        return key_to(b, TL, 5); /* Ctrl-E (the window open still: brought forward) */
    /* ---- audio tracks: a sound dropped below V1; another where it plays (stacked, a new track);
       Menu over it > Volume > -6 dB; Delete (the empty track goes) ---- */
    case 270:
        if (nulls)
            return 0;
        mark = W[1].box[3] - W[1].box[1];
        next(271);
        return drop_audio(b, 10, 0, "tone880.wav");
    case 271: {
        if (nulls)
            return 0;
        re_audio a;
        CHECK(re_project_audio_tracks(re_test_project()) == 1 && !re_project_audio(re_test_project(), 0, 0, &a)
                  && abs(a.start - 10) <= 1 && a.length == 50 && au_sel() == 0 && W[1].box[3] - W[1].box[1] > mark,
              "a sound dropped: %d tracks, at %d for %d, selected %d; the Timeline %d high (%d)",
              re_project_audio_tracks(re_test_project()), a.start, a.length, au_sel(), W[1].box[3] - W[1].box[1], mark);
        shot("26-audio");
        next(272);
        return drop_audio(b, 20, 0, "tone1320.wav");
    }
    case 272:
        if (nulls)
            return 0;
        CHECK(re_project_audio_tracks(re_test_project()) == 2 && re_project_audio_count(re_test_project(), 1) == 1
                  && au_track_sel() == 1,
              "a sound where one plays: %d tracks, %d on A2, selected on A%d", re_project_audio_tracks(re_test_project()),
              re_project_audio_count(re_test_project(), 1), au_track_sel() + 1);
        shot("27-audio-stacked");
        {
            re_audio a;
            re_project_audio(re_test_project(), 1, 0, &a);
            mark = a.start;
            click_audio(b, a.start + 25, 1, 0x40); /* its middle dragged 10 frames on */
            ptr[0] = b[0] + (int) (10 * tl_scale); ptr[1] = b[1];
        }
        next(280);
        return 6;
    case 280: {
        re_audio a;
        re_project_audio(re_test_project(), 1, 0, &a);
        if (a.start != mark + 10) {
            if (fake_cs - phase_cs > 100)
                fail_quit("a sound dragged 10 frames on: at %d (was %d)", a.start, mark);
            return 0;
        }
        next(281);
        return 7; /* dropped */
    }
    case 281:
        if (nulls)
            return 0;
        mark = menus;
        next(273);
        return click_audio(b, 40, 1, 2); /* Menu over it */
    case 273:
        CHECK(menus == mark + 1, "Menu over a sound: no menu");
        next(274);
        b[0] = 3; b[1] = 5; b[2] = -1; /* Volume > -6 dB */
        return 9;
    case 274: {
        if (nulls)
            return 0;
        re_audio a;
        CHECK(!re_project_audio(re_test_project(), 1, 0, &a) && a.volume == -6, "the sound's Volume > -6 dB: %d",
              a.volume);
        next(275);
        return key_to(b, TL, 0x7F); /* Delete: the selected sound */
    }
    case 275:
        if (nulls)
            return 0;
        CHECK(re_project_audio_tracks(re_test_project()) == 1 && au_sel() == -1,
              "Delete: %d tracks (the empty one gone), selected %d", re_project_audio_tracks(re_test_project()), au_sel());
        mark = W[0].box[2] - W[0].box[0];
        next(276);
        b[0] = W[0].box[0] + 200; b[1] = W[0].box[3] - 100; b[2] = 2; b[3] = VIEWER; b[4] = -1; /* Menu */
        return 6;
    /* ---- View > Viewer size > Large: the Viewer wider, the Timeline still under it, centred ---- */
    case 276:
        next(277);
        b[0] = 3; b[1] = 5; b[2] = 2; b[3] = -1;
        return 9;
    case 277:
        if (nulls)
            return 0;
        /* (the Timeline was detached at phase 67: it stays where it is) */
        CHECK(W[0].box[2] - W[0].box[0] > mark * 3 / 2 && W[0].open,
              "View > Viewer size > Large: %d wide (%d)", W[0].box[2] - W[0].box[0], mark);
        shot("28-viewer-large");
        next(300);
        return key_to(b, TL, 0x18D);
    /* ---- autosave: an edit half a minute on makes a copy; ReelEdit "reset"; opened again: Recover,
       the project as it was, still to be saved ---- */
    case 300: {
        if (nulls)
            return 0;
        fake_cs += 4000; /* (40 s on) */
        remove(AUTOSAVE);
        next(301);
        return key_to(b, TL, 's'); /* an edit: split */
    }
    case 301: {
        if (nulls)
            return 0;
        FILE *f = fopen(AUTOSAVE, "r");
        CHECK(f != NULL, "an edit 40 s on: no autosaved copy");
        if (f)
            fclose(f);
        snprintf(saved_layout, sizeof(saved_layout), "%s", layout());
        snprintf(saved_title, sizeof(saved_title), "%s", re_test_title());
        re_test_crash();
        answer = 3; /* Recover */
        mark = questions;
        next(302);
        b[0] = 100; b[1] = 20; b[2] = 4; b[3] = -2; b[4] = BAR_ICON; /* the icon: the editor */
        return 6;
    }
    case 302:
        if (nulls)
            return 0;
        CHECK(questions == mark + 1 && W[0].open && re_test_project() && !strcmp(layout(), saved_layout)
                  && re_project_modified(re_test_project()) && !strcmp(re_test_title(), saved_title),
              "recovered: %d questions, open %d, \"%s\" (\"%s\"), modified %d, title \"%s\" (\"%s\")",
              questions - mark, W[0].open, layout(), saved_layout,
              re_test_project() ? re_project_modified(re_test_project()) : -1, re_test_title(), saved_title);
        next(310);
        return key_to(b, TL, 0x18D);
    /* ---- the Clips window (Ctrl-B): a clip double-clicked, shown as a source; I, Shift-Right, O;
       , inserts it at the playhead; . overwrites; Escape: the project; a row dragged to the
       Timeline; Delete takes one off the list ---- */
    case 310:
        if (nulls)
            return 0;
        next(311);
        return key_to(b, TL, 2);
    case 311:
        if (nulls)
            return 0;
        CHECK(windows_made == 8 && W[7].open && re_project_clips(re_test_project()) >= 2,
              "Ctrl-B: %d windows, open %d, %d clips", windows_made, W[7].open, re_project_clips(re_test_project()));
        shot("29-clips");
        next(312);
        b[0] = W[7].box[0] + 100; b[1] = W[7].box[3] - 56 - 20; b[2] = 0x400; b[3] = CLIPW; b[4] = -1;
        return 6;
    case 312:
        CHECK(re_test_clips_selected() == 0, "a click on the first clip: selected %d", re_test_clips_selected());
        mark = re_project_length(re_test_project());
        next(313);
        b[0] = W[7].box[0] + 100; b[1] = W[7].box[3] - 56 - 20; b[2] = 4; b[3] = CLIPW; b[4] = -1; /* double */
        return 6;
    case 313:
        if (nulls)
            return 0;
        CHECK(!strncmp(re_test_title(), "Source: ", 8), "double-clicked: the Viewer's title \"%s\"", re_test_title());
        next(314);
        return key_to(b, TL, 'i');
    case 314:
        if (nulls)
            return 0;
        next(315);
        return key_to(b, TL, 0x19D); /* Shift-Right: a second on, in the source */
    case 315:
        if (nulls)
            return 0;
        next(316);
        return key_to(b, TL, 'o');
    case 316:
        if (nulls)
            return 0;
        rec = app_position();
        next(317);
        return key_to(b, TL, ','); /* insert */
    case 317:
        if (nulls)
            return 0;
        CHECK(re_project_length(re_test_project()) == mark + 26 && !strncmp(re_test_title(), "Source: ", 8),
              ", (insert): the project %d frames (%d before), title \"%.20s\"", re_project_length(re_test_project()), mark,
              re_test_title());
        CHECK(app_position() == rec + 26, ", (insert): the playhead at %d (%d before): after the clip", app_position(), rec);
        mark = re_project_length(re_test_project());
        next(322);
        return key_to(b, TL, '.'); /* overwrite, after it */
    case 322:
        if (nulls)
            return 0;
        CHECK(re_project_length(re_test_project()) == mark, ". (overwrite): the project %d frames (%d before)",
              re_project_length(re_test_project()), mark);
        mark = re_project_items(re_test_project());
        next(318);
        return key_to(b, TL, 27); /* Escape: the project again */
    case 318:
        if (nulls)
            return 0;
        CHECK(strncmp(re_test_title(), "Source: ", 8) != 0, "Escape: the Viewer's title \"%s\"", re_test_title());
        shot("30-inserted");
        /* ---- full screen: F11; Space plays in it; Escape: the Viewer again ---- */
        next(5165);
        return key_to(b, TL, 0x1CB); /* F11 */
    case 319:
        /* dropped on the Timeline's V1, at frame 0 */
        ptr[0] = W[1].box[0] - W[1].scroll_x + 16; ptr[1] = W[1].box[3] - TL_V1_TOP - 48; ptr[3] = TL; ptr[4] = -1;
        next(320);
        return 7;
    case 320:
        if (nulls)
            return 0;
        CHECK(re_project_items(re_test_project()) == mark + 1, "a clip dragged to the Timeline: %d items (%d)",
              re_project_items(re_test_project()), mark);
        mark = re_project_clips(re_test_project());
        next(321);
        return key_to(b, CLIPW, 0x7F); /* Delete: off the list */
    case 321:
        if (nulls)
            return 0;
        CHECK(re_project_clips(re_test_project()) == mark - 1, "Delete in the Clips window: %d clips (%d)",
              re_project_clips(re_test_project()), mark);
        re_test_previews(&th, &wr);
        thumb_plots = 0;
        colours_seen = 0;
        next(323);
        b[0] = TL; /* (the Timeline drawn: its thumbnails and waveforms asked for, then made) */
        return 1;
    case 323: /* thumbnails and waveforms (previews.c): made, then drawn */
        if (nulls)
            return 0;
        mark = re_test_previews(&th, &wr);
        CHECK(mark == 0 && th > 0 && thumb_plots > 0 && wr > 0 && (colours_seen & 2),
              "previews: %d still to make; %d thumbnails (%d plotted), %d waveform bars drawn", mark, th, thumb_plots, wr);
        shot("31-previews");
        next(324);
        return key_to(b, TL, ' ');
    case 324: /* playing: split, so there's a new thumbnail to make */
        CHECK(re_test_speed() != 0, "previews: not playing");
        if (re_test_position() < 4)
            return 0;
        next(325);
        return key_to(b, TL, 's');
    case 325:
        if (fake_cs - phase_cs < 30)
            return 0;
        mark = re_test_previews(&th, &wr);
        CHECK(re_test_previews_stand_ins() > 0, "previews: no stand-in for the split's new thumbnail");
        CHECK(mark > 0, "previews: made while playing (%d to make; %s at %d, speed %g)", mark, layout(), re_test_position(), re_test_speed());
        next(326);
        return key_to(b, TL, ' ');
    case 326:
        if (re_test_speed() == 0 && !re_test_busy() && re_test_previews_pending() > 0 && !nulls)
            fail_quit("previews: some to make, but null events masked");
        if (nulls)
            return 0;
        mark = re_test_previews(&th, &wr);
        CHECK(re_test_speed() == 0 && mark == 0 && th > 0 && re_test_previews_stand_ins() == 0,
              "previews: stopped, %d to make, %d drawn, %d stand-ins in the last redraw", mark, th,
              re_test_previews_stand_ins());
        /* ---- copy and paste (copypaste.c); rolls ---- */
        for (int i = 0; i < re_project_items(re_test_project()); i++) { /* (a clip 20 frames long or more) */
            re_item it;
            re_project_item(re_test_project(), i, &it);
            if (!it.gap && !it.mix && it.length >= 20) {
                rec = it.length;
                th = i;
                next(327);
                return click_tl(b, it.start + it.length / 2, 0, 0x400);
            }
        }
        fail_quit("copy: no clip 20 frames long to copy");
        return 0;
    case 327:
        if (nulls)
            return 0;
        CHECK(re_test_selected() == th, "copy: clip %d not selected (%d)", th, re_test_selected());
        mark = re_project_items(re_test_project());
        wr = re_project_length(re_test_project());
        next(328);
        return key_to(b, TL, 3); /* Ctrl-C */
    case 328:
        if (nulls)
            return 0;
        next(329);
        return key_to(b, TL, 0x1E); /* Home */
    case 329:
        if (nulls)
            return 0;
        next(330);
        return key_to(b, TL, 22); /* Ctrl-V */
    case 330: {
        if (nulls)
            return 0;
        re_item it;
        re_project_item(re_test_project(), 0, &it);
        CHECK(re_project_items(re_test_project()) == mark + 1 && re_test_selected() == 0 && it.length == rec
                  && pos == rec && re_project_length(re_test_project()) == wr + rec,
              "paste: %d items (%d), selected %d, the first %d long (%d), the playhead at %d", re_project_items(re_test_project()),
              mark + 1, re_test_selected(), it.length, rec, pos);
        shot("32-pasted");
        next(331);
        return key_to(b, TL, 24); /* Ctrl-X */
    }
    case 331:
        if (nulls)
            return 0;
        CHECK(re_project_items(re_test_project()) == mark && re_project_length(re_test_project()) == wr,
              "cut: %d items (%d)", re_project_items(re_test_project()), mark);
        next(332);
        return key_to(b, TL, 22); /* Ctrl-V: back */
    case 332:
        if (nulls)
            return 0;
        CHECK(re_project_items(re_test_project()) == mark + 1, "cut, pasted: %d items (%d)",
              re_project_items(re_test_project()), mark + 1);
        wr = re_project_length(re_test_project());
        next(333);
        return click_tl(b, rec / 2, 1, 0x400); /* (the ruler: the playhead to the pasted clip's middle) */
    case 333:
        if (nulls)
            return 0;
        CHECK(pos == rec / 2, "roll: the playhead at %d, not %d", pos, rec / 2);
        next(334);
        return key_to(b, TL, 's');
    case 334: {
        if (nulls)
            return 0;
        re_item it;
        re_project_item(re_test_project(), 0, &it);
        CHECK(it.length == rec / 2, "roll: split at %d: %d long", rec / 2, it.length);
        next(335);
        return click_tl(b, rec / 2 - 3, 1, 0x400);
    }
    case 335:
        if (nulls)
            return 0;
        next(336);
        return key_to(b, TL, 'e'); /* the cut 3 frames on rolled to the playhead */
    case 336: {
        if (nulls)
            return 0;
        re_item it;
        re_project_item(re_test_project(), 0, &it);
        CHECK(it.length == rec / 2 - 3 && re_project_length(re_test_project()) == wr
                  && re_project_items(re_test_project()) == mark + 2,
              "roll (E): the first clip %d long (%d), the project %d (%d)", it.length, rec / 2 - 3,
              re_project_length(re_test_project()), wr);
        ctrl_key = 1; /* (a Ctrl-drag at the cut: a roll) */
        next(337);
        b[0] = W[1].box[0] - W[1].scroll_x + 16 + (int) ((rec / 2 - 3) * tl_scale) - 4;
        b[1] = W[1].box[3] - TL_V1_TOP - 48;
        b[2] = 0x40; b[3] = TL; b[4] = -1;
        return 6;
    }
    case 337:
        ptr[0] = W[1].box[0] - W[1].scroll_x + 16 + (int) ((rec / 2 - 3) * tl_scale) - 4 + (int) (5 * tl_scale);
        ptr[1] = W[1].box[3] - 100;
        next(338);
        return script(b, mask);
    case 338: {
        re_item it;
        re_project_item(re_test_project(), 0, &it);
        if (it.length == rec / 2 + 2 && !re_test_busy()) {
            CHECK(re_project_length(re_test_project()) == wr && re_project_items(re_test_project()) == mark + 2,
                  "roll (Ctrl-drag): the project %d long (%d), %d items", re_project_length(re_test_project()), wr,
                  re_project_items(re_test_project()));
            ctrl_key = 0;
            next(339);
            return 7; /* the drag ends */
        }
        if (fake_cs - phase_cs > 100)
            fail_quit("roll: a Ctrl-drag 5 frames on: the first clip %d long, not %d", it.length, rec / 2 + 2);
        return nulls ? 0 : (fail_quit("null events masked while rolling"), 0);
    }
    case 339:
        if (nulls)
            return 0;
        next(340);
        return key_to(b, TL, 0x188); /* F8 */
    case 340: {
        if (nulls)
            return 0;
        re_item it;
        re_project_item(re_test_project(), 0, &it);
        CHECK(it.length == rec / 2 - 3, "roll: one F8 for the drag: %d long (%d)", it.length, rec / 2 - 3);
        /* ---- slip (Ctrl) and slide (Shift): a clip's middle dragged ---- */
        sl_in = it.in;
        sl_len = it.length;
        wr = re_project_length(re_test_project());
        ctrl_key = 1;
        next(5130);
        b[0] = W[1].box[0] - W[1].scroll_x + 16 + (int) (it.length / 2 * tl_scale);
        b[1] = W[1].box[3] - TL_V1_TOP - 80;
        b[2] = 0x40; b[3] = TL; b[4] = -1;
        return 6;
    }
    case 5130:
        ptr[0] = W[1].box[0] - W[1].scroll_x + 16 + (int) ((sl_len / 2 - 4) * tl_scale);
        ptr[1] = W[1].box[3] - 100;
        next(5131);
        return script(b, mask);
    case 5131: {
        re_item it;
        re_project_item(re_test_project(), 0, &it);
        if (it.in == sl_in + 4 && !re_test_busy()) {
            CHECK(it.length == sl_len && it.start == 0 && re_project_length(re_test_project()) == wr,
                  "slip (Ctrl-drag): %d long (%d), the project %d (%d)", it.length, sl_len,
                  re_project_length(re_test_project()), wr);
            ctrl_key = 0;
            next(5132);
            return 7; /* the drag ends */
        }
        if (fake_cs - phase_cs > 100)
            fail_quit("slip: a Ctrl-drag 4 frames left: in %d, not %d", it.in, sl_in + 4);
        return nulls ? 0 : (fail_quit("null events masked while slipping"), 0);
    }
    case 5132:
        if (nulls)
            return 0;
        next(5133);
        return key_to(b, TL, 0x188); /* F8 */
    case 5133: {
        if (nulls)
            return 0;
        re_item it, one;
        re_project_item(re_test_project(), 0, &it);
        CHECK(it.in == sl_in, "slip: one F8 for the drag: in %d (%d)", it.in, sl_in);
        re_project_item(re_test_project(), 1, &one);
        CHECK(re_project_items(re_test_project()) >= 3 && !one.gap && !one.mix, "slide: no clip between two items");
        sl_in = one.in;
        sl_len = one.start; /* (its start, this time) */
        shift_key = 1;
        next(5134);
        b[0] = W[1].box[0] - W[1].scroll_x + 16 + (int) ((one.start + one.length / 2) * tl_scale);
        b[1] = W[1].box[3] - TL_V1_TOP - 80;
        b[2] = 0x40; b[3] = TL; b[4] = -1;
        return 6;
    }
    case 5134: {
        re_item one;
        re_project_item(re_test_project(), 1, &one);
        ptr[0] = W[1].box[0] - W[1].scroll_x + 16 + (int) ((sl_len + one.length / 2 + 3) * tl_scale);
        ptr[1] = W[1].box[3] - 100;
        next(5135);
        return script(b, mask);
    }
    case 5135: {
        re_item it, zero;
        re_project_item(re_test_project(), 1, &it);
        re_project_item(re_test_project(), 0, &zero);
        if (it.start == sl_len + 3 && !re_test_busy()) {
            CHECK(it.in == sl_in && zero.length == sl_len + 3 && re_project_length(re_test_project()) == wr,
                  "slide (Shift-drag): in %d (%d), the first %d long (%d), the project %d (%d)", it.in, sl_in,
                  zero.length, sl_len + 3, re_project_length(re_test_project()), wr);
            shift_key = 0;
            next(5136);
            return 7;
        }
        if (fake_cs - phase_cs > 100)
            fail_quit("slide: a Shift-drag 3 frames right: at %d, not %d", it.start, sl_len + 3);
        return nulls ? 0 : (fail_quit("null events masked while sliding"), 0);
    }
    case 5136:
        if (nulls)
            return 0;
        next(5137);
        return key_to(b, TL, 0x188); /* F8 */
    case 5137: {
        if (nulls)
            return 0;
        re_item it;
        re_project_item(re_test_project(), 1, &it);
        CHECK(it.start == sl_len, "slide: one F8 for the drag: at %d (%d)", it.start, sl_len);
        re_project_item(re_test_project(), 0, &it);
        /* ---- speed: the context menu's Speed > 200%, Reversed; F8 ---- */
        mark = it.length;
        wr = re_project_length(re_test_project());
        next(341);
        return click_tl(b, 2, 0, 2); /* Menu over the first clip */
    }
    case 341:
        if (nulls)
            return 0;
        next(342);
        b[0] = 3; b[1] = 1; b[2] = -1; /* Speed > 200% */
        return 9;
    case 342: {
        if (nulls)
            return 0;
        re_item it;
        re_project_item(re_test_project(), 0, &it);
        CHECK(it.speed == 200 && abs(it.length - (mark + 1) / 2) <= 1
                  && re_project_length(re_test_project()) == wr - mark + it.length,
              "Speed > 200%%: %d%%, %d long (from %d), the project %d", it.speed, it.length, mark,
              re_project_length(re_test_project()));
        shot("33-speed");
        next(343);
        return click_tl(b, 2, 0, 2);
    }
    case 343:
        if (nulls)
            return 0;
        next(344);
        b[0] = 3; b[1] = 8; b[2] = -1; /* Speed > Reversed */
        return 9;
    case 344: {
        if (nulls)
            return 0;
        re_item it;
        re_project_item(re_test_project(), 0, &it);
        CHECK(it.speed == -200, "Speed > Reversed: %d%%", it.speed);
        next(345);
        return key_to(b, TL, 0x188); /* F8 */
    }
    case 345: {
        if (nulls)
            return 0;
        re_item it;
        re_project_item(re_test_project(), 0, &it);
        CHECK(it.speed == 200, "Speed: F8: %d%%", it.speed);
        /* ---- render previews: Ctrl-R; each stretch's TaskWindow played by
           the script (the export made here, from the command); played from them ---- */
        render_starts = starts;
        colours_seen = 0;
        next(346);
        return key_to(b, TL, 18); /* Ctrl-R */
    }
    case 346: { /* a render started: made here; the TaskWindow's messages */
        char proj[300], outf[300];
        int h = 0, q = 0, hw = 0, in = 0, out = 0;
        char a[8][300];
        int na = child_args("export", a, 8), fast = 0;
        const char *x = na == 8 ? start_cmd : NULL;
        if (x) {
            snprintf(proj, sizeof(proj), "%s", a[0]);
            snprintf(outf, sizeof(outf), "%s", a[1]);
            h = atoi(a[2]), q = atoi(a[3]), hw = atoi(a[4]), in = atoi(a[5]), out = atoi(a[6]), fast = atoi(a[7]);
        }
        CHECK(starts == render_starts + 1 && x && q == 2 && out >= in && fast == 1,
              "render: %d started (%d before): \"%s\"", starts, render_starts, start_cmd);
        /* (the VideoCore's decoders: the editor has none open here, so the two a render wants) */
        CHECK(!strcmp(child_decoders, "h264_reelhw=2,hevc_hwdec=1"), "render: given decoders \"%s\"", child_decoders);
        if (!x)
            fail_quit("render: not started");
        re_export_settings es = {h, q, 0, "mpeg4", 1, in, out, 0, fast};
        char err[200];
        CHECK(re_export(proj, outf, &es, NULL, NULL, NULL, err, sizeof(err)) == 0, "render: frames %d-%d: %s", in, out, err);
        render_jobs++;
        render_starts = starts;
        next(347);
        memset(b, 0, 24);
        b[0] = 24; b[1] = 0x780 + render_jobs; b[2] = 80; b[4] = 0x808C2; b[5] = 0x52455056; /* TaskWindow_Ego */
        return 17;
    }
    case 347: {
        int s0, l0, m0;
        CHECK(rr_stretches(0, &s0, &l0, &m0) >= 0, "render: no stretches");
        next(348);
        memset(b, 0, 64);
        b[1] = 0x780 + render_jobs; b[2] = 81; b[4] = 0x808C1;
        b[5] = (int) strlen("progress 1 2\ndone\n");
        memcpy(&b[6], "progress 1 2\ndone\n", b[5]);
        b[0] = 24 + ((b[5] + 3) & ~3);
        return 17;
    }
    case 348:
        for (int i = 0, s0, l0, m0, st; (st = rr_stretches(i, &s0, &l0, &m0)) >= 0; i++)
            render_progress_seen |= st == 2 && m0 == 1;
        next(349);
        memset(b, 0, 24);
        b[0] = 20; b[1] = 0x780 + render_jobs; b[2] = 82; b[4] = 0x808C3; /* TaskWindow_Morio */
        return 17;
    case 349:
        CHECK(re_test_renders() == render_jobs, "render: %d previews kept after %d jobs", re_test_renders(), render_jobs);
        if (starts > render_starts && render_jobs < 20) { /* (the next stretch started) */
            render_starts = starts - 1;
            next(346);
            return script(b, mask);
        }
        {
            int all = 1, n = 0;
            for (int i = 0, s0, l0, m0, st; (st = rr_stretches(i, &s0, &l0, &m0)) >= 0; i++, n++)
                all &= st == 1;
            CHECK(all && n == render_jobs && render_progress_seen, "render: %d stretches, %d rendered, all %d, progress %d",
                  n, render_jobs, all, render_progress_seen);
        }
        CHECK(colours_seen & 4, "render: the rendered stretches not drawn green");
        shot("34-rendered");
        next(350);
        return key_to(b, TL, ' '); /* play: from the previews */
    case 350:
        if (fake_cs - phase_cs < 20)
            return 0;
        CHECK(re_test_speed() != 0 && re_test_previews_playing(), "render: playing from the previews: %d",
              re_test_previews_playing());
        next(351);
        return key_to(b, TL, ' ');
    case 351:
        if (nulls)
            return 0;
        CHECK(!re_test_previews_playing(), "render: stopped, still the previews");
        next(352);
        return key_to(b, TL, ' ');
    case 352: /* an edit while playing: the project again */
        if (fake_cs - phase_cs < 10)
            return 0;
        next(353);
        return key_to(b, TL, 's');
    case 353:
        CHECK(!re_test_previews_playing(), "render: edited while playing, still the previews");
        next(354);
        return key_to(b, TL, ' ');
    case 354:
        if (nulls)
            return 0;
        /* ---- proxies: a big clip dropped at the end; its proxy's TaskWindow
           played by the script (made here, from the command); used; View >
           Use proxies off and on ---- */
        proxy_starts = starts;
        next(355);
        data_load(b, TL, W[1].box[0] - W[1].scroll_x + 16 + (int) ((re_project_length(re_test_project()) + 5) * tl_scale),
                  0xBF6, clip4);
        b[8] = W[1].box[3] - TL_V1_TOP - 48;
        return 17;
    case 355: {
        if (nulls)
            return 0;
        char file[300], outf[300];
        int hw = -1;
        char a[4][300];
        int na = child_args("proxy", a, 4);
        const char *x = na == 3 ? start_cmd : NULL;
        if (x) {
            snprintf(file, sizeof(file), "%s", a[0]);
            snprintf(outf, sizeof(outf), "%s", a[1]);
            hw = atoi(a[2]);
        }
        CHECK(starts == proxy_starts + 1 && x
                  && strstr(file, "big.mp4") && strstr(re_test_tl_title(), "making proxies"),
              "proxy: %d started (%d before): \"%s\"; the Timeline \"%s\"", starts, proxy_starts, start_cmd,
              re_test_tl_title());
        if (!x)
            fail_quit("proxy: not started");
        CHECK(!strcmp(child_decoders, "h264_reelhw=1,hevc_hwdec=1") && !strcmp(re_test_own_decoders(), "h264_reelhw=1,hevc_hwdec=0"),
              "proxy: given decoders \"%s\", the editor's own \"%s\"", child_decoders, re_test_own_decoders());
        char err[200];
        CHECK(re_export_proxy(file, outf, 0, NULL, NULL, NULL, err, sizeof(err)) == 0, "proxy: %s", err);
        snprintf(proxy_made, sizeof(proxy_made), "%s", outf);
        next(356);
        memset(b, 0, 24);
        b[0] = 24; b[1] = 0x790; b[2] = 90; b[4] = 0x808C2; b[5] = 0x52455058; /* TaskWindow_Ego */
        return 17;
    }
    case 356:
        next(357);
        memset(b, 0, 64);
        b[1] = 0x790; b[2] = 91; b[4] = 0x808C1;
        b[5] = (int) strlen("done\n");
        memcpy(&b[6], "done\n", b[5]);
        b[0] = 24 + ((b[5] + 3) & ~3);
        return 17;
    case 357:
        next(358);
        memset(b, 0, 24);
        b[0] = 20; b[1] = 0x790; b[2] = 92; b[4] = 0x808C3; /* TaskWindow_Morio */
        return 17;
    case 358: {
        if (nulls)
            return 0;
        int i = big_item();
        const char *f = i >= 0 ? re_project_item_file(re_test_project(), i) : NULL;
        CHECK(f && !strcmp(f, proxy_made) && !strcmp(re_test_tl_title(), "Timeline") && starts == proxy_starts + 1,
              "proxy: the clip's file %s (%s), the Timeline \"%s\"", f ? f : "-", proxy_made, re_test_tl_title());
        CHECK(!re_test_own_decoders()[0], "proxy: ended, the editor's own limit still \"%s\"", re_test_own_decoders());
        shot("35-proxy");
        next(359);
        b[0] = W[0].box[0] + 50; b[1] = W[0].box[3] - 50; b[2] = 2; b[3] = VIEWER; b[4] = -1;
        return 6; /* Menu */
    }
    case 359:
        next(360);
        b[0] = 3; b[1] = 7; b[2] = -1; /* View > Use proxies: off */
        return 9;
    case 360: {
        if (nulls)
            return 0;
        int i = big_item();
        const char *f = i >= 0 ? re_project_item_file(re_test_project(), i) : NULL;
        CHECK(f && strstr(f, "big.mp4"), "proxy: off: the clip's file %s", f ? f : "-");
        next(361);
        b[0] = W[0].box[0] + 50; b[1] = W[0].box[3] - 50; b[2] = 2; b[3] = VIEWER; b[4] = -1;
        return 6;
    }
    case 361:
        next(362);
        b[0] = 3; b[1] = 7; b[2] = -1; /* on */
        return 9;
    case 362: {
        if (nulls)
            return 0;
        int i = big_item();
        const char *f = i >= 0 ? re_project_item_file(re_test_project(), i) : NULL;
        CHECK(f && !strcmp(f, proxy_made) && starts == proxy_starts + 1 && !strstr(re_test_tl_title(), "making"),
              "proxy: on again: the clip's file %s, %d started (one: no second proxy of it), the Timeline \"%s\"",
              f ? f : "-", starts - proxy_starts, re_test_tl_title());
        /* a clip whose name has spaces, wanting a proxy: its TaskWindow given its whole name; it says nothing
           for 90 s (stuck): stopped, the clip's own file kept */
        CHECK(system("cp big.mp4 'big copy - two.mp4'") == 0, "proxy: no copy of big.mp4");
        proxy_starts = starts;
        moritas_sent = 0;
        next(5010);
        data_load(b, TL, W[1].box[0] - W[1].scroll_x + 16 + (int) ((re_project_length(re_test_project()) + 5) * tl_scale),
                  0xBF6, "big copy - two.mp4");
        b[8] = W[1].box[3] - TL_V1_TOP - 48;
        return 17;
    }
    case 5010: {
        if (nulls)
            return 0;
        char a[4][300];
        int na = child_args("proxy", a, 4);
        CHECK(starts == proxy_starts + 1 && na == 3 && strstr(a[0], "big copy - two.mp4") && strstr(re_test_tl_title(), "making"),
              "proxy: a name with spaces: %d started, %d arguments (%s), the Timeline \"%s\"", starts - proxy_starts, na,
              na > 0 ? a[0] : "-", re_test_tl_title());
        next(5011);
        memset(b, 0, 24);
        b[0] = 24; b[1] = 0x791; b[2] = 93; b[4] = 0x808C2; b[5] = 0x52455058; /* TaskWindow_Ego, then nothing */
        return 17;
    }
    case 5011:
        if (!moritas_sent && fake_cs - phase_cs < 12000)
            return 0; /* (time going by: the editor's watch, a null event every 2 s) */
        CHECK(moritas_sent == 1 && fake_cs - phase_cs >= 9000, "proxy: stuck 90 s: %d killed after %d s", moritas_sent,
              (fake_cs - phase_cs) / 100);
        next(5012);
        memset(b, 0, 24);
        b[0] = 20; b[1] = 0x791; b[2] = 94; b[4] = 0x808C3; /* TaskWindow_Morio */
        return 17;
    case 5012:
        if (nulls)
            return 0;
        CHECK(!strstr(re_test_tl_title(), "making"), "proxy: stuck, stopped: the Timeline \"%s\"", re_test_tl_title());
        /* ---- an export while a proxy is being made: the proxy stopped first (the VideoCore's encoder
           can't be shared), the export started once it has ended, the proxy made again after ---- */
        CHECK(system("cp big.mp4 'big copy - three.mp4'") == 0, "export and proxy: no copy of big.mp4");
        proxy_starts = starts;
        moritas_sent = 0;
        next(5020);
        data_load(b, TL, W[1].box[0] - W[1].scroll_x + 16 + (int) ((re_project_length(re_test_project()) + 5) * tl_scale),
                  0xBF6, "big copy - three.mp4");
        b[8] = W[1].box[3] - TL_V1_TOP - 48;
        return 17;
    case 5020: {
        if (nulls)
            return 0;
        char a[4][300];
        int na = child_args("proxy", a, 4);
        CHECK(starts == proxy_starts + 1 && na == 3 && strstr(a[0], "big copy - three.mp4"),
              "export and proxy: the proxy not started (%d)", starts - proxy_starts);
        int r = re_test_export_start("ADFS::Disc.$.While/mp4");
        CHECK(r == 0 && starts == proxy_starts + 1 && re_test_export_waiting() && ex_busy(),
              "export and proxy: the export started beside the proxy (%d started, waiting %d)", starts - proxy_starts,
              re_test_export_waiting());
        next(5021);
        memset(b, 0, 24); /* (the proxy says who it is: stopped then) */
        b[0] = 24; b[1] = 0x792; b[2] = 95; b[4] = 0x808C2; b[5] = 0x52455058;
        return 17;
    }
    case 5021:
        CHECK(moritas_sent == 1, "export and proxy: the proxy not stopped (%d)", moritas_sent);
        next(5022);
        memset(b, 0, 24);
        b[0] = 20; b[1] = 0x792; b[2] = 96; b[4] = 0x808C3; /* its TaskWindow_Morio */
        return 17;
    case 5022: {
        if (nulls && starts == proxy_starts + 1 && fake_cs - phase_cs < 1000)
            return 0; /* (the export started at the next watch) */
        char a[8][300];
        int na = child_args("export", a, 8);
        CHECK(starts == proxy_starts + 2 && na == 5 && !re_test_export_waiting()
                  && !strcmp(child_decoders, "h264_reelhw=2,hevc_hwdec=1"),
              "export and proxy: the export not started once the proxy stopped (%d started, %d arguments, \"%s\")",
              starts - proxy_starts, na, child_decoders);
        next(5023);
        memset(b, 0, 24);
        b[0] = 24; b[1] = 0x793; b[2] = 97; b[4] = 0x808C2; b[5] = 0x52454558; /* the export's TaskWindow_Ego */
        return 17;
    }
    case 5023:
        if (fake_cs - phase_cs < 600)
            return 0; /* (time going by: no proxy started beside the export) */
        CHECK(starts == proxy_starts + 2, "export and proxy: a proxy started beside the export");
        next(5024);
        memset(b, 0, 24);
        b[0] = 20; b[1] = 0x793; b[2] = 98; b[4] = 0x808C3; /* the export's TaskWindow_Morio */
        return 17;
    case 5024: {
        if (nulls && starts == proxy_starts + 2 && fake_cs - phase_cs < 1000)
            return 0; /* (the proxy started again at the next watch) */
        char a[4][300];
        int na = child_args("proxy", a, 4);
        CHECK(starts == proxy_starts + 3 && na == 3 && strstr(a[0], "big copy - three.mp4"),
              "export and proxy: the proxy not made again after the export (%d started)", starts - proxy_starts);
        next(5025);
        memset(b, 0, 24);
        b[0] = 20; b[1] = 0x794; b[2] = 99; b[4] = 0x808C3; /* (it ends, never having said who it was: given up) */
        return 17;
    }
    case 5025:
        if (nulls)
            return 0;
        next(45);
        return key_to(b, TL, 0x18D);
    /* ---- the Export window's Format and Preset: the sound alone as a WAV (its name's ending, Size shaded,
       the TaskWindow given "-format wav" and no decoders, the filetype WAV's); a preset sets all three;
       File > Save frame as PNG and as a sprite: the frame under the playhead at the project's size ---- */
    case 5030:
        if (nulls)
            return 0;
        CHECK(W[6].open, "Ctrl-E: no Export window");
        mark = menus;
        next(5031);
        b[0] = W[6].box[0] + 200; b[1] = W[6].box[3] - 290; b[2] = 4; b[3] = EXPW; b[4] = 12; /* Format */
        return 6;
    case 5031:
        CHECK(menus == mark + 1, "the export's Format button gave no menu");
        next(5032);
        b[0] = 1; b[1] = -1; /* WAV sound */
        return 9;
    case 5032: {
        const char *nm = re_test_export_name();
        int f, s, q;
        re_test_export_choices(&f, &s, &q);
        CHECK(f == 1 && strlen(nm) > 4 && !strcmp(nm + strlen(nm) - 4, "/wav"), "Format > WAV: %d, \"%s\"", f, nm);
        shot("36-export-sound");
        mark = menus;
        b[0] = W[6].box[0] + 200; b[1] = W[6].box[3] - 354; b[2] = 4; b[3] = EXPW; b[4] = 3; /* Size: shaded */
        next(5033);
        return 6;
    }
    case 5033:
        CHECK(menus == mark, "Size gave a menu for the sound alone");
        snprintf(re_test_export_name(), 256, "ADFS::Disc.$.The Sound/wav");
        mark2_reports = other_types;
        next(5034);
        b[0] = W[6].box[2] - 50; b[1] = W[6].box[1] + 40; b[2] = 4; b[3] = EXPW; b[4] = 8; /* Export */
        return 6;
    case 5034: {
        char a[8][300];
        int n = child_args("export", a, 8);
        CHECK(n == 6 && !strcmp(a[0], "-format wav") && !strcmp(a[2], "ADFS::Disc.$.The Sound/wav")
                  && !strncmp(child_decoders, "h264_reelhw=0,", 13),
              "Export, WAV: %d arguments (%s, %s), decoders \"%s\"", n, n > 0 ? a[0] : "-", n > 2 ? a[2] : "-",
              child_decoders);
        next(5035);
        memset(b, 0, 24);
        b[0] = 24; b[1] = 0x7A0; b[2] = 100; b[4] = 0x808C2; b[5] = 0x52454558; /* TaskWindow_Ego */
        return 17;
    }
    case 5035:
        next(5036);
        memset(b, 0, 64);
        b[1] = 0x7A0; b[2] = 101; b[4] = 0x808C1;
        b[5] = (int) strlen("done\n");
        memcpy(&b[6], "done\n", b[5]);
        b[0] = 24 + ((b[5] + 3) & ~3);
        return 17;
    case 5036:
        next(5037);
        memset(b, 0, 24);
        b[0] = 20; b[1] = 0x7A0; b[2] = 102; b[4] = 0x808C3; /* TaskWindow_Morio */
        return 17;
    case 5037:
        CHECK(other_types == mark2_reports + 1 && other_type == 0xFB1 && !strcmp(other_type_path, "ADFS::Disc.$.The Sound/wav")
                  && !strcmp(re_test_export_status(), "Exported: The Sound/wav"),
              "the sound exported: %d types set (&%X, %s), \"%s\"", other_types - mark2_reports, other_type,
              other_type_path, re_test_export_status());
        mark = menus;
        next(5038);
        b[0] = W[6].box[0] + 200; b[1] = W[6].box[3] - 226; b[2] = 4; b[3] = EXPW; b[4] = 10; /* Preset */
        return 6;
    case 5038:
        CHECK(menus == mark + 1, "the export's Preset button gave no menu");
        next(5039);
        b[0] = 0; b[1] = -1; /* YouTube (1080p) */
        return 9;
    case 5039: {
        const char *nm = re_test_export_name();
        int f, s, q;
        re_test_export_choices(&f, &s, &q);
        CHECK(f == 0 && s == 1 && q == 2 && !strcmp(nm + strlen(nm) - 4, "/mp4"),
              "Preset > YouTube: format %d, size %d, quality %d, \"%s\"", f, s, q, nm);
        next(5040);
        b[0] = 4; b[1] = -1; /* Podcast (MP3) */
        return 9;
    }
    case 5040: {
        const char *nm = re_test_export_name();
        int f, s, q;
        re_test_export_choices(&f, &s, &q);
        CHECK(f == 2 && q == 1 && !strcmp(nm + strlen(nm) - 4, "/mp3"), "Preset > Podcast: format %d, quality %d, \"%s\"",
              f, q, nm);
        next(5180);
        b[0] = 6; b[1] = -1; /* Animated GIF (480p) */
        return 9;
    }
    case 5180: {
        const char *nm = re_test_export_name();
        int f, s, q;
        re_test_export_choices(&f, &s, &q);
        CHECK(f == RE_EXPORT_GIF && s == 3 && !strcmp(nm + strlen(nm) - 4, "/gif"),
              "Preset > Animated GIF: format %d, size %d, \"%s\"", f, s, nm);
        mark = menus;
        next(5186);
        b[0] = W[6].box[0] + 600; b[1] = W[6].box[3] - 354; b[2] = 4; b[3] = EXPW; b[4] = 5; /* Quality: shaded */
        return 6;
    }
    case 5186: {
        CHECK(menus == mark, "Quality gave a menu for a GIF");
        snprintf(re_test_export_name(), 256, "ADFS::Disc.$.Loop/gif");
        mark2_reports = other_types;
        next(5181);
        b[0] = W[6].box[2] - 50; b[1] = W[6].box[1] + 40; b[2] = 4; b[3] = EXPW; b[4] = 8; /* Export */
        return 6;
    }
    case 5181: {
        char a[8][300];
        int n = child_args("export", a, 8);
        CHECK(n == 6 && !strcmp(a[0], "-format gif") && !strcmp(a[2], "ADFS::Disc.$.Loop/gif") && !strcmp(a[3], "480")
                  && strncmp(child_decoders, "h264_reelhw=0,", 13),
              "Export, GIF: %d arguments (%s, %s, %s), decoders \"%s\"", n, n > 0 ? a[0] : "-", n > 2 ? a[2] : "-",
              n > 3 ? a[3] : "-", child_decoders);
        next(5182);
        memset(b, 0, 24);
        b[0] = 24; b[1] = 0x7A0; b[2] = 100; b[4] = 0x808C2; b[5] = 0x52454558; /* TaskWindow_Ego */
        return 17;
    }
    case 5182: { /* (and the VideoCore's encoder stopped part way, libx264 carrying on: a restart asked for) */
        static const char said[] = RE_EXPORT_STALLED ": restart the Pi before the next export\ndone\n";
        next(5183);
        memset(b, 0, 24 + sizeof(said) + 4);
        b[1] = 0x7A0; b[2] = 101; b[4] = 0x808C1;
        b[5] = (int) strlen(said);
        memcpy(&b[6], said, b[5]);
        b[0] = 24 + ((b[5] + 3) & ~3);
        reports_mark = reports;
        return 17;
    }
    case 5183:
        next(5184);
        memset(b, 0, 24);
        b[0] = 20; b[1] = 0x7A0; b[2] = 102; b[4] = 0x808C3; /* TaskWindow_Morio */
        return 17;
    case 5184:
        CHECK(other_types == mark2_reports + 1 && other_type == 0x695, "the GIF exported: %d types set (&%X)",
              other_types - mark2_reports, other_type);
        CHECK(reports == reports_mark + 1 && strstr(last_report, "restart the Pi")
                  && strstr(re_test_export_status(), "Restart the Pi"),
              "the VideoCore's encoder stopped: %d reports (\"%s\"), the status \"%s\"", reports - reports_mark,
              last_report, re_test_export_status());
        mark = menus;
        next(5185);
        b[0] = W[6].box[0] + 200; b[1] = W[6].box[3] - 226; b[2] = 4; b[3] = EXPW; b[4] = 10; /* Preset */
        return 6;
    case 5185:
        next(5041);
        b[0] = 0; b[1] = -1; /* (back to YouTube: a video, for the exports after) */
        return 9;
    case 5041:
        next(5046);
        b[0] = W[0].box[0] + 50; b[1] = W[0].box[3] - 50; b[2] = 2; b[3] = VIEWER; b[4] = -1; /* Menu */
        return 6;
    case 5046:
        mark = savebox_opens;
        mark2_reports = other_types;
        next(5042);
        b[0] = 0; b[1] = 4; b[2] = -1; /* File > Save frame as PNG */
        return 9;
    case 5042:
        CHECK(savebox_opens == mark + 1 && W[4].open && !strcmp(re_test_savebox_name(), "Frame/png"),
              "File > Save frame as PNG: the box (%d) with \"%s\"", savebox_opens - mark, re_test_savebox_name());
        snprintf(re_test_savebox_name(), 256, "%s", frame_path);
        next(5043);
        return key_to(b, SAVEB, 13);
    case 5043: {
        int w = 0, h = 0;
        mlt_profile pr = re_project_profile(re_test_project());
        CHECK(!W[4].open && other_types == mark2_reports + 1 && other_type == 0xB60
                  && re_still_open(frame_path, &w, &h) == 0 && w == pr->width && h == pr->height,
              "the frame saved as a PNG: open %d, %d types (&%X), %dx%d (the project %dx%d)", W[4].open,
              other_types - mark2_reports, other_type, w, h, pr->width, pr->height);
        remove(frame_path);
        next(5047);
        b[0] = W[0].box[0] + 50; b[1] = W[0].box[3] - 50; b[2] = 2; b[3] = VIEWER; b[4] = -1; /* Menu */
        return 6;
    }
    case 5047:
        next(5044);
        b[0] = 0; b[1] = 5; b[2] = -1; /* File > Save frame as sprite */
        return 9;
    case 5044:
        CHECK(W[4].open && !strcmp(re_test_savebox_name(), "Frame"), "File > Save frame as sprite: \"%s\"",
              re_test_savebox_name());
        snprintf(re_test_savebox_name(), 256, "%s", frame_path);
        next(5045);
        return key_to(b, SAVEB, 13);
    case 5045: {
        char names[2][13];
        mlt_profile pr = re_project_profile(re_test_project());
        uint8_t *px = NULL;
        int w = 0, h = 0;
        int n = re_sprites_names(frame_path, names, 2);
        CHECK(other_type == 0xFF9 && n == 1 && !re_sprite_rgba(frame_path, 0, &px, &w, &h) && w == pr->width
                  && h == pr->height,
              "the frame saved as a sprite: &%X, %d sprites, %dx%d", other_type, n, w, h);
        free(px);
        remove(frame_path);
        /* File > Save subtitles as SRT: refused with no titles (the titles there taken off for it); then with one */
        mark = reports;
        mark2_reports = re_project_overlays(re_test_project());
        re_project_begin(re_test_project());
        for (int i = re_project_overlays(re_test_project()) - 1; i >= 0; i--) {
            re_overlay o;
            if (!re_project_overlay(re_test_project(), i, &o) && o.title)
                re_project_overlay_remove(re_test_project(), i);
        }
        re_project_end(re_test_project());
        app_edited();
        next(5153);
        b[0] = W[0].box[0] + 50; b[1] = W[0].box[3] - 50; b[2] = 2; b[3] = VIEWER; b[4] = -1; /* Menu */
        return 6;
    }
    case 5153:
        next(5154);
        b[0] = 0; b[1] = 6; b[2] = -1; /* File > Save subtitles as SRT */
        return 9;
    case 5154: {
        CHECK(reports == mark + 1 && !W[4].open, "Save subtitles with no titles: %d reports, the box %d",
              reports - mark, W[4].open);
        re_title t;
        re_title_default(&t);
        snprintf(t.text, sizeof(t.text), "%s", "Hello there");
        re_project_title_add(re_test_project(), &t, 0, 25);
        app_edited();
        next(5155);
        b[0] = W[0].box[0] + 50; b[1] = W[0].box[3] - 50; b[2] = 2; b[3] = VIEWER; b[4] = -1; /* Menu */
        return 6;
    }
    case 5155:
        next(5156);
        b[0] = 0; b[1] = 6; b[2] = -1; /* File > Save subtitles as SRT */
        return 9;
    case 5156:
        CHECK(W[4].open && !strcmp(re_test_savebox_name(), "Subtitles/srt"), "File > Save subtitles as SRT: \"%s\"",
              re_test_savebox_name());
        snprintf(re_test_savebox_name(), 256, "%s", frame_path);
        next(5157);
        return key_to(b, SAVEB, 13);
    case 5157: {
        char got[200] = "";
        FILE *f = fopen(frame_path, "rb");
        if (f) {
            got[fread(got, 1, sizeof(got) - 1, f)] = 0;
            fclose(f);
        }
        CHECK(!W[4].open && other_type == 0xFFF && !strcmp(got, "1\r\n00:00:00,000 --> 00:00:01,000\r\nHello there\r\n\r\n"),
              "the subtitles saved: &%X, \"%s\"", other_type, got);
        remove(frame_path);
        re_project_undo(re_test_project());
        re_project_undo(re_test_project()); /* (and the titles taken off) */
        app_edited();
        CHECK(re_project_overlays(re_test_project()) == mark2_reports, "subtitles: the titles back: %d (%d)",
              re_project_overlays(re_test_project()), mark2_reports);
        next(5050);
        return key_to(b, TL, 0x18D);
    }
    case 5165:
        if (nulls)
            return 0;
        CHECK(W[8].open && re_display_window() == FULLW && W[8].box[0] == 0 && W[8].box[1] == 0 && W[8].box[2] == 3840
                  && W[8].box[3] == 2160,
              "F11: full screen open %d, the picture in &%X, at %d,%d to %d,%d", W[8].open, re_display_window(),
              W[8].box[0], W[8].box[1], W[8].box[2], W[8].box[3]);
        sl_in = re_test_position(); /* (mark is 320's) */
        next(5166);
        return key_to(b, FULLW, ' ');
    case 5166:
        if (re_test_position() < sl_in + 10 && fake_cs - phase_cs < 300)
            return 0;
        CHECK(re_test_position() >= sl_in + 10 && W[8].open, "full screen: Space played: %d from %d",
              re_test_position(), sl_in);
        next(5167);
        return key_to(b, FULLW, 27); /* Escape */
    case 5167:
        if (nulls)
            return 0;
        CHECK(!W[8].open && re_display_window() == VIEWER, "Escape: full screen still open %d, the picture in &%X",
              W[8].open, re_display_window());
        next(319);
        b[0] = W[7].box[0] + 100; b[1] = W[7].box[3] - 56 - 20; b[2] = 0x40; b[3] = CLIPW; b[4] = -1; /* a drag */
        return 6;
    /* ---- markers: M at the playhead ("Marker 1"); another a second on; [ and ] go to them; Play >
       Marker's name renames the one there; drawn on the ruler with its name; F8 undoes the name; M on one
       takes it away ---- */
    case 5050:
        if (nulls)
            return 0;
        mark = re_test_position();
        next(5051);
        return key_to(b, TL, 'm');
    case 5051: {
        re_marker mk = {0};
        CHECK(re_project_markers(re_test_project()) == 1 && !re_project_marker(re_test_project(), 0, &mk)
                  && mk.frame == mark && !strcmp(mk.text, "Marker 1") && strstr(re_test_title(), " *"),
              "M: %d markers, \"%s\" at %d (the playhead %d), title \"%s\"", re_project_markers(re_test_project()),
              mk.text, mk.frame, mark, re_test_title());
        next(5052);
        return key_to(b, TL, 0x19D); /* Shift-Right: a second on */
    }
    case 5052:
        if (nulls)
            return 0;
        mark2_reports = re_test_position();
        next(5053);
        return key_to(b, TL, 'M');
    case 5053:
        CHECK(re_project_markers(re_test_project()) == 2, "M again: %d markers", re_project_markers(re_test_project()));
        next(5054);
        return key_to(b, TL, '[');
    case 5054:
        if (nulls)
            return 0;
        CHECK(re_test_position() == mark, "[: at %d, not the first marker's %d", re_test_position(), mark);
        next(5055);
        return key_to(b, TL, ']');
    case 5055:
        if (nulls)
            return 0;
        CHECK(re_test_position() == mark2_reports, "]: at %d, not the second marker's %d", re_test_position(),
              mark2_reports);
        next(5063);
        return click_tl(b, mark2_reports - 1, 1, 0x400); /* (the ruler a frame before it: snapped to it) */
    case 5063:
        if (nulls)
            return 0;
        CHECK(re_test_position() == mark2_reports, "snapping: the ruler a frame from a marker gave %d, not its %d",
              re_test_position(), mark2_reports);
        next(5056);
        b[0] = W[0].box[0] + 50; b[1] = W[0].box[3] - 50; b[2] = 2; b[3] = VIEWER; b[4] = -1; /* Menu */
        return 6;
    case 5056:
        CHECK(!strcmp(re_test_marker_name(), "Marker 2"), "Play > Marker's name shows \"%s\"", re_test_marker_name());
        snprintf(re_test_marker_name(), 64, "Opening");
        next(5057);
        b[0] = 2; b[1] = 12; b[2] = 0; b[3] = -1; /* (typed, Return) */
        return 9;
    case 5057: {
        re_marker mk = {0};
        re_project_marker(re_test_project(), 1, &mk);
        CHECK(!strcmp(mk.text, "Opening"), "Marker's name: \"%s\"", mk.text);
        all_text[0] = 0;
        colours_seen = 0;
        snprintf(watch_text, sizeof(watch_text), "Opening");
        watch_x = tc_x = -99999;
        next(5058);
        b[0] = TL;
        return 1;
    }
    case 5058: {
        CHECK((colours_seen & 8) && strstr(all_text, "Opening"), "the markers not drawn on the ruler (\"%.200s\")",
              all_text);
        /* (the playhead's on it: its name after the timecode, not under it) */
        CHECK(tc_x > -99999 && watch_x >= tc_x + 11 * 16, "a marker's name under the playhead's timecode: at %d, it at %d",
              watch_x, tc_x);
        watch_text[0] = 0;
        shot("37-markers");
        next(5059);
        return key_to(b, TL, 0x188); /* F8 */
    }
    case 5059: {
        if (nulls)
            return 0;
        re_marker mk = {0};
        re_project_marker(re_test_project(), 1, &mk);
        CHECK(!strcmp(mk.text, "Marker 2"), "F8: the marker's name \"%s\" (not undone)", mk.text);
        next(5060);
        return key_to(b, TL, 'm');
    }
    case 5060:
        CHECK(re_project_markers(re_test_project()) == 1, "M on a marker: %d left", re_project_markers(re_test_project()));
        next(5061);
        return key_to(b, TL, '[');
    case 5061:
        if (nulls)
            return 0;
        next(5062);
        return key_to(b, TL, 'm');
    case 5062:
        CHECK(re_project_markers(re_test_project()) == 0, "M on the first: %d left", re_project_markers(re_test_project()));
        next(5070);
        return key_to(b, TL, 0x18D);
    /* ---- the pointer over the Timeline: four arrows over a clip's middle (a move), two at its end (a
       trim), ][ with Ctrl (a roll), the Wimp's on the ruler and once it has left; nulls asked for while
       it's over; dragging near the right edge scrolls ---- */
    case 5070: {
        if (nulls)
            return 0;
        re_item it;
        re_project_item(re_test_project(), 1, &it); /* (the second clip: 29 frames, a clip after it) */
        mark = it.start + it.length;      /* (its end) */
        mark2_reports = it.start + it.length / 2;
        ptr[0] = W[1].box[0] - W[1].scroll_x + 16 + (int) (mark2_reports * tl_scale);
        ptr[1] = W[1].box[3] - TL_V1_TOP - 48; ptr[2] = 0; ptr[3] = TL; ptr[4] = -1;
        next(5071);
        memset(b, 0, 24);
        b[0] = TL;
        return 5; /* Pointer_Entering_Window */
    }
    case 5071:
        if (!nulls)
            return fail_quit("over the Timeline: no null events"), 0;
        if (re_test_pointer() != PTR_MOVE && fake_cs - phase_cs < 50)
            return 0;
        CHECK(re_test_pointer() == PTR_MOVE && pointer_shape == 2 && pointers_defined > 0,
              "over a clip's middle: shape %d (OS_Byte 106 %d, %d defined) layout %s mid %d scale %g", re_test_pointer(), pointer_shape,
              pointers_defined, layout(), mark2_reports, tl_scale);
        shift_key = 1; /* (a slide) */
        next(5138);
        return 0;
    case 5138:
        if (re_test_pointer() != PTR_ROLL && fake_cs - phase_cs < 50)
            return 0;
        CHECK(re_test_pointer() == PTR_ROLL, "over a clip's middle with Shift: shape %d", re_test_pointer());
        shift_key = 0;
        ptr[0] = W[1].box[0] - W[1].scroll_x + 16 + (int) (mark * tl_scale) - 3;
        next(5072);
        return 0;
    case 5072:
        if (re_test_pointer() != PTR_TRIM && fake_cs - phase_cs < 50)
            return 0;
        CHECK(re_test_pointer() == PTR_TRIM && pointer_shape == 2, "over a clip's end: shape %d", re_test_pointer());
        ctrl_key = 1;
        next(5073);
        return 0;
    case 5073:
        if (re_test_pointer() != PTR_ROLL && fake_cs - phase_cs < 50)
            return 0;
        CHECK(re_test_pointer() == PTR_ROLL, "over a clip's end with Ctrl: shape %d", re_test_pointer());
        ctrl_key = 0;
        ptr[1] = W[1].box[3] - 10; /* (the ruler) */
        next(5074);
        return 0;
    case 5074:
        if (re_test_pointer() != PTR_DEFAULT && fake_cs - phase_cs < 50)
            return 0;
        CHECK(re_test_pointer() == PTR_DEFAULT && pointer_shape == 1, "over the ruler: shape %d (%d)", re_test_pointer(),
              pointer_shape);
        ptr[1] = W[1].box[3] - TL_V1_TOP - 48;
        ptr[0] = W[1].box[0] - W[1].scroll_x + 16 + (int) (mark2_reports * tl_scale);
        next(5075);
        return 0;
    case 5075:
        if (re_test_pointer() != PTR_MOVE && fake_cs - phase_cs < 50)
            return 0;
        next(5076);
        memset(b, 0, 24);
        b[0] = TL;
        return 4; /* Pointer_Leaving_Window */
    case 5076:
        CHECK(re_test_pointer() == PTR_DEFAULT && pointer_shape == 1, "left the Timeline: shape %d (%d)", re_test_pointer(),
              pointer_shape);
        mark = 0;
        next(5077);
        return key_to(b, TL, '+'); /* (zoomed in three times: more than the window shows) */
    case 5077:
        if (nulls)
            return 0;
        if (++mark < 3)
            return key_to(b, TL, '+');
        mark = W[1].scroll_x;
        snprintf(saved_layout, sizeof(saved_layout), "%s", layout());
        next(5078);
        tl_scale = 64; /* (a clip moved: the second's middle, held near the right edge; the playhead stays) */
        click_tl(b, mark2_reports, 0, 0x40);
        tl_scale = 8;
        ptr[0] = b[0]; ptr[1] = b[1];
        return 6;
    case 5078:
        ptr[0] = W[1].box[2] - 10;
        if (fake_cs - phase_cs < 100)
            return 0;
        CHECK(W[1].scroll_x > mark + 100 && re_test_position() > 0, "dragging at the right edge: scrolled %d to %d, at %d (box %d-%d, layout %s, len %d)",
              mark, W[1].scroll_x, re_test_position(), W[1].box[0], W[1].box[2], layout(), re_project_length(re_test_project()));
        next(5079);
        return 7; /* the drag ends */
    case 5079:
        if (nulls)
            return 0;
        next(5081);
        return key_to(b, TL, 0x188); /* F8: the move undone */
    case 5081:
        if (nulls)
            return 0;
        CHECK(!strcmp(layout(), saved_layout), "the move undone: %s, not %s", layout(), saved_layout);
        mark = 0;
        next(5080);
        return key_to(b, TL, '-');
    case 5080:
        if (nulls)
            return 0;
        if (++mark < 3)
            return key_to(b, TL, '-');
        next(5090);
        return key_to(b, TL, 0x18D);
    /* ---- an overlay dragged in the Viewer: moved to the picture's top left ("Where dragged"), F8; its
       corner dragged (a rubber box): its size; the pointer over it and its corner; a click selects it ---- */
    case 5090: {
        if (nulls)
            return 0;
        mark = re_project_overlay_add(re_test_project(), "full.png", re_test_position(), 25);
        CHECK(mark >= 0 && re_project_overlay_set(re_test_project(), mark, RE_PLACE_CENTRE, 50, -1),
              "viewer drag: no overlay added (%d)", mark);
        re_overlay o;
        re_project_overlay(re_test_project(), mark, &o);
        next(5091);
        return click_tl(b, o.start + 5, 1, 0x400); /* (the playhead on it: the ruler) */
    }
    case 5091: {
        if (nulls)
            return 0;
        pic_box pr;
        CHECK(app_picture_box(&pr), "viewer drag: no picture box");
        mark2_reports = drags;
        next(5092);
        b[0] = (pr.x0 + pr.x1) / 2; b[1] = (pr.y0 + pr.y1) / 2; b[2] = 0x40; b[3] = VIEWER; b[4] = -1;
        return 6; /* a drag on the overlay, in the middle of the picture */
    }
    case 5092: {
        pic_box pr;
        app_picture_box(&pr);
        int pw = pr.x1 - pr.x0, ph = pr.y1 - pr.y0;
        CHECK(drags == mark2_reports + 1 && last_drag[1] == 7 && last_drag[6] == pr.x0 && last_drag[9] == pr.y1 - 1
                  && re_test_ov_selected() == mark,
              "viewer drag: Wimp_DragBox %d (type %d, kept to %d..%d, %d..%d), selected %d", drags - mark2_reports,
              last_drag[1], last_drag[6], last_drag[8], last_drag[7], last_drag[9], re_test_ov_selected());
        next(5140);
        /* the pointer a quarter of the picture to the left and up (the overlay, half the size, in the middle: to the
           top left), a null event */
        ptr[0] = (pr.x0 + pr.x1) / 2 - pw / 4; ptr[1] = (pr.y0 + pr.y1) / 2 + ph / 4; ptr[2] = 0; ptr[3] = VIEWER;
        ptr[4] = -1;
        return 0;
    }
    case 5140: { /* (followed as it goes: there already) */
        re_overlay o;
        re_project_overlay(re_test_project(), mark, &o);
        CHECK(o.place == RE_PLACE_FREE && o.x <= 2 && o.y <= 2, "viewer drag: followed: place %d at %d,%d", o.place,
              o.x, o.y);
        next(5093);
        memset(b, 0, 16);
        return 7; /* (the drag's end: where the pointer is) */
    }
    case 5093: {
        if (nulls)
            return 0;
        re_overlay o;
        re_project_overlay(re_test_project(), mark, &o);
        CHECK(o.place == RE_PLACE_FREE && o.x <= 2 && o.y <= 2 && o.size == 50,
              "viewer drag: moved: place %d at %d,%d size %d", o.place, o.x, o.y, o.size);
        shot("38-overlay-dragged");
        next(5094);
        return key_to(b, TL, 0x188); /* F8 */
    }
    case 5094: {
        if (nulls)
            return 0;
        re_overlay o;
        re_project_overlay(re_test_project(), mark, &o);
        CHECK(o.place == RE_PLACE_CENTRE, "viewer drag: F8: place %d", o.place);
        pic_box pr;
        app_picture_box(&pr);
        int pw = pr.x1 - pr.x0, ph = pr.y1 - pr.y0;
        next(5095);
        b[0] = pr.x0 + pw * 3 / 4 - 8; b[1] = pr.y0 + ph / 4 + 8; b[2] = 0x40; b[3] = VIEWER; b[4] = -1;
        return 6; /* a drag at its bottom right corner */
    }
    case 5095: {
        pic_box pr;
        app_picture_box(&pr);
        int pw = pr.x1 - pr.x0, ph = pr.y1 - pr.y0;
        CHECK(last_drag[1] == 7, "viewer drag: the corner: Wimp_DragBox type %d", last_drag[1]);
        next(5096);
        /* the pointer 60% across and 80% down the picture from the overlay's top left (a quarter in from the
           picture's): the bigger, 80% */
        ptr[0] = pr.x0 + pw / 4 + pw * 3 / 5; ptr[1] = pr.y1 - ph / 4 - ph * 4 / 5; ptr[2] = 0; ptr[3] = VIEWER;
        ptr[4] = -1;
        memset(b, 0, 16);
        return 7;
    }
    case 5096: {
        if (nulls)
            return 0;
        re_overlay o;
        re_project_overlay(re_test_project(), mark, &o);
        CHECK(o.place == RE_PLACE_FREE && o.size >= 79 && o.size <= 81 && o.x == 200 && o.y == 200, /* (80% from 25%: kept in the frame) */
              "viewer drag: the corner: place %d, size %d, at %d,%d", o.place, o.size, o.x, o.y);
        pic_box pr;
        app_picture_box(&pr);
        ptr[0] = pr.x0 + 20; ptr[1] = pr.y1 - (pr.y1 - pr.y0) / 2; ptr[2] = 0; ptr[3] = VIEWER; ptr[4] = -1;
        next(5097);
        memset(b, 0, 24);
        b[0] = VIEWER;
        return 5; /* Pointer_Entering_Window */
    }
    case 5097:
        if (re_test_pointer() != PTR_DEFAULT && fake_cs - phase_cs < 50)
            return 0;
        CHECK(re_test_pointer() == PTR_DEFAULT, "viewer: left of the overlay: shape %d", re_test_pointer());
        { pic_box pr; app_picture_box(&pr); ptr[0] = (pr.x0 + pr.x1) / 2; }
        next(5098);
        return 0;
    case 5098:
        if (re_test_pointer() != PTR_MOVE && fake_cs - phase_cs < 50)
            return 0;
        CHECK(re_test_pointer() == PTR_MOVE, "viewer: over the overlay: shape %d", re_test_pointer());
        next(5099);
        memset(b, 0, 24);
        b[0] = VIEWER;
        return 4;
    case 5099:
        CHECK(re_test_pointer() == PTR_DEFAULT, "viewer: left: shape %d", re_test_pointer());
        re_project_overlay_remove(re_test_project(), mark);
        next(5110);
        return key_to(b, TL, 0x18D);
    /* ---- the Title window's Preset (End credits: rolled, centred) and Moves; | for a new line; made ---- */
    case 5110: { /* (the titles' track emptied, the playhead at the start: room for a title) */
        if (nulls)
            return 0;
        re_overlay o;
        for (int i = re_project_overlays(re_test_project()) - 1; i >= 0; i--)
            if (!re_project_overlay(re_test_project(), i, &o) && o.track == 3)
                re_project_overlay_remove(re_test_project(), i);
        next(5118);
        return key_to(b, TL, 0x1E); /* Home */
    }
    case 5118:
        if (nulls)
            return 0;
        next(5111);
        return key_to(b, TL, 't');
    case 5111: {
        if (nulls)
            return 0;
        CHECK(W[5].open, "T: no Title window");
        strcpy(re_test_title_line(0), "Cast|Ann");
        strcpy(re_test_title_line(1), "Crew|Bob");
        mark = menus;
        next(5112);
        b[0] = W[5].box[0] + 600; b[1] = W[5].box[3] - 350; b[2] = 4; b[3] = TITLEW; b[4] = 20; /* Preset */
        return 6;
    }
    case 5112:
        CHECK(menus == mark + 1, "the Title window's Preset gave no menu");
        next(5113);
        b[0] = 2; b[1] = -1; /* End credits */
        return 9;
    case 5113: {
        int anim, place;
        char pr[32];
        re_test_title_settings(&anim, &place, pr, sizeof(pr));
        CHECK(anim == 2 && place == RE_PLACE_CENTRE && !strcmp(pr, "End credits"),
              "Preset > End credits: moves %d, place %d, preset \"%s\"", anim, place, pr);
        shot("39-title-presets");
        mark = menus;
        next(5114);
        b[0] = W[5].box[0] + 200; b[1] = W[5].box[3] - 350; b[2] = 4; b[3] = TITLEW; b[4] = 18; /* Moves */
        return 6;
    }
    case 5114:
        CHECK(menus == mark + 1, "the Title window's Moves gave no menu");
        next(5115);
        b[0] = 1; b[1] = -1; /* Typed */
        return 9;
    case 5115: {
        int anim, place;
        char pr[32];
        re_test_title_settings(&anim, &place, pr, sizeof(pr));
        CHECK(anim == 1 && !strcmp(pr, "Custom"), "Moves > Typed: moves %d, preset \"%s\"", anim, pr);
        mark = re_project_overlays(re_test_project());
        next(5116);
        b[0] = W[5].box[2] - 50; b[1] = W[5].box[1] + 50; b[2] = 4; b[3] = TITLEW; b[4] = 16; /* Create */
        return 6;
    }
    case 5116: {
        if (nulls)
            return 0;
        re_title t;
        int i = re_test_ov_selected();
        CHECK(re_project_overlays(re_test_project()) == mark + 1 && i >= 0 && !re_project_title(re_test_project(), i, &t)
                  && t.anim == RE_TITLE_TYPE && !strcmp(t.text, "Cast\nAnn\nCrew\nBob"),
              "a typed title made: %d overlays, \"%s\", moves %d", re_project_overlays(re_test_project()) - mark,
              i >= 0 ? t.text : "", i >= 0 ? t.anim : -1);
        next(5117);
        return key_to(b, TL, 0x188); /* F8 */
    }
    case 5117:
        if (nulls)
            return 0;
        CHECK(re_project_overlays(re_test_project()) == mark, "F8: the title still there");
        {
            FILE *f = fopen("ed-subs.srt", "w");
            if (f) {
                fputs("1\n00:00:00,100 --> 00:00:00,500\nHello\n\n2\n02:00:00,000 --> 02:00:01,000\nLate\n", f);
                fclose(f);
            }
        }
        reports_mark = reports;
        next(5119);
        data_load(b, TL, W[1].box[0] + 200, 0xFFF, "ed-subs.srt"); /* subtitles dropped on the Timeline */
        return 17;
    case 5119: {
        if (nulls)
            return 0;
        re_title t = {0};
        int n = re_project_overlays(re_test_project()), found = 0;
        for (int i = 0; i < n; i++)
            if (!re_project_title(re_test_project(), i, &t) && !strcmp(t.text, "Hello"))
                found = 1;
        CHECK(n == mark + 1 && found && reports == reports_mark + 1 && strstr(last_report, "1 subtitle added")
                  && strstr(last_report, "1 was left out"),
              "subtitles dropped: %d titles (%d), %d reports \"%s\"", n - mark, found, reports - reports_mark,
              last_report);
        remove("ed-subs.srt");
        next(5120);
        return key_to(b, TL, 0x188); /* F8: one undo */
    }
    case 5120:
        if (nulls)
            return 0;
        CHECK(re_project_overlays(re_test_project()) == mark, "F8: the subtitles not undone in one");
        mark = re_project_profile(re_test_project())->width;
        mark2_reports = re_project_profile(re_test_project())->height;
        next(5121);
        b[0] = W[0].box[0] + 50; b[1] = W[0].box[3] - 50; b[2] = 2; b[3] = VIEWER; b[4] = -1; /* Menu */
        return 6;
    case 5121:
        next(5122);
        b[0] = 3; b[1] = 9; b[2] = 4; b[3] = -1; /* View > Project shape > Vertical 9:16, 720x1280 */
        return 9;
    case 5122: {
        if (nulls)
            return 0;
        mlt_profile pr = re_project_profile(re_test_project());
        pic_box pb;
        app_picture_box(&pb);
        int vw = pb.x1 - pb.x0, vh = pb.y1 - pb.y0, sh = 1080 * 2; /* (the fake screen: 1920x1080, eigen 1) */
        CHECK(pr->width == 720 && pr->height == 1280 && vh > vw && W[0].box[3] - W[0].box[1] < sh * 3 / 4,
              "View > Project shape: %dx%d, the picture %dx%d, the Viewer %d high", pr->width, pr->height, vw, vh,
              W[0].box[3] - W[0].box[1]);
        shot("38-vertical");
        re_test_shape(mark, mark2_reports); /* (as it was) */
        CHECK(re_project_ripple_all(re_test_project()), "ripple all tracks not on as standard");
        next(5123);
        b[0] = W[0].box[0] + 50; b[1] = W[0].box[3] - 50; b[2] = 2; b[3] = VIEWER; b[4] = -1; /* Menu */
        return 6;
    }
    case 5123:
        next(5124);
        b[0] = 1; b[1] = 23; b[2] = -1; /* Edit > Ripple all tracks */
        return 9;
    case 5124:
        CHECK(!re_project_ripple_all(re_test_project()), "Edit > Ripple all tracks: still on");
        next(5125);
        b[0] = W[0].box[0] + 50; b[1] = W[0].box[3] - 50; b[2] = 2; b[3] = VIEWER; b[4] = -1; /* Menu */
        return 6;
    case 5125:
        next(5126);
        b[0] = 1; b[1] = 23; b[2] = -1; /* again: on */
        return 9;
    case 5126: {
        CHECK(re_project_ripple_all(re_test_project()), "Edit > Ripple all tracks again: still off");
        /* music under the clips' sound: Edit > Duck the music under speech */
        int k = -1, i = -1;
        mark = re_project_audio_add(re_test_project(), "tone880.wav", 5, 0, &k, &i);
        mark2_reports = k * 1000 + i;
        app_edited();
        next(5127);
        b[0] = W[0].box[0] + 50; b[1] = W[0].box[3] - 50; b[2] = 2; b[3] = VIEWER; b[4] = -1; /* Menu */
        return 6;
    }
    case 5127:
        next(5128);
        b[0] = 1; b[1] = 22; b[2] = -1; /* Edit > Duck the music under speech */
        return 9;
    case 5128: {
        if (nulls)
            return 0;
        re_vkey keys[RE_VKEYS];
        int k = mark2_reports / 1000, i = mark2_reports % 1000;
        int n = re_project_vkeys(re_test_project(), RE_SOUND_AUDIO, k, i, keys, RE_VKEYS);
        int low = 0;
        for (int j = 0; j < n; j++)
            low |= keys[j].db == RE_DUCK_DB;
        CHECK(mark == 0 && n >= 2 && low, "Edit > Duck the music: %d keys, none at %d dB", n, RE_DUCK_DB);
        re_project_undo(re_test_project()); /* (the ducking, then the sound: as they were) */
        re_project_undo(re_test_project());
        app_edited();
        next(270);
        return key_to(b, TL, 0x18D);
    }
    case 45: /* the desktop shutting down: asked, Discard; the shutdown started again; quit */
        if (nulls)
            return 0;
        answer = 3;
        mark = questions;
        next(46);
        memset(b, 0, 24);
        b[0] = 20; b[1] = 0x555; b[2] = 66; b[4] = 8; /* Message_PreQuit */
        return 17;
    case 46:
        fail_quit("still polling after Discard on Message_PreQuit");
        return 0;
    default:
        fail_quit("polled after quitting");
        return 0;
    }
}

int main(int argc, char **argv)
{
    char cwd[256];
    if (argc != 5) {
        fprintf(stderr, "usage: editor_test numbered-snd.mp4 numbered.mp4 numbered.m2v big.mp4\n");
        return 2;
    }
    clip4 = argv[4];
    clip = argv[1];
    clip2 = argv[2];
    clip3 = argv[3];
    if (!getcwd(cwd, sizeof(cwd)))
        return 2;
    snprintf(typed_path, sizeof(typed_path), "%s/typed.mlt", cwd);
    snprintf(frame_path, sizeof(frame_path), "%s/frame.out", cwd);
    snprintf(dragged_path, sizeof(dragged_path), "%s/dragged", cwd); /* (no extension: as RISC OS names are) */
    remove(typed_path);
    remove(dragged_path);
    setenv("ReelEdit$Log", "editor_test.log", 1);
    scr_init();
    remove(AUTOSAVE); /* (a copy left by a run before: none) */
    int r = reeledit_main(0, NULL);
    CHECK(r == 0, "reeledit_main returned %d", r);
    CHECK(phase == 46, "the script stopped at phase %d", phase);
    FILE *left = proxy_made[0] ? fopen(proxy_made, "rb") : NULL;
    CHECK(proxy_made[0] && !left, "proxy: %s left after quitting", proxy_made);
    if (left)
        fclose(left);
    CHECK(questions == mark + 1 && prequit_acks == 1, "Message_PreQuit: %d questions, %d acknowledgements",
          questions - mark, prequit_acks);
    CHECK(key_sent == 0x1FC, "the shutdown not started again (key &%X sent)", key_sent);
    CHECK(closedown == 1, "Wimp_CloseDown not called");
    FILE *as = fopen(AUTOSAVE, "r");
    CHECK(!as, "quit: the autosaved copy left");
    if (as)
        fclose(as);
    /* ---- logging off as standard: no ReelEdit$Log, no choice; then chosen ---- */
    lg_end();
    unsetenv("ReelEdit$Log");
    remove(LOG_CHOICE);
    lg_start();
    CHECK(!lg_on(), "logging on with nothing asking for it");
    FILE *ch = fopen(LOG_CHOICE, "w");
    if (ch) {
        fputs("on\n", ch);
        fclose(ch);
    }
    lg_start();
    CHECK(lg_on(), "logging off though chosen");
    lg_end();
    remove(LOG_CHOICE);
    remove("<Wimp$ScrapDir>.ReelEditLog");
    { /* an old run's log, with logging off: deleted, not left to look like this run's */
        FILE *old = fopen("<Wimp$ScrapDir>.ReelEditLog", "w");
        if (old) {
            fputs("33093.82 Reel Edit 0.3-test10\n", old);
            fclose(old);
        }
        lg_start();
        old = fopen("<Wimp$ScrapDir>.ReelEditLog", "r");
        CHECK(!lg_on() && !old, "logging off: an old run's log left (%d)", old != NULL);
        if (old)
            fclose(old);
    }
    { /* on, but the file can't be opened: said, and not ticked */
        int was = reports;
        setenv("ReelEdit$Log", "no-such-directory/ReelEditLog", 1);
        lg_start();
        lg_said();
        CHECK(!lg_on() && reports == was + 1 && strstr(last_report, "couldn't open its log")
                  && strstr(last_report, "no-such-directory/ReelEditLog"),
              "a log that can't be opened: on %d, %d reports, \"%s\"", lg_on(), reports - was, last_report);
        lg_said();
        CHECK(reports == was + 1, "a log that can't be opened: said %d times", reports - was);
        unsetenv("ReelEdit$Log");
    }
    { /* the engine's left, right queued as RISC OS has it: right in the low halfword */
        char why[80];
        re_sound *snd = re_sound_open(48000, why, sizeof(why));
        static int16_t lr[2 * 4096];
        for (int f = 0; f < 4096; f++) {
            lr[2 * f] = 1000;
            lr[2 * f + 1] = -2000;
        }
        ssb_first_word = 0;
        re_sound_add(snd, lr, 4096);
        CHECK(snd && ssb_first_word == ((uint32_t) (uint16_t) -2000 | 1000u << 16),
              "sound: left 1000, right -2000 queued as %08x, not %08x", (unsigned) ssb_first_word,
              (unsigned) ((uint32_t) (uint16_t) -2000 | 1000u << 16));
        re_sound_close(snd);
    }
    printf("editor_test: %d polls, %d null events, %d Wimp_PollIdle, %u cs asleep; overlay %d pictures; "
           "%u bytes of sound\n", polls, null_events, idle_polls, slept, ov_displays, ssb_bytes);
    if (S.on)
        printf("editor_test: %d screenshots in %s\n", S.shots, S.dir);
    printf("editor_test: %s\n", fails ? "FAILED" : "passed");
    return fails != 0;
}
