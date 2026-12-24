/* project_test - src/project.c, the editing model, and the engine playing
 * it as it's edited.
 *
 *   project_test a.mp4 b.mp4 numbered.mp4 out.mlt
 * a.mp4 red, b.mp4 blue, numbered.mp4 frame n a grey of luma 16 + 2n; each
 * 320x180, 25 fps, 75 frames. out.mlt: written and read back.
 *
 * An empty project takes the first clip's profile; clips go at the end or
 * before/after the item at a frame; split at a frame (not at an item's
 * ends); removing ripples (or leaves a gap, which removing closes; a gap
 * at the end goes); saved as MLT XML and opened again the same; and the
 * engine, playing the project, shows each edit after re_engine_refresh.
 *
 * Part of riscos-reeledit. GPL version 2 or later.
 */
#include "engine.h"
#include "export.h"
#include "mwc.h"
#include "slices.h"
#include <framework/mlt_slices.h>
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include "project.h"
#include "meter.h"
#include "scale.h"
#include "measure.h"
#include "media.h"
#include "render.h"
#include "proxy.h"
#include "sprites.h"
#include <unistd.h>
#include "still.h"
#include <dirent.h>
#include <limits.h>
#include <math.h>
#include <sys/stat.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* (patches/mlt 0014's scaler, counted: proxies and render previews use it) */
static int fast_scaled;
int __real_mlt_fast_scale_plane(const uint8_t *src, int sw, int sh, uint8_t *dst, int dw, int dh);
int __wrap_mlt_fast_scale_plane(const uint8_t *src, int sw, int sh, uint8_t *dst, int dw, int dh)
{
    fast_scaled++;
    return __real_mlt_fast_scale_plane(src, sw, sh, dst, dw, dh);
}
extern void mlt_avformat_prefer_limit(const char *spec); /* (0020) */

static int fails;
#define CHECK(c, ...)                                                                                              \
    do {                                                                                                           \
        if (!(c)) {                                                                                                \
            fails++;                                                                                               \
            printf("FAIL %d: ", __LINE__);                                                                         \
            printf(__VA_ARGS__);                                                                                   \
            printf("\n");                                                                                          \
        }                                                                                                          \
    } while (0)

static int shown_y = -1, shown_pos = -1, shown_w, shown_h, shown_cs;
static double shown_dar;
static uint8_t shown_luma[320 * 180]; /* (the picture's luma, when it's 320x180) */
static uint8_t shown_cb[160 * 90], shown_cr[160 * 90]; /* (and its chroma) */
static unsigned shown_hash; /* (FNV-1a of the whole picture, any size) */
static void show(void *ctx, const re_picture *p)
{
    (void) ctx;
    unsigned hsh = 2166136261u;
    for (int pl = 0; pl < 3; pl++) {
        int w = pl ? (p->width + 1) / 2 : p->width, h = pl ? (p->height + 1) / 2 : p->height;
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++)
                hsh = (hsh ^ p->planes[pl][y * p->strides[pl] + x]) * 16777619u;
    }
    shown_hash = hsh;
    if (p->width == 320 && p->height == 180)
        for (int y = 0; y < 180; y++) {
            memcpy(shown_luma + y * 320, p->planes[0] + y * p->strides[0], 320);
            if (y < 90) {
                memcpy(shown_cb + y * 160, p->planes[1] + y * p->strides[1], 160);
                memcpy(shown_cr + y * 160, p->planes[2] + y * p->strides[2], 160);
            }
        }
    shown_w = p->width;
    shown_h = p->height;
    shown_cs = p->colorspace;
    shown_dar = p->dar;
    shown_y = p->planes[0][(p->height / 2) * p->strides[0] + p->width / 2];
    shown_pos = p->position;
}
static unsigned clk(void *ctx)
{
    (void) ctx;
    return 0;
}

/* items as "c75 g10 m5 c40": clips (c), gaps (g) and dissolves (m) with their lengths */
static const char *layout(re_project *p)
{
    static char s[256];
    s[0] = 0;
    for (int i = 0; i < re_project_items(p); i++) {
        re_item it;
        re_project_item(p, i, &it);
        snprintf(s + strlen(s), sizeof(s) - strlen(s), "%s%c%d", i ? " " : "", it.gap ? 'g' : it.mix ? 'm' : 'c',
                 it.length);
    }
    return s;
}

static const char *name_of(re_project *p, int i)
{
    static re_item it;
    re_project_item(p, i, &it);
    return it.name;
}

static int luma_at(re_engine *e, int frame)
{
    re_engine_seek(e, frame);
    re_engine_poll(e);
    return shown_pos == frame ? shown_y : -1;
}

/* ---- dissolves: made from the clips' spare frames or by overlapping them;
   lengthened, shortened, removed; kept through undo, saving, opening; the
   engine plays them (the picture between the two clips'), also between
   clips of different sizes */
static void dissolves(const char *a, const char *b, const char *four3, const char *out)
{
    re_engine_io io = {show, NULL, clk, NULL, 48000, 2, NULL};
    re_project *p = re_project_new();
    re_project_add(p, a, -1);
    re_project_add(p, b, -1);
    re_engine *e = re_engine_open_producer(re_project_profile(p), re_project_producer(p), 1, &io);
    int red = luma_at(e, 10), blue = luma_at(e, 100);

    /* no frames beyond the cut: overlapped, the project 25 shorter */
    CHECK(re_project_dissolve(p, 0, 25, 0) == 1 && !strcmp(layout(p), "c50 m25 c50") && re_project_length(p) == 125,
          "dissolves: overlapped: %s, %d", layout(p), re_project_length(p));
    re_item it;
    re_project_item(p, 1, &it);
    CHECK(it.mix && it.in == 0 && it.out == 24 && !strcmp(it.name, "Dissolve"), "dissolves: the item: %d %d-%d %s",
          it.mix, it.in, it.out, it.name);
    re_engine_refresh(e);
    int mid = luma_at(e, 62), first = luma_at(e, 50), last = luma_at(e, 74);
    CHECK(abs(first - red) <= 6 && abs(last - blue) <= 6 && mid > blue + 10 && mid < red - 10,
          "dissolves: played: luma %d, %d, %d (red %d, blue %d)", first, mid, last, red, blue);
    CHECK(re_project_dissolve_max(p, 1) == 25 + 49, "dissolves: the longest %d, not 74", re_project_dissolve_max(p, 1));
    CHECK(re_project_dissolve_length(p, 1, 35) == 1 && !strcmp(layout(p), "c40 m35 c40"), "dissolves: longer: %s",
          layout(p));
    CHECK(re_project_dissolve_length(p, 1, 500) == 1 && !strcmp(layout(p), "c1 m74 c1"), "dissolves: kept to the clips: %s",
          layout(p));
    CHECK(re_project_dissolve_length(p, 1, 10) == 1 && !strcmp(layout(p), "c65 m10 c65"), "dissolves: shorter: %s",
          layout(p));
    re_engine_refresh(e);
    mid = luma_at(e, 70);
    CHECK(mid > blue + 10 && mid < red - 10, "dissolves: played after resizing: luma %d", mid);

    /* what's refused: splitting it, trimming or moving into it */
    CHECK(re_project_split(p, 70) == 0, "dissolves: split inside one");
    CHECK(re_project_trim(p, 30, 1) == 0 && re_project_trim(p, 100, 0) == 0, "dissolves: Q or W into one: %s", layout(p));
    CHECK(re_project_move(p, 0, 3) == -1 && re_project_move(p, 1, 0) == -1, "dissolves: moved");
    CHECK(re_project_set_in_out(p, 0, 0, 70) == 0 && !strcmp(layout(p), "c65 m10 c65"),
          "dissolves: an end in one trimmed: %s", layout(p));

    /* undo and redo: XML again, the links made again (resizing works) */
    CHECK(re_project_undo(p) && !strcmp(layout(p), "c1 m74 c1"), "dissolves: undo: %s", layout(p));
    CHECK(re_project_redo(p) && !strcmp(layout(p), "c65 m10 c65"), "dissolves: redo: %s", layout(p));
    CHECK(re_project_dissolve_length(p, 1, 20) == 1 && !strcmp(layout(p), "c55 m20 c55"),
          "dissolves: resized after redo: %s", layout(p));

    /* saved and opened again: still a dissolve, that resizes, and is removed */
    CHECK(re_project_save(p, out) == 0, "dissolves: not saved");
    re_engine_close(e);
    re_project_close(p);
    p = re_project_open(out, 1);
    CHECK(p && !strcmp(layout(p), "c55 m20 c55"), "dissolves: opened: %s", p ? layout(p) : "-");
    if (!p)
        return;
    CHECK(re_project_dissolve_length(p, 1, 30) == 1 && !strcmp(layout(p), "c45 m30 c45"),
          "dissolves: opened, resized: %s", layout(p));
    e = re_engine_open_producer(re_project_profile(p), re_project_producer(p), 1, &io);
    mid = luma_at(e, 60);
    CHECK(mid > blue + 10 && mid < red - 10, "dissolves: opened, played: luma %d", mid);
    CHECK(re_project_remove(p, 1, 1) == 1 && !strcmp(layout(p), "c75 c75"), "dissolves: removed: %s", layout(p));

    /* from spare frames: the length kept (the first clip's after its out; then the second's before its in) */
    CHECK(re_project_set_in_out(p, 0, 0, 49) == 1 && !strcmp(layout(p), "c50 c75"), "dissolves: a trimmed: %s",
          layout(p));
    CHECK(re_project_dissolve(p, 0, 10, 0) == 1 && !strcmp(layout(p), "c50 m10 c65"),
          "dissolves: a's spare frames: %s", layout(p));
    re_engine_refresh(e);
    int at_cut = luma_at(e, 50);
    CHECK(abs(at_cut - red) <= 6, "dissolves: a's spare frames: the dissolve starts red (%d)", at_cut);
    CHECK(re_project_remove(p, 1, 1) == 1 && !strcmp(layout(p), "c50 c75"), "dissolves: removed again: %s", layout(p));
    CHECK(re_project_set_in_out(p, 0, 0, 74) == 1 && re_project_set_in_out(p, 1, 20, 74) == 1
              && !strcmp(layout(p), "c75 c55"),
          "dissolves: b trimmed: %s", layout(p));
    CHECK(re_project_dissolve(p, 0, 10, 0) == 1 && !strcmp(layout(p), "c65 m10 c55"),
          "dissolves: b's spare frames: %s", layout(p));
    /* a clip removed takes its dissolve: the other clip as it was */
    CHECK(re_project_remove(p, 0, 1) == 1 && !strcmp(layout(p), "c55"), "dissolves: the clip before removed: %s",
          layout(p));
    re_project_item(p, 0, &it);
    CHECK(it.in == 20, "dissolves: the clip left starts at %d, not 20", it.in);
    re_engine_close(e);
    re_project_close(p);

    /* clips of different sizes: played at the project's size */
    p = re_project_new();
    re_project_add(p, a, -1);
    re_project_add(p, four3, -1);
    CHECK(re_project_dissolve(p, 0, 20, 1) == 1, "dissolves: different sizes: %s", layout(p));
    e = re_engine_open_producer(re_project_profile(p), re_project_producer(p), 1, &io);
    mid = luma_at(e, 65);
    CHECK(mid > 0 && shown_w == 320 && shown_h == 180, "dissolves: different sizes: %dx%d, luma %d", shown_w, shown_h,
          mid);
    mid = luma_at(e, 90);
    CHECK(shown_w == 480 && shown_h == 360, "dissolves: after it, the 4:3 clip as it is: %dx%d", shown_w, shown_h);
    re_engine_close(e);
    re_project_close(p);
}

/* The loudest sample of the project's sound at a frame (MLT's, as the engine takes it) */
static int peak_at(re_project *p, int frame)
{
    mlt_producer prod = re_project_producer(p);
    mlt_frame f = NULL;
    mlt_producer_seek(prod, frame);
    if (mlt_service_get_frame(MLT_PRODUCER_SERVICE(prod), &f, 0) || !f)
        return -1;
    mlt_audio_format fmt = mlt_audio_s16;
    int freq = 48000, ch = 2, n = mlt_audio_calculate_frame_samples(25, freq, frame), peak = 0;
    int16_t *pcm = NULL;
    if (!mlt_frame_get_audio(f, (void **) &pcm, &fmt, &freq, &ch, &n) && pcm)
        for (int i = 0; i < n * ch; i++)
            if (abs(pcm[i]) > peak)
                peak = abs(pcm[i]);
    mlt_frame_close(f);
    return peak;
}

/* The same, but only sound at 48 kHz counts (as the engine takes it): -1 at another rate */
static int peak_48k(re_project *p, int frame)
{
    mlt_producer prod = re_project_producer(p);
    mlt_frame f = NULL;
    mlt_producer_seek(prod, frame);
    if (mlt_service_get_frame(MLT_PRODUCER_SERVICE(prod), &f, 0) || !f)
        return -1;
    mlt_audio_format fmt = mlt_audio_s16;
    int freq = 48000, ch = 2, n = mlt_audio_calculate_frame_samples(25, freq, frame), peak = 0;
    int16_t *pcm = NULL;
    if (!mlt_frame_get_audio(f, (void **) &pcm, &fmt, &freq, &ch, &n) && pcm && freq == 48000 && fmt == mlt_audio_s16) {
        for (int i = 0; i < n * ch; i++)
            if (abs(pcm[i]) > peak)
                peak = abs(pcm[i]);
    } else {
        peak = -1;
    }
    mlt_frame_close(f);
    return peak;
}

/* ---- fades: from black at a clip's start, to black at its end, the sound
   with the picture; kept to the clip as it's trimmed and split; kept
   through undo, saving and opening; taken away; not where a dissolve is */
static void fades(const char *a, const char *b, const char *snd, const char *out)
{
    re_engine_io io = {show, NULL, clk, NULL, 48000, 2, NULL};
    re_project *p = re_project_new();
    re_project_add(p, a, -1);
    re_project_add(p, b, -1);
    re_engine *e = re_engine_open_producer(re_project_profile(p), re_project_producer(p), 1, &io);
    int red = luma_at(e, 30), blue = luma_at(e, 100);
    CHECK(re_project_fade(p, 0, 0, 25) == 1 && re_project_fade(p, 1, 1, 25) == 1, "fades: not made");
    re_item it, it2;
    re_project_item(p, 0, &it);
    re_project_item(p, 1, &it2);
    CHECK(it.fade_in == 25 && it.fade_out == 0 && it2.fade_in == 0 && it2.fade_out == 25, "fades: %d %d, %d %d",
          it.fade_in, it.fade_out, it2.fade_in, it2.fade_out);
    re_engine_refresh(e);
    int y0 = luma_at(e, 0), y12 = luma_at(e, 12), y30 = luma_at(e, 30), y149 = luma_at(e, 149), y100 = luma_at(e, 100);
    CHECK(y0 <= 20 && y12 > 25 && y12 < red - 10 && abs(y30 - red) <= 4, "fades: in: luma %d, %d, %d (red %d)", y0,
          y12, y30, red);
    CHECK(y149 <= 20 && abs(y100 - blue) <= 4, "fades: out: luma %d at the end, %d before (blue %d)", y149, y100,
          blue);
    /* (the colour fades towards grey with the luma: red's Cr from 128 up) */
    int cr0 = (luma_at(e, 0), shown_cr[45 * 160 + 80]), cr12 = (luma_at(e, 12), shown_cr[45 * 160 + 80]);
    int cr30 = (luma_at(e, 30), shown_cr[45 * 160 + 80]);
    CHECK(shown_w == 320 && cr30 > 180 && abs(cr0 - 128) <= 4 && cr12 > 138 && cr12 < cr30 - 10,
          "fades: in: Cr %d, %d, %d", cr0, cr12, cr30);
    CHECK(re_project_fade(p, 0, 0, 25) == 0, "fades: the same again changed it");

    /* trimmed: the fade stays at the start; kept to the clip's length; undo */
    CHECK(re_project_set_in_out(p, 0, 10, 74) == 1, "fades: trim");
    re_engine_refresh(e);
    re_project_item(p, 0, &it);
    CHECK(it.fade_in == 25 && luma_at(e, 0) <= 20, "fades: trimmed: fade %d, luma %d at the start", it.fade_in,
          luma_at(e, 0));
    CHECK(re_project_set_in_out(p, 0, 10, 24) == 1, "fades: trimmed short");
    re_project_item(p, 0, &it);
    CHECK(it.fade_in == 15, "fades: a 15-frame clip's fade: %d", it.fade_in);
    CHECK(re_project_undo(p) && re_project_undo(p), "fades: undo");
    re_project_item(p, 0, &it);
    CHECK(it.fade_in == 25 && it.in == 0, "fades: undone: fade %d, in %d", it.fade_in, it.in);

    /* split: the fade out goes with the second part */
    CHECK(re_project_split(p, 110) == 1, "fades: split");
    re_project_item(p, 1, &it);
    re_project_item(p, 2, &it2);
    CHECK(it.fade_out == 0 && it2.fade_out == 25, "fades: split: fade outs %d, %d", it.fade_out, it2.fade_out);

    /* saved and opened */
    CHECK(re_project_save(p, out) == 0, "fades: not saved");
    re_engine_close(e);
    re_project_close(p);
    p = re_project_open(out, 1);
    CHECK(p != NULL, "fades: not opened");
    if (!p)
        return;
    re_project_item(p, 0, &it);
    re_project_item(p, 2, &it2);
    CHECK(it.fade_in == 25 && it2.fade_out == 25, "fades: opened: %d, %d", it.fade_in, it2.fade_out);
    e = re_engine_open_producer(re_project_profile(p), re_project_producer(p), 1, &io);
    CHECK(luma_at(e, 0) <= 20, "fades: opened: luma %d at the start", luma_at(e, 0));

    /* taken away; and none where a dissolve is */
    CHECK(re_project_fade(p, 0, 0, 0) == 1, "fades: not taken away");
    re_engine_refresh(e);
    re_project_item(p, 0, &it);
    CHECK(it.fade_in == 0 && abs(luma_at(e, 0) - red) <= 4, "fades: taken away: %d, luma %d", it.fade_in,
          luma_at(e, 0));
    CHECK(re_project_fade(p, 0, 1, 10) == 1 && re_project_fade(p, 1, 0, 10) == 1, "fades: either side of the cut");
    CHECK(re_project_dissolve(p, 0, 10, 1) == 1, "fades: the dissolve: %s", layout(p));
    re_project_item(p, 0, &it);
    re_project_item(p, 2, &it2);
    CHECK(it.fade_out == 0 && it2.fade_in == 0, "fades: a dissolve kept the fades beside it: %d, %d", it.fade_out,
          it2.fade_in);
    CHECK(re_project_fade(p, 0, 1, 10) == 0 && re_project_fade(p, 2, 0, 10) == 0, "fades: made in a dissolve");
    re_engine_close(e);
    re_project_close(p);

    /* the sound fades too */
    p = re_project_new();
    re_project_add(p, snd, -1);
    int loud = peak_at(p, 40);
    re_project_fade(p, 0, 0, 25);
    int quiet = peak_at(p, 0), half = peak_at(p, 20);
    CHECK(loud > 1000 && quiet < loud / 50 && half > quiet && half < loud, "fades: the sound: %d, %d, %d (%d unfaded)",
          quiet, half, peak_at(p, 40), loud);
    re_project_close(p);
}

/* ---- a clip's sound alone: muted (kept through undo, saving, splitting,
   its dissolves; another clip of the same file not muted); faded without
   the picture; a fade of both, the sound's then taken away alone; a video
   on V2 muted and faded, with its picture or alone; not for clips without
   sound */
static void clip_sound(const char *silent, const char *snd, const char *out)
{
    re_project *p = re_project_new();
    re_project_add(p, snd, -1);
    re_project_add(p, snd, -1);
    re_item it, it2;
    int loud = peak_at(p, 40);
    re_project_item(p, 0, &it);
    CHECK(loud > 1000 && it.sound && !it.muted, "sound: %d unmuted, sound %d, muted %d", loud, it.sound, it.muted);
    CHECK(re_project_mute(p, 0, 1) == 1 && re_project_mute(p, 0, 1) == 0, "sound: muted (once)");
    re_project_item(p, 0, &it);
    CHECK(it.muted && peak_at(p, 40) < 30 && peak_at(p, 110) > 1000, "sound: muted: %d, %d at 40, %d in the next clip",
          it.muted, peak_at(p, 40), peak_at(p, 110));
    CHECK(re_project_undo(p) && peak_at(p, 40) > 1000 && re_project_redo(p) && peak_at(p, 40) < 30,
          "sound: undo, redo: %d", peak_at(p, 40));
    CHECK(re_project_save(p, out) == 0, "sound: not saved");
    re_project_close(p);
    p = re_project_open(out, 1);
    CHECK(p && peak_at(p, 40) < 30 && peak_at(p, 110) > 1000, "sound: opened: %d, %d", peak_at(p, 40), peak_at(p, 110));
    /* split: both parts muted */
    CHECK(re_project_sound_fade(p, 0, 1, 10) == 1 && re_project_split(p, 30) == 1, "sound: split");
    re_project_item(p, 0, &it2);
    re_project_item(p, 1, &it);
    CHECK(it.muted && peak_at(p, 20) < 30 && peak_at(p, 50) < 30 && it.sound_fade_out == 10 && it2.sound_fade_out == 0,
          "sound: split: muted %d, %d, %d; sound fades out %d, %d", it.muted, peak_at(p, 20), peak_at(p, 50),
          it2.sound_fade_out, it.sound_fade_out);
    re_project_undo(p);
    /* a dissolve between two muted clips: silent through it; one unmuted: heard */
    CHECK(re_project_mute(p, 1, 1) == 1 && re_project_dissolve(p, 0, 20, 1) == 1, "sound: dissolve: %s", layout(p));
    CHECK(peak_at(p, 65) < 30, "sound: a dissolve between muted clips: %d", peak_at(p, 65));
    CHECK(re_project_mute(p, 0, 0) == 1 && peak_at(p, 57) > 500, "sound: the first unmuted: %d in the dissolve",
          peak_at(p, 57));
    re_project_close(p);

    /* faded alone; both; the sound's taken away alone; trimmed */
    p = re_project_new();
    re_project_add(p, snd, -1);
    CHECK(re_project_sound_fade(p, 0, 0, 25) == 1 && re_project_sound_fade(p, 0, 0, 25) == 0, "sound: faded in");
    re_project_item(p, 0, &it);
    int quiet = peak_at(p, 0), half = peak_at(p, 12);
    CHECK(it.sound_fade_in == 25 && it.fade_in == 0 && quiet < loud / 50 && half > quiet && half < loud,
          "sound: faded in alone: %d (picture %d): %d, %d", it.sound_fade_in, it.fade_in, quiet, half);
    CHECK(re_project_fade(p, 0, 1, 20) == 1, "sound: a fade out of both");
    re_project_item(p, 0, &it);
    CHECK(it.fade_out == 20 && it.sound_fade_out == 20 && peak_at(p, 74) < loud / 10,
          "sound: both faded out: %d, %d, %d", it.fade_out, it.sound_fade_out, peak_at(p, 74));
    CHECK(re_project_sound_fade(p, 0, 1, 0) == 1, "sound: its fade out taken away");
    re_project_item(p, 0, &it);
    CHECK(it.fade_out == 20 && it.sound_fade_out == 0 && peak_at(p, 74) > 1000,
          "sound: the picture's fade out kept, the sound's gone: %d, %d, %d", it.fade_out, it.sound_fade_out,
          peak_at(p, 74));
    CHECK(re_project_set_in_out(p, 0, 10, 74) == 1, "sound: trimmed");
    re_project_item(p, 0, &it);
    CHECK(it.sound_fade_in == 25 && peak_at(p, 0) < loud / 50, "sound: trimmed: fade %d, %d at the start",
          it.sound_fade_in, peak_at(p, 0));
    re_project_close(p);

    /* a level: -12 dB (a quarter); kept split; through a dissolve; undone; saved */
    p = re_project_new();
    re_project_add(p, snd, -1);
    re_project_add(p, snd, -1);
    CHECK(re_project_volume(p, 0, -12) == 1 && re_project_volume(p, 0, -12) == 0, "volume: set (once)");
    re_project_item(p, 0, &it);
    int quarter = peak_at(p, 40);
    CHECK(it.volume == -12 && quarter > loud / 5 && quarter < loud / 3 && peak_at(p, 110) > loud * 9 / 10,
          "volume: -12 dB: %d, %d (%d at full), the next %d", it.volume, quarter, loud, peak_at(p, 110));
    CHECK(re_project_split(p, 30) == 1, "volume: split");
    re_project_item(p, 1, &it);
    CHECK(it.volume == -12 && peak_at(p, 50) < loud / 3, "volume: split: %d, %d", it.volume, peak_at(p, 50));
    re_project_undo(p);
    CHECK(re_project_volume(p, 1, -12) == 1 && re_project_dissolve(p, 0, 20, 1) == 1, "volume: dissolve");
    CHECK(peak_at(p, 65) < loud / 3 + 200 && peak_at(p, 65) > loud / 6, "volume: in the dissolve: %d", peak_at(p, 65));
    CHECK(re_project_undo(p) && re_project_undo(p) && re_project_volume(p, 0, 0) == 1 && peak_at(p, 40) > loud * 9 / 10,
          "volume: back to 0 dB: %d", peak_at(p, 40));
    re_project_volume(p, 0, 6);
    CHECK(re_project_save(p, out) == 0, "volume: not saved");
    re_project_close(p);
    p = re_project_open(out, 1);
    re_project_item(p, 0, &it);
    CHECK(p && it.volume == 6 && peak_at(p, 40) > loud * 3 / 2, "volume: opened: %d, %d", it.volume, peak_at(p, 40));
    re_project_close(p);

    /* without sound: nothing to mute */
    p = re_project_new();
    re_project_add(p, silent, -1);
    re_project_item(p, 0, &it);
    CHECK(!it.sound && re_project_mute(p, 0, 1) == 0 && re_project_sound_fade(p, 0, 0, 10) == 0,
          "sound: a silent clip: sound %d", it.sound);

    /* a video on V2: muted; faded with its picture, and alone */
    re_overlay o;
    CHECK(re_project_overlay_add(p, snd, 0, 0) == 0, "sound: the video on V2");
    re_project_overlay(p, 0, &o);
    CHECK(o.sound && !o.muted && peak_at(p, 40) > 1000, "sound: V2's video heard: %d %d, %d", o.sound, o.muted,
          peak_at(p, 40));
    CHECK(re_project_overlay_volume(p, 0, -12) == 1, "sound: V2's video's level");
    re_project_overlay(p, 0, &o);
    CHECK(o.volume == -12 && peak_at(p, 40) < loud / 3, "sound: V2's video at -12 dB: %d, %d", o.volume,
          peak_at(p, 40));
    re_project_overlay_volume(p, 0, 0);
    CHECK(re_project_overlay_mute(p, 0, 1) == 1, "sound: V2's video muted");
    re_project_overlay(p, 0, &o);
    CHECK(o.muted && peak_at(p, 40) < 30, "sound: V2's video muted: %d, %d", o.muted, peak_at(p, 40));
    re_project_overlay_mute(p, 0, 0);
    CHECK(re_project_overlay_fade(p, 0, 0, 25) == 1, "sound: V2's video faded in");
    re_project_overlay(p, 0, &o);
    CHECK(o.fade_in == 25 && o.sound_fade_in == 25 && peak_at(p, 0) < loud / 50, "sound: V2's fade in: %d, %d, %d",
          o.fade_in, o.sound_fade_in, peak_at(p, 0));
    CHECK(re_project_overlay_sound_fade(p, 0, 0, 0) == 1, "sound: V2's sound fade taken away");
    re_project_overlay(p, 0, &o);
    CHECK(o.fade_in == 25 && o.sound_fade_in == 0 && peak_at(p, 0) > 500, "sound: V2's sound fade gone: %d, %d, %d",
          o.fade_in, o.sound_fade_in, peak_at(p, 0));
    CHECK(re_project_overlay_sound_fade(p, 0, 1, 25) == 1 && re_project_overlay_span(p, 0, 0, 60) == 1,
          "sound: V2's fade out, its end trimmed");
    re_project_overlay(p, 0, &o);
    CHECK(o.length == 60 && o.sound_fade_out == 25 && o.fade_out == 0 && peak_at(p, 52) < loud / 10
              && peak_at(p, 30) > 1000,
          "sound: V2's fade out alone, kept at its end: %d long, %d, %d, %d at 52, %d at 30", o.length,
          o.sound_fade_out, o.fade_out, peak_at(p, 52), peak_at(p, 30));
    re_project_close(p);
    (void) it2;
}

/* ---- a range taken out (I/O marks: Extract, Lift): clips split at both
   ends; what follows moves up or a gap is left; fades kept at the ends
   left; not across a dissolve */
static void ranges(const char *a, const char *b)
{
    re_project *p = re_project_new();
    re_project_add(p, a, -1);
    re_project_add(p, b, -1);
    re_item it;
    CHECK(re_project_fade(p, 1, 1, 10) == 1, "ranges: fade");
    CHECK(re_project_remove_range(p, 50, 99, 1) == 1 && !strcmp(layout(p), "c50 c50") && re_project_length(p) == 100,
          "ranges: extract 50-99: %s, %d", layout(p), re_project_length(p));
    re_project_item(p, 1, &it);
    CHECK(it.in == 25 && it.fade_out == 10, "ranges: what's left of b: in %d, fade out %d", it.in, it.fade_out);
    CHECK(re_project_undo(p) && !strcmp(layout(p), "c75 c75"), "ranges: one undo: %s", layout(p));
    CHECK(re_project_remove_range(p, 50, 99, 0) == 1 && !strcmp(layout(p), "c50 g50 c50") && re_project_length(p) == 150,
          "ranges: lift 50-99: %s", layout(p));
    re_project_undo(p);
    CHECK(re_project_remove_range(p, 75, 500, 0) == 1 && !strcmp(layout(p), "c75"), "ranges: lift to the end: %s",
          layout(p));
    re_project_undo(p);
    CHECK(re_project_remove_range(p, 0, 74, 1) == 1 && !strcmp(layout(p), "c75"), "ranges: a whole clip: %s", layout(p));
    re_project_undo(p);
    CHECK(re_project_remove_range(p, 80, 70, 1) == 0 && re_project_remove_range(p, 200, 210, 1) == 0,
          "ranges: out before in, or past the end");
    CHECK(re_project_dissolve(p, 0, 10, 1) == 1 && re_project_remove_range(p, 60, 80, 1) == 0
              && !strcmp(layout(p), "c65 m10 c65"),
          "ranges: across a dissolve: %s", layout(p));
    re_project_close(p);
}

/* ---- overlays: pictures over the video on V2 ---------------------------------------------- */

/* The luma at x, y of the picture at a frame (320x180), or -1 */
static int luma_xy(re_engine *e, int frame, int x, int y)
{
    re_engine_seek(e, frame);
    re_engine_poll(e);
    return shown_pos == frame && shown_w == 320 ? shown_luma[y * 320 + x] : -1;
}

static int count(const char *file, const char *what)
{
    FILE *f = fopen(file, "r");
    int n = 0, c, k = 0, len = (int) strlen(what);
    while (f && (c = fgetc(f)) != EOF) {
        k = c == what[k] ? k + 1 : c == what[0];
        if (k == len) {
            n++;
            k = 0;
        }
    }
    if (f)
        fclose(f);
    return n;
}

/* A sprite file of one sprite, its pixels given as rows of words */
static void put32(FILE *f, uint32_t v)
{
    uint8_t b[4] = {v & 255, v >> 8 & 255, v >> 16 & 255, v >> 24};
    fwrite(b, 1, 4, f);
}
static void sprite_file(const char *file, const char *name, int wwords, int h, int lbit, int rbit, uint32_t mode,
                        const uint32_t *palette, int pal_words, const uint32_t *image, const uint32_t *mask,
                        int mask_words)
{
    FILE *f = fopen(file, "wb");
    int image_at = 44 + pal_words * 4, mask_at = mask ? image_at + wwords * h * 4 : image_at;
    int size = (mask ? mask_at + mask_words * 4 : image_at + wwords * h * 4);
    put32(f, 1);
    put32(f, 16);
    put32(f, 16 + size);
    put32(f, size);
    char n[12] = {0};
    strncpy(n, name, 12);
    fwrite(n, 1, 12, f);
    put32(f, wwords - 1);
    put32(f, h - 1);
    put32(f, lbit);
    put32(f, rbit);
    put32(f, image_at);
    put32(f, mask_at);
    put32(f, mode);
    for (int i = 0; i < pal_words; i++)
        put32(f, palette[i]);
    for (int i = 0; i < wwords * h; i++)
        put32(f, image[i]);
    for (int i = 0; mask && i < mask_words; i++)
        put32(f, mask[i]);
    fclose(f);
}

/* The RGBA of a sprite's pixel x, y as &RRGGBBAA, or 1 if it can't be read */
static uint32_t pixel(const char *file, int x, int y, int *w, int *h)
{
    uint8_t *rgba;
    if (re_sprite_rgba(file, 0, &rgba, w, h))
        return 1;
    uint8_t *q = rgba + (y * *w + x) * 4;
    uint32_t v = (uint32_t) q[0] << 24 | q[1] << 16 | q[2] << 8 | q[3];
    free(rgba);
    return v;
}

static void sprites(const char *dir)
{
    char f[600];
    int w, h;
    /* new, 32 bits (90 dpi square), a 1-bit mask: red, then green see-through */
    snprintf(f, sizeof(f), "%s/spr32", dir);
    uint32_t img32[2] = {0x000000FF, 0x0000FF00}, mask1[1] = {1};
    sprite_file(f, "logo", 2, 1, 0, 31, 6u << 27 | 90 << 14 | 90 << 1 | 1, NULL, 0, img32, mask1, 1);
    char names[4][13];
    CHECK(re_sprites_names(f, names, 4) == 1 && !strcmp(names[0], "logo"), "sprites: names");
    CHECK(pixel(f, 0, 0, &w, &h) == 0xFF0000FF && pixel(f, 1, 0, &w, &h) == 0x00FF0000 && w == 2 && h == 1,
          "sprites: 32 bits, masked: %08x %08x, %dx%d", pixel(f, 0, 0, &w, &h), pixel(f, 1, 0, &w, &h), w, h);
    /* RISC OS 5's 32 bits with alpha, RGB order */
    uint32_t img32a[2] = {0x80FF0000, 0xFF0000FF};
    sprite_file(f, "a", 2, 1, 0, 31, 15u << 27 | 6 << 20 | 3u << 14 | 1 << 6 | 1 << 4 | 1, NULL, 0, img32a, NULL, 0);
    CHECK(pixel(f, 0, 0, &w, &h) == 0xFF000080 && pixel(f, 1, 0, &w, &h) == 0x0000FFFF,
          "sprites: RISC OS 5's alpha: %08x %08x", pixel(f, 0, 0, &w, &h), pixel(f, 1, 0, &w, &h));
    /* old, mode 12 (4 bits, 90 x 45 dpi: rows doubled), the Wimp's colours, an old mask; 8 pixels, 7 used */
    uint32_t img4[1] = {0x0B0A0987u}, mask4[1] = {0x0FFFFFF0u};
    sprite_file(f, "old", 1, 1, 0, 27, 12, NULL, 0, img4, mask4, 1);
    CHECK(pixel(f, 0, 0, &w, &h) == 0x00000000 && pixel(f, 1, 1, &w, &h) == 0x004499FF
              && pixel(f, 4, 0, &w, &h) == 0x00CC00FF && w == 7 && h == 2,
          "sprites: mode 12: %08x %08x %08x, %dx%d", pixel(f, 0, 0, &w, &h), pixel(f, 1, 1, &w, &h),
          pixel(f, 4, 0, &w, &h), w, h);
    /* old, mode 28 (8 bits, square): its own palette */
    uint32_t pal[512], img8[1] = {0x00000201};
    for (int i = 0; i < 256; i++)
        pal[i * 2] = pal[i * 2 + 1] = (uint32_t) i << 8 | (255u - i) << 24; /* (&BBGGRR00) */
    sprite_file(f, "pal", 1, 1, 0, 23, 28, pal, 512, img8, NULL, 0);
    CHECK(pixel(f, 1, 0, &w, &h) == 0x0200FDFF && w == 3, "sprites: a palette: %08x, %d wide", pixel(f, 1, 0, &w, &h),
          w);
    /* written as a PNG, read back */
    uint8_t *rgba;
    snprintf(f, sizeof(f), "%s/spr32", dir);
    sprite_file(f, "logo", 2, 1, 0, 31, 6u << 27 | 90 << 14 | 90 << 1 | 1, NULL, 0, img32, mask1, 1);
    char png[600];
    snprintf(png, sizeof(png), "%s/spr32-png", dir); /* (no extension: known by its bytes) */
    CHECK(!re_sprite_rgba(f, 0, &rgba, &w, &h) && !re_still_write_png(png, rgba, w, h)
              && !re_still_open(png, &w, &h) && w == 2 && h == 1,
          "sprites: the PNG: %dx%d", w, h);
    free(rgba);
    CHECK(re_sprites_names(png, names, 4) == -1 && re_sprite_rgba(png, 0, &rgba, &w, &h) == -1,
          "sprites: a PNG taken for a sprite file");
}

/* ---- videos on V2: a picture in the picture, its sound mixed with V1's */
static void video_overlays(const char *a, const char *b, const char *snd, const char *numbered, const char *m2v,
                           const char *out)
{
    re_engine_io io = {show, NULL, clk, NULL, 48000, 2, NULL};
    re_project *p = re_project_new();
    re_project_add(p, a, -1);
    re_project_add(p, b, -1);
    re_engine *e = re_engine_open_producer(re_project_profile(p), re_project_producer(p), 1, &io);
    int red = luma_xy(e, 20, 100, 90);
    re_overlay o;
    CHECK(re_project_overlay_add(p, numbered, 10, 0) == 0, "videos: not added");
    re_project_overlay(p, 0, &o);
    CHECK(o.video && o.start == 10 && o.length == 75 && o.in == 0 && o.source_length == 75
              && o.place == RE_PLACE_BOTTOM_RIGHT && o.size == 33 && !strcmp(o.name, strrchr(numbered, '/') ? strrchr(numbered, '/') + 1 : numbered),
          "videos: added: video %d, at %d for %d, in %d of %d, place %d size %d, \"%s\"", o.video, o.start, o.length,
          o.in, o.source_length, o.place, o.size, o.name);
    re_engine_refresh(e);
    int in_box = luma_xy(e, 15, 250, 140), outside = luma_xy(e, 15, 100, 90);
    CHECK(abs(in_box - (16 + 2 * 5)) <= 4 && abs(outside - red) <= 4,
          "videos: shown bottom right: %d in its box (frame 5's %d), %d outside it (red %d)", in_box, 16 + 2 * 5,
          outside, red);
    CHECK(abs(luma_xy(e, 40, 250, 140) - (16 + 2 * 30)) <= 4, "videos: played on: %d at 40 (frame 30's %d)",
          luma_xy(e, 40, 250, 140), 16 + 2 * 30);

    /* trimmed at its start: its in moves, what's left stays where it was */
    CHECK(re_project_overlay_span(p, 0, 15, 70) == 1, "videos: start trimmed");
    re_project_overlay(p, 0, &o);
    re_engine_refresh(e);
    CHECK(o.start == 15 && o.length == 70 && o.in == 5 && abs(luma_xy(e, 15, 250, 140) - (16 + 2 * 5)) <= 4,
          "videos: start trimmed: at %d for %d, in %d; luma %d at 15 (frame 5's %d)", o.start, o.length, o.in,
          luma_xy(e, 15, 250, 140), 16 + 2 * 5);
    CHECK(re_project_overlay_span(p, 0, 0, 85) == 1, "videos: start trimmed back");
    re_project_overlay(p, 0, &o);
    CHECK(o.start == 10 && o.length == 75 && o.in == 0, "videos: start trimmed back past the file's start: %d %d, in %d",
          o.start, o.length, o.in);
    /* its end: kept to its file */
    CHECK(re_project_overlay_span(p, 0, 10, 40) == 1 && re_project_overlay_span(p, 0, 10, 200) == 1,
          "videos: end trimmed");
    re_project_overlay(p, 0, &o);
    CHECK(o.length == 75, "videos: end trimmed past the file's end: %d", o.length);
    CHECK(re_project_overlay_span(p, 0, 10, 200) == 0, "videos: trimmed past its file's end again: a change");
    /* moved: its in kept */
    re_project_overlay_span(p, 0, 15, 70);
    CHECK(re_project_overlay_span(p, 0, 40, 70) == 1, "videos: moved");
    re_project_overlay(p, 0, &o);
    re_engine_refresh(e);
    CHECK(o.start == 40 && o.in == 5 && abs(luma_xy(e, 40, 250, 140) - (16 + 2 * 5)) <= 4,
          "videos: moved: at %d, in %d, luma %d", o.start, o.in, luma_xy(e, 40, 250, 140));
    CHECK(re_project_overlay_add(p, m2v, 0, 0) == RE_OVERLAY_NO_LENGTH, "videos: raw video, no length, added");

    /* saved, opened: the same; one mix (made when there's a video) */
    CHECK(re_project_save(p, out) == 0 && count(out, ">mix<") == 1, "videos: saved: %d mixes", count(out, ">mix<"));
    re_engine_close(e);
    re_project_close(p);
    p = re_project_open(out, 1);
    CHECK(p && re_project_overlays(p) == 1 && !re_project_overlay(p, 0, &o) && o.video && o.in == 5 && o.start == 40,
          "videos: opened: in %d, at %d", o.in, o.start);
    if (!p)
        return;
    char again[600];
    snprintf(again, sizeof(again), "%s-again", out);
    CHECK(re_project_save(p, again) == 0 && count(again, ">mix<") == 1, "videos: saved again: %d mixes",
          count(again, ">mix<"));
    re_project_close(p);

    /* the sound: V2's heard (V1 has none), both summed, V1's kept under a silent video */
    p = re_project_new();
    re_project_add(p, a, -1);
    re_project_overlay_add(p, snd, 0, 0);
    int v2_only = peak_at(p, 40);
    re_project_close(p);
    p = re_project_new();
    re_project_add(p, snd, -1);
    int loud = peak_at(p, 40);
    re_project_overlay_add(p, snd, 0, 0);
    int both = peak_at(p, 40);
    re_project_close(p);
    p = re_project_new();
    re_project_add(p, snd, -1);
    re_project_overlay_add(p, numbered, 0, 0);
    int under = peak_at(p, 40);
    re_project_close(p);
    CHECK(loud > 1000 && abs(v2_only - loud) < loud / 10, "videos: V2's sound alone: %d (%d)", v2_only, loud);
    CHECK(both > loud * 3 / 2, "videos: both sounds: %d (one: %d)", both, loud);
    CHECK(abs(under - loud) < loud / 10, "videos: V1's sound under a silent video: %d (%d)", under, loud);
}

/* A still picture's producer, asked for its picture in one form, then
   another, then the first again: each as asked, the alpha kept */
static void stills(const char *full)
{
    mlt_profile prof = mlt_profile_init(NULL);
    char res[600];
    snprintf(res, sizeof(res), "qimage:%s", full);
    mlt_producer pic = mlt_factory_producer(prof, NULL, res);
    CHECK(pic && re_still_is(pic) && mlt_producer_get_length(pic) == 15000, "stills: not opened");
    for (int k = 0; pic && k < 3; k++) {
        mlt_frame f = NULL;
        mlt_producer_seek(pic, k * 10);
        mlt_service_get_frame(MLT_PRODUCER_SERVICE(pic), &f, 0);
        mlt_image_format fmt = k == 1 ? mlt_image_yuv422 : mlt_image_rgba;
        uint8_t *img = NULL;
        int w = 320, h = 180;
        mlt_frame_get_image(f, &img, &fmt, &w, &h, 0);
        if (k == 1) {
            uint8_t *alpha = mlt_frame_get_alpha(f);
            CHECK(img && fmt == mlt_image_yuv422 && abs(img[(90 * 320 + 240) * 2] - 235) <= 4 && alpha && !alpha[90 * 320 + 80]
                      && alpha[90 * 320 + 240] == 255,
                  "stills: YUV: format %d, luma %d", fmt, img ? img[(90 * 320 + 240) * 2] : -1);
        } else {
            CHECK(img && fmt == mlt_image_rgba && img[(90 * 320 + 80) * 4 + 3] == 0 && img[(90 * 320 + 240) * 4 + 3] == 255
                      && img[(90 * 320 + 240) * 4] == 255,
                  "stills: RGBA (%d): format %d", k, fmt);
        }
        mlt_frame_close(f);
    }
    /* a smaller picture asked for: made so */
    mlt_frame f = NULL;
    mlt_service_get_frame(MLT_PRODUCER_SERVICE(pic), &f, 0);
    mlt_image_format fmt = mlt_image_rgba;
    uint8_t *img = NULL;
    int w = 160, h = 90;
    mlt_frame_get_image(f, &img, &fmt, &w, &h, 0);
    CHECK(img && w == 160 && h == 90 && img[(45 * 160 + 40) * 4 + 3] == 0 && img[(45 * 160 + 120) * 4 + 3] == 255,
          "stills: smaller: %dx%d", w, h);
    mlt_frame_close(f);
    /* the rescale filter's way: asked at its own size, told the size wanted (made so: nothing scaled after) */
    mlt_producer bare = mlt_factory_producer(prof, "qimage", (char *) full); /* (no loader: no filters) */
    f = NULL;
    mlt_service_get_frame(MLT_PRODUCER_SERVICE(bare), &f, 0);
    mlt_properties_set_int(MLT_FRAME_PROPERTIES(f), "rescale_width", 80);
    mlt_properties_set_int(MLT_FRAME_PROPERTIES(f), "rescale_height", 46);
    fmt = mlt_image_rgba;
    w = 320, h = 180;
    mlt_frame_get_image(f, &img, &fmt, &w, &h, 0);
    CHECK(w == 80 && h == 46, "stills: rescale_width asked for 80x46: %dx%d", w, h);
    mlt_frame_close(f);
    mlt_producer_close(bare);
    mlt_producer_close(pic);
    mlt_profile_close(prof);
}

static void overlays(const char *a, const char *b, const char *snd, const char *out, const char *full,
                     const char *logo, const char *jpg)
{
    re_engine_io io = {show, NULL, clk, NULL, 48000, 2, NULL};
    re_project *p = re_project_new();
    re_overlay o;
    CHECK(re_project_overlay_add(p, full, 0, 0) == -1, "overlays: one in an empty project");
    re_project_add(p, a, -1);
    re_project_add(p, b, -1);
    re_engine *e = re_engine_open_producer(re_project_profile(p), re_project_producer(p), 1, &io);
    int red = luma_xy(e, 20, 80, 90), blue = luma_xy(e, 100, 80, 90);
    {
        char junk[600];
        snprintf(junk, sizeof(junk), "%s-junk", out);
        FILE *f = fopen(junk, "w");
        fputs("not a picture, not a video\n", f);
        fclose(f);
        CHECK(re_project_overlay_add(p, junk, 0, 0) == RE_OVERLAY_CANT_OPEN, "overlays: a text file opened");
    }

    /* a picture as big as the frame: all of it, its alpha kept (left half clear, right white) */
    const int white = 235;
    CHECK(re_project_overlay_add(p, full, 10, 0) == 0 && re_project_overlays(p) == 1, "overlays: not added");
    re_project_overlay(p, 0, &o);
    CHECK(o.start == 10 && o.length == 125 && o.place == RE_PLACE_FULL && o.opacity == 100 && !strcmp(o.name, "full"),
          "overlays: added: %d %d, place %d, opacity %d, \"%s\"", o.start, o.length, o.place, o.opacity, o.name);
    CHECK(re_project_length(p) == 150, "overlays: the project's length: %d", re_project_length(p));
    re_engine_refresh(e);
    luma_xy(e, 5, 80, 90);
    int cb0 = shown_cb[45 * 160 + 40], cr0 = shown_cr[45 * 160 + 40]; /* (red's colour, no overlay) */
    int l = luma_xy(e, 20, 80, 90), r = luma_xy(e, 20, 240, 90), before = luma_xy(e, 5, 240, 90),
        after = luma_xy(e, 140, 240, 90);
    luma_xy(e, 20, 80, 90);
    CHECK(abs(shown_cb[45 * 160 + 40] - cb0) <= 3 && abs(shown_cr[45 * 160 + 40] - cr0) <= 3
              && abs(shown_cb[45 * 160 + 120] - 128) <= 3 && abs(shown_cr[45 * 160 + 120] - 128) <= 3
              && abs(shown_luma[90 * 320 + 81] - red) <= 4,
          "overlays: colours: red's %d,%d under the clear half (%d,%d without), %d,%d under the white; luma %d at "
          "an odd x",
          shown_cb[45 * 160 + 40], shown_cr[45 * 160 + 40], cb0, cr0, shown_cb[45 * 160 + 120],
          shown_cr[45 * 160 + 120], shown_luma[90 * 320 + 81]);
    CHECK(abs(l - red) <= 4 && abs(r - white) <= 4 && abs(before - red) <= 4,
          "overlays: shown: luma %d left, %d right (red %d), %d before it", l, r, red, before);
    CHECK(abs(after - blue) <= 4, "overlays: after it (over b): %d", after);
    CHECK(abs(luma_xy(e, 21, 80, 90) - red) <= 4 && abs(luma_xy(e, 22, 80, 90) - red) <= 4,
          "overlays: the next frames: %d, %d", luma_xy(e, 21, 80, 90), luma_xy(e, 22, 80, 90));
    CHECK(re_project_overlay_at(p, 9) == -1 && re_project_overlay_at(p, 10) == 0 && re_project_overlay_at(p, 134) == 0
              && re_project_overlay_at(p, 135) == -1,
          "overlays: at");

    /* half opaque */
    CHECK(re_project_overlay_set(p, 0, -1, -1, 50) == 1, "overlays: opacity");
    re_engine_refresh(e);
    r = luma_xy(e, 20, 240, 90);
    CHECK(r > red + 40 && r < white - 40, "overlays: half opaque: %d (red %d)", r, red);
    CHECK(re_project_undo(p) && (re_engine_close(e), e = re_engine_open_producer(re_project_profile(p),
                                                                                  re_project_producer(p), 1, &io))
              && abs(luma_xy(e, 20, 240, 90) - white) <= 4,
          "overlays: opacity undone: %d", luma_xy(e, 20, 240, 90));

    /* faded in: none at its first frame, half way at the middle */
    CHECK(re_project_overlay_fade(p, 0, 0, 20) == 1 && re_project_overlay_fade(p, 0, 1, 20) == 1, "overlays: fades");
    re_engine_refresh(e);
    int f0 = luma_xy(e, 10, 240, 90), f10 = luma_xy(e, 20, 240, 90), f30 = luma_xy(e, 40, 240, 90),
        f125 = luma_xy(e, 125, 240, 90), fend = luma_xy(e, 134, 240, 90);
    CHECK(abs(f0 - red) <= 4 && f10 > red + 40 && f10 < white - 40 && abs(f30 - white) <= 4,
          "overlays: faded in: %d, %d, %d", f0, f10, f30);
    CHECK(f125 > blue + 40 && f125 < white - 40 && abs(fend - blue) <= 4,
          "overlays: faded out (over b): %d, %d at the end (blue %d)", f125, fend, blue);
    re_project_overlay(p, 0, &o);
    CHECK(o.fade_in == 20 && o.fade_out == 20, "overlays: fades: %d %d", o.fade_in, o.fade_out);

    /* a logo where there's room: before the first (shortened to fit), top right */
    CHECK(re_project_overlay_add(p, logo, 0, 0) == 0 && re_project_overlays(p) == 2, "overlays: the logo");
    re_project_overlay(p, 0, &o);
    CHECK(o.start == 0 && o.length == 10 && o.place == RE_PLACE_TOP_RIGHT && o.size == 20,
          "overlays: the logo: %d %d, place %d, size %d", o.start, o.length, o.place, o.size);
    re_engine_refresh(e);
    int in = luma_xy(e, 5, 290, 20), out_of = luma_xy(e, 5, 200, 20), below = luma_xy(e, 5, 290, 60);
    luma_xy(e, 5, 0, 0);
    int edge_in = shown_luma[20 * 320 + 241], edge_out = shown_luma[20 * 320 + 237];
    CHECK(edge_in > 200 && abs(edge_out - red) <= 4, "overlays: the logo's left edge (x 240): %d at 241, %d at 237",
          edge_in, edge_out);
    CHECK(in > 200 && abs(out_of - red) <= 4 && abs(below - red) <= 4,
          "overlays: the logo: luma %d in its box, %d left of it, %d below (red %d)", in, out_of, below, red);
    CHECK(re_project_overlay_set(p, 0, RE_PLACE_BOTTOM_LEFT, 30, -1) == 1, "overlays: placed bottom left");
    re_engine_refresh(e);
    CHECK(luma_xy(e, 5, 30, 150) > 200 && abs(luma_xy(e, 5, 290, 20) - red) <= 4, "overlays: bottom left: %d, %d",
          luma_xy(e, 5, 30, 150), luma_xy(e, 5, 290, 20));
    /* one at a frame inside another: after it */
    CHECK(re_project_overlay_add(p, jpg, 50, 0) == 2, "overlays: the JPEG");
    re_project_overlay(p, 2, &o);
    CHECK(o.start == 135 && o.length == 15, "overlays: the JPEG after the full one: %d %d", o.start, o.length);
    CHECK(re_project_overlay_add(p, logo, 140, 0) == -1, "overlays: added with no room");

    /* moved and trimmed: kept clear of the others, within the project */
    CHECK(re_project_overlay_remove(p, 2) == 1 && re_project_overlays(p) == 2, "overlays: removed");
    CHECK(re_project_overlay_span(p, 1, 20, 125) == 1, "overlays: moved");
    re_project_overlay(p, 1, &o);
    CHECK(o.start == 20 && o.length == 125 && o.fade_in == 20, "overlays: moved: %d %d, fade %d", o.start, o.length,
          o.fade_in);
    CHECK(re_project_overlay_span(p, 1, 40, 125) == 1, "overlays: moved to the end");
    re_project_overlay(p, 1, &o);
    CHECK(o.start == 25 && o.length == 125, "overlays: moved past the end: %d %d", o.start, o.length);
    CHECK(re_project_overlay_span(p, 1, 0, 125) == 1, "overlays: moved onto the logo");
    re_project_overlay(p, 1, &o);
    CHECK(o.start == 10, "overlays: moved onto the logo: at %d", o.start);
    CHECK(re_project_overlay_span(p, 1, 10, 500) == 1, "overlays: trimmed longer");
    re_project_overlay(p, 1, &o);
    CHECK(o.start == 10 && o.length == 140, "overlays: trimmed past the end: %d %d", o.start, o.length);
    CHECK(re_project_overlay_span(p, 0, 0, 30) == 0 || (re_project_overlay(p, 0, &o), o.length == 10),
          "overlays: the logo trimmed over the next");

    /* saved, opened: as they were, played; saved again: no more composites than overlays */
    CHECK(re_project_save(p, out) == 0, "overlays: not saved");
    CHECK(count(out, "composite") == 2 && count(out, "qimage") == 2, "overlays: saved: %d composites, %d qimages",
          count(out, "composite"), count(out, "qimage"));
    re_engine_close(e);
    re_project_close(p);
    p = re_project_open(out, 1);
    CHECK(p && re_project_overlays(p) == 2, "overlays: opened: %d", p ? re_project_overlays(p) : -1);
    if (!p)
        return;
    re_project_overlay(p, 1, &o);
    CHECK(o.start == 10 && o.length == 140 && o.fade_in == 20 && o.place == RE_PLACE_FULL,
          "overlays: opened: %d %d, fade %d, place %d", o.start, o.length, o.fade_in, o.place);
    e = re_engine_open_producer(re_project_profile(p), re_project_producer(p), 1, &io);
    CHECK(abs(luma_xy(e, 40, 240, 90) - white) <= 4 && abs(luma_xy(e, 40, 80, 90) - red) <= 4,
          "overlays: opened: played: %d, %d", luma_xy(e, 40, 240, 90), luma_xy(e, 40, 80, 90));
    char again[600];
    snprintf(again, sizeof(again), "%s-again", out);
    CHECK(re_project_save(p, again) == 0 && count(again, "composite") == 2, "overlays: saved again: %d composites",
          count(again, "composite"));

    /* a project whose composites have gone (made elsewhere): made again when it's opened */
    {
        FILE *f = fopen(again, "r");
        static char xml[65536], cut[65536];
        size_t n = f ? fread(xml, 1, sizeof(xml) - 1, f) : 0;
        if (f)
            fclose(f);
        xml[n] = 0;
        char *w = cut, *r = xml, *t;
        while ((t = strstr(r, "<transition"))) {
            char *end = strstr(t, "</transition>");
            int ours = end && strstr(t, "reeledit_overlay") && strstr(t, "reeledit_overlay") < end;
            size_t keep = (size_t) (ours ? t - r : (end ? end + 13 : t + 11) - r);
            memcpy(w, r, keep);
            w += keep;
            r = ours ? end + 13 : r + keep;
        }
        strcpy(w, r);
        snprintf(again, sizeof(again), "%s-bare", out);
        f = fopen(again, "w");
        fputs(cut, f);
        fclose(f);
        re_engine_close(e);
        re_project_close(p);
        p = re_project_open(again, 1);
        CHECK(p && count(again, "composite") == 0 && re_project_overlays(p) == 2, "overlays: no composites: opened");
        if (!p)
            return;
        e = re_engine_open_producer(re_project_profile(p), re_project_producer(p), 1, &io);
        CHECK(abs(luma_xy(e, 40, 240, 90) - white) <= 4 && abs(luma_xy(e, 40, 80, 90) - red) <= 4,
              "overlays: no composites: played: %d, %d", luma_xy(e, 40, 240, 90), luma_xy(e, 40, 80, 90));
    }

    /* V1 edited: the overlays stay where they are */
    CHECK(re_project_remove(p, 0, 1) == 1 && re_project_overlays(p) == 2, "overlays: V1 edited");
    re_project_overlay(p, 1, &o);
    CHECK(o.start == 10, "overlays: V1 edited: the overlay moved to %d", o.start);
    re_engine_close(e);
    re_project_close(p);

    /* the sound is still V1's */
    p = re_project_new();
    re_project_add(p, snd, -1);
    int loud = peak_at(p, 40);
    re_project_overlay_add(p, full, 0, 0);
    CHECK(loud > 1000 && peak_at(p, 40) == loud, "overlays: the sound: %d, %d without", peak_at(p, 40), loud);
    /* a picture on V1: 5 seconds of it */
    CHECK(re_project_add(p, full, -1) == 1, "overlays: a picture on V1");
    re_item it;
    re_project_item(p, 1, &it);
    CHECK(it.length == 125, "overlays: a picture on V1: %d frames", it.length);
    re_project_close(p);
}

/* ---- colour: a clip's brightness, saturation and warmth seen in its
   picture (and not the next clip's); kept in range; looks; undone; kept
   by a split (both parts), a speed change, copy and paste, a dissolve's
   ends, saving and opening */
static int chroma(int which) /* (the middle of the shown picture's Cb or Cr) */
{
    return which ? shown_cr[45 * 160 + 80] : shown_cb[45 * 160 + 80];
}

/* lut.c: colour.c's tables made here the same as FFmpeg's lutyuv makes them
   (a picture of every value through MLT's own avfilter.lutyuv), for looks
   and settings at their extremes; avfilter.lutyuv here ours; another
   expression done by MLT's */
extern mlt_filter filter_avfilter_init(mlt_profile, mlt_service_type, const char *, char *);

static uint8_t *every_value(mlt_profile prof, mlt_filter f)
{
    int w = 512, h = 2, size = w * h * 3 / 2;
    uint8_t *buf = mlt_pool_alloc(size), *out = NULL;
    for (int i = 0; i < w * h; i++)
        buf[i] = (uint8_t) (i & 255);
    for (int i = 0; i < 256; i++)
        buf[w * h + i] = buf[w * h + 256 + i] = (uint8_t) i;
    mlt_frame fr = mlt_frame_init(MLT_FILTER_SERVICE(f));
    mlt_frame_set_image(fr, buf, size, mlt_pool_release);
    mlt_properties fp = MLT_FRAME_PROPERTIES(fr);
    mlt_properties_set_int(fp, "format", mlt_image_yuv420p);
    mlt_properties_set_int(fp, "width", w);
    mlt_properties_set_int(fp, "height", h);
    mlt_properties_set_int(fp, "progressive", 1);
    (void) prof;
    mlt_filter_process(f, fr);
    mlt_image_format fmt = mlt_image_yuv420p;
    uint8_t *img = NULL;
    int fw = w, fh = h;
    mlt_frame_get_image(fr, &img, &fmt, &fw, &fh, 1);
    if (img && fmt == mlt_image_yuv420p && fw == w && fh == h) {
        out = malloc(3 * 256);
        memcpy(out, img, 256);
        memcpy(out + 256, img + w * h, 256);
        memcpy(out + 512, img + w * h + 256, 256);
    }
    mlt_frame_close(fr);
    return out;
}

static void luts(mlt_profile prof)
{
    mlt_filter ours = mlt_factory_filter(prof, "avfilter.lutyuv", NULL);
    CHECK(ours && mlt_properties_get_int(MLT_FILTER_PROPERTIES(ours), "_reeledit_lut"),
          "lut: avfilter.lutyuv is the avformat module's, not ours");
    static const int set[][5] = {{0, 100, 100, 0, 0},     {100, 200, 200, 100, 100}, {-100, 0, 0, -100, -100},
                                 {37, 63, 141, -23, 55},  {-12, 150, 30, 64, -77},   {5, 100, 100, 0, 0}};
    for (int k = 0; ours && k < 6; k++) {
        double g = pow(2.0, -set[k][4] / 100.0), kk = set[k][1] / 100.0, b = set[k][0] / 200.0;
        double sa = set[k][2] / 100.0, w = set[k][3] * 0.2;
        char y[200], u[100], v[100];
        snprintf(y, sizeof(y), "clip(16+219*((pow(clip((val-16)/219,0,1),%.4f)-0.5)*%.4f+0.5+%.4f),0,255)", g, kk, b);
        snprintf(u, sizeof(u), "clip(128+(val-128)*%.4f-(%.3f),0,255)", sa, w);
        snprintf(v, sizeof(v), "clip(128+(val-128)*%.4f+(%.3f),0,255)", sa, w);
        mlt_filter real = filter_avfilter_init(prof, mlt_service_filter_type, "avfilter.lutyuv", NULL);
        mlt_service_set_profile(MLT_FILTER_SERVICE(real), prof);
        mlt_properties_set(MLT_FILTER_PROPERTIES(real), "av.y", y);
        mlt_properties_set(MLT_FILTER_PROPERTIES(real), "av.u", u);
        mlt_properties_set(MLT_FILTER_PROPERTIES(real), "av.v", v);
        mlt_properties_set(MLT_FILTER_PROPERTIES(ours), "av.y", y);
        mlt_properties_set(MLT_FILTER_PROPERTIES(ours), "av.u", u);
        mlt_properties_set(MLT_FILTER_PROPERTIES(ours), "av.v", v);
        uint8_t t[3][256];
        int parsed = !re_lut_tables(y, u, v, t);
        uint8_t *want = every_value(prof, real), *got = every_value(prof, ours);
        int diff = -1;
        for (int i = 0; want && got && i < 768 && diff < 0; i++)
            if (want[i] != got[i])
                diff = i;
        CHECK(parsed && want && got && diff < 0, "lut: setting %d: %s; %s at %d: FFmpeg's %d, ours %d", k,
              parsed ? "read" : "not read", want && got ? "differs" : "no picture", diff,
              want && diff >= 0 ? want[diff] : -1, got && diff >= 0 ? got[diff] : -1);
        free(want);
        free(got);
        mlt_filter_close(real);
    }
    /* (not colour.c's: MLT's lutyuv does it, as it was given) */
    mlt_properties_set(MLT_FILTER_PROPERTIES(ours), "av.y", "negval");
    mlt_properties_set(MLT_FILTER_PROPERTIES(ours), "av.u", "val");
    mlt_properties_set(MLT_FILTER_PROPERTIES(ours), "av.v", "val");
    uint8_t *got = ours ? every_value(prof, ours) : NULL;
    CHECK(got && got[16] == 235 && got[235] == 16 && got[100] == 151 && got[256 + 40] == 40,
          "lut: another expression (negval): %d %d %d %d", got ? got[16] : -1, got ? got[235] : -1, got ? got[100] : -1,
          got ? got[256 + 40] : -1);
    free(got);
    mlt_filter_close(ours);
}

static void colours(const char *a, const char *b, const char *out)
{
    re_engine_io io = {show, NULL, clk, NULL, 48000, 2, NULL};
    re_project *p = re_project_new();
    re_project_add(p, a, -1);
    re_project_add(p, b, -1);
    re_engine *e = re_engine_open_producer(re_project_profile(p), re_project_producer(p), 1, &io);
    luts(re_project_profile(p));
    int y0 = luma_at(e, 10), cb0 = chroma(0), cr0 = chroma(1), yb = luma_at(e, 100);
    re_colour c, g;
    re_colour_none(&c);
    re_item it;
    re_project_item(p, 0, &it);
    CHECK(!it.coloured && !re_project_colour(p, 0, &g) && re_colour_is_none(&g) && re_project_colour(p, 5, &g) == -1,
          "colour: none at first");
    c.brightness = 50;
    CHECK(re_project_set_colour(p, 0, &c) == 1 && re_project_set_colour(p, 0, &c) == 0, "colour: brighter (once)");
    re_engine_refresh(e);
    int y1 = luma_at(e, 10), yb1 = luma_at(e, 100);
    CHECK(y1 > y0 + 40 && y1 < y0 + 70 && abs(yb1 - yb) <= 1, "colour: brighter: luma %d (was %d), the next clip %d (%d)",
          y1, y0, yb1, yb);
    re_colour_none(&c);
    c.saturation = 0;
    re_project_set_colour(p, 0, &c);
    re_engine_refresh(e);
    luma_at(e, 10);
    int cbg = chroma(0), crg = chroma(1);
    CHECK(abs(cbg - 128) <= 2 && abs(crg - 128) <= 2 && abs(cr0 - 128) > 50, "colour: grey: Cb %d Cr %d (was %d %d)",
          cbg, crg, cb0, cr0);
    c.warmth = 100;
    re_project_set_colour(p, 0, &c);
    re_engine_refresh(e);
    luma_at(e, 10);
    CHECK(chroma(1) > 140 && chroma(0) < 116, "colour: warm grey: Cb %d Cr %d", chroma(0), chroma(1));
    re_project_item(p, 0, &it);
    CHECK(it.coloured, "colour: the item says so");
    /* kept in range; looks */
    re_colour wild = {500, -3, 900, -400, 250};
    re_project_set_colour(p, 0, &wild);
    re_project_colour(p, 0, &g);
    CHECK(g.brightness == 100 && g.contrast == 0 && g.saturation == 200 && g.warmth == -100 && g.midtones == 100,
          "colour: kept in range: %d %d %d %d %d", g.brightness, g.contrast, g.saturation, g.warmth, g.midtones);
    re_colour_look(6, &g);
    CHECK(re_colour_look_of(&g) == 6 && !strcmp(re_colour_looks[6], "Sepia") && g.saturation == 0 && g.warmth > 0,
          "colour: the looks");
    re_colour_look(0, &g);
    CHECK(re_colour_is_none(&g) && re_colour_look_of(&wild) == -1, "colour: no look");
    CHECK(re_project_undo(p) && !re_project_colour(p, 0, &g) && g.saturation == 0 && g.warmth == 100,
          "colour: undone: %d %d", g.saturation, g.warmth);
    re_engine_close(e); /* (undo made the project again: the engine had the old one) */
    e = re_engine_open_producer(re_project_profile(p), re_project_producer(p), 1, &io);
    luma_at(e, 10);
    CHECK(chroma(1) > 140 && chroma(0) < 116, "colour: undone, shown: Cb %d Cr %d", chroma(0), chroma(1));
    /* a split: both parts */
    CHECK(re_project_split(p, 30) && !strcmp(layout(p), "c30 c45 c75"), "colour: split: %s", layout(p));
    re_colour g2;
    re_project_colour(p, 0, &g);
    re_project_colour(p, 1, &g2);
    CHECK(!memcmp(&g, &g2, sizeof(g)) && g.warmth == 100, "colour: both parts of the split");
    /* a dissolve (overlapped) into the next clip: its end keeps the colour */
    int mx = re_project_dissolve(p, 1, 20, 1), mid = -1;
    CHECK(mx >= 0 && !re_project_item(p, mx, &it) && it.mix, "colour: a dissolve (%d: %s)", mx, layout(p));
    if (mx >= 0)
        mid = it.start + it.length / 2;
    re_engine_refresh(e);
    luma_at(e, mid);
    int cr_with = chroma(1);
    re_colour none;
    re_colour_none(&none);
    re_project_set_colour(p, 1, &none);
    re_engine_refresh(e);
    luma_at(e, mid);
    int cr_without = chroma(1);
    CHECK(abs(cr_with - cr_without) > 20, "colour: through the dissolve: Cr %d with, %d without (%s)", cr_with,
          cr_without, layout(p));
    re_project_undo(p);
    /* a speed change, copy and paste */
    CHECK(re_project_speed(p, 0, 50) == 1 && !re_project_colour(p, 0, &g) && g.warmth == 100 && g.saturation == 0,
          "colour: kept at 50%%: %d %d", g.warmth, g.saturation);
    re_copy *cp = re_project_copy(p, RE_COPY_CLIP, 0, 0);
    int track = 0;
    CHECK(cp && re_project_paste(p, cp, 0, &track) == 0 && !re_project_colour(p, 0, &g) && g.warmth == 100,
          "colour: pasted: %d", g.warmth);
    re_copy_free(cp);
    /* saved, opened */
    re_engine_close(e);
    CHECK(re_project_save(p, out) == 0 && count(out, "reeleditColour") >= 3, "colour: saved: %d",
          count(out, "reeleditColour"));
    re_project_close(p);
    p = re_project_open(out, 1);
    CHECK(p && !re_project_colour(p, 0, &g) && g.warmth == 100 && g.saturation == 0, "colour: opened: %d %d",
          p ? g.warmth : -1, p ? g.saturation : -1);
    e = re_engine_open_producer(re_project_profile(p), re_project_producer(p), 1, &io);
    luma_at(e, 5);
    CHECK(chroma(1) > 140, "colour: opened, shown: Cr %d", chroma(1));
    re_engine_close(e);
    re_project_close(p);
}

/* ---- sound clean-up: a clip panned (one side, then the other); a sound's
   rumble cut (a 50 Hz hum much quieter), its voice made clearer (a 3 kHz
   tone louder), its quiet background turned down (a quiet tone quieter);
   kept by a split, copy and paste, saving and opening; one undo each;
   the normalising level from peaks */
/* ---- pan and zoom: a clip zoomed in or panned across over its length,
   through trims, splits, undo, saving, a speed change and a dissolve */
static int ramp_y(int x) /* (ramp.png's luma at x, as the engine shows it: video range) */
{
    return 16 + (219 * (x * 255 / 319) + 127) / 255;
}

/* scale.c: a plane copied as it is at 1:1, and twice the size between its pixels */
static void scale_planes(void)
{
    uint8_t src[16 * 8], dst[32 * 16];
    for (int i = 0; i < 16 * 8; i++)
        src[i] = (uint8_t) (i * 7);
    memset(dst, 0, sizeof(dst));
    re_scale_plane(src, 16, 8, 16, dst, 32, 0, 0, 16, 8, 0, 0, 1, 1);
    int same = 1;
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 16; x++)
            same &= dst[y * 32 + x] == src[y * 16 + x];
    CHECK(same && dst[16] == 0, "scale: 1:1 not a copy (or past its edge: %d)", dst[16]);
    uint8_t ramp[8] = {0, 40, 80, 120, 160, 200, 240, 250}, out[16];
    re_scale_plane(ramp, 8, 1, 8, out, 16, 0, 0, 16, 1, 0, 0, 0.5, 1);
    /* (destination x shows source (x + 0.5) / 2 - 0.5: x 3 shows 1.25, a quarter of the way from 40 to 80) */
    CHECK(out[0] == 0 && out[3] == 50 && out[4] == 70 && out[15] == 250, "scale: twice the size: %d %d %d %d", out[0],
          out[3], out[4], out[15]);
    /* re_scale_fit: a quarter the height, the width kept: the means of each four rows */
    uint8_t tall[4 * 8], flat[4 * 2];
    for (int i = 0; i < 4 * 8; i++)
        tall[i] = (uint8_t) ((i / 4) * 20 + (i % 4));
    CHECK(!re_scale_fit(tall, 4, 8, flat, 4, 2) && flat[0] == 30 && flat[3] == 33 && flat[4] == 110,
          "scale: a quarter the height: %d %d %d (30 33 110)", flat[0], flat[3], flat[4]);
}


/* MLT's swscale filter (patch 0014): a preview's yuv420p scaled by
   fast_scale.c, near what swscale makes; its alpha scaled too; and swscale
   still used when the colours change */
static uint8_t *swscaled(mlt_profile prof, int fast, const char *cs, int ow, int oh, uint8_t **alpha, int noisy)
{
    int iw = 128, ih = 72, isize = iw * ih * 3 / 2;
    mlt_frame fr = mlt_frame_init(NULL);
    uint8_t *buf = mlt_pool_alloc(isize), *a = mlt_pool_alloc(iw * ih);
    for (int y = 0; y < ih; y++)
        for (int x = 0; x < iw; x++) {
            buf[y * iw + x] = (uint8_t) (40 + x + y + ((x / 8 + y / 8) & 1) * 30 + (noisy ? (x * x + 3 * y) % 5 * 6 : 0));
            a[y * iw + x] = (uint8_t) (x < 64 ? 255 : 0);
        }
    for (int y = 0; y < ih / 2; y++)
        for (int x = 0; x < iw / 2; x++) {
            buf[iw * ih + y * iw / 2 + x] = (uint8_t) (60 + 2 * x);
            buf[iw * ih + iw * ih / 4 + y * iw / 2 + x] = (uint8_t) (200 - 3 * y);
        }
    mlt_frame_set_image(fr, buf, isize, mlt_pool_release);
    mlt_frame_set_alpha(fr, a, iw * ih, mlt_pool_release);
    mlt_properties fp = MLT_FRAME_PROPERTIES(fr);
    mlt_properties_set_int(fp, "format", mlt_image_yuv420p);
    mlt_properties_set_int(fp, "width", iw);
    mlt_properties_set_int(fp, "height", ih);
    mlt_properties_set(fp, "colorspace", cs);
    mlt_properties_set(fp, "consumer.rescale", "bilinear");
    mlt_properties_set_int(fp, "consumer.fast_scale", fast);
    mlt_filter f = mlt_factory_filter(prof, "swscale", NULL);
    mlt_filter_process(f, fr);
    mlt_image_format want = mlt_image_yuv420p;
    uint8_t *img = NULL, *copy = NULL;
    int w = ow, h = oh, size = 0;
    mlt_frame_get_image(fr, &img, &want, &w, &h, 0);
    uint8_t *al = mlt_frame_get_alpha_size(fr, &size);
    if (img && want == mlt_image_yuv420p && w == ow && h == oh) {
        copy = malloc(ow * oh * 3 / 2);
        memcpy(copy, img, ow * oh * 3 / 2);
    }
    *alpha = NULL;
    if (al && size == ow * oh) {
        *alpha = malloc(size);
        memcpy(*alpha, al, size);
    }
    mlt_frame_close(fr);
    mlt_filter_close(f);
    return copy;
}

static void fast_scale(mlt_profile prof)
{
    static const int sizes[][2] = {{32, 18}, {96, 54}, {200, 112}};
    for (int k = 0; k < 3; k++) {
        int ow = sizes[k][0], oh = sizes[k][1], n = ow * oh * 3 / 2;
        uint8_t *af, *as;
        uint8_t *f = swscaled(prof, 1, "601", ow, oh, &af, k == 0), *s = swscaled(prof, 0, "601", ow, oh, &as, k == 0);
        long sum = 0;
        int most = 0;
        for (int i = 0; f && s && i < n; i++) {
            int d = abs(f[i] - s[i]);
            sum += d;
            most = d > most ? d : most;
        }
        if (k == 0) { /* (a quarter of the size: each pixel the mean of its 4x4, sharper than swscale's) */
            int bad = 0, got = 0, want = 0;
            for (int y = 0; f && y < oh; y++)
                for (int x = 0; x < ow; x++) {
                    int t = 0;
                    for (int j = 0; j < 4; j++)
                        for (int i = 0; i < 4; i++) {
                            int sx = 4 * x + i, sy = 4 * y + j;
                            t += (uint8_t) (40 + sx + sy + ((sx / 8 + sy / 8) & 1) * 30 + (sx * sx + 3 * sy) % 5 * 6);
                        }
                    if (abs(f[y * ow + x] - (t + 8) / 16) > 1 && !bad++) {
                        got = f[y * ow + x];
                        want = (t + 8) / 16;
                    }
                }
            CHECK(f && !bad, "fast scale: a quarter the size not 4x4 means: %d wrong (%d, want %d)", bad, got, want);
        } else
            CHECK(f && s && sum <= n * 2 && most <= 24, "fast scale: %dx%d not near swscale's: mean %.2f, most %d", ow,
                  oh, f && s ? (double) sum / n : -1.0, most);
        CHECK(af && af[0] == 255 && af[ow * oh - 1] == 0 && af[ow / 4] == 255 && af[ow * 3 / 4] == 0,
              "fast scale: %dx%d alpha not scaled", ow, oh);
        free(f);
        free(s);
        free(af);
        free(as);
    }
    {   /* (709 into the 601 here: left to swscale, which changes the colours; ours wouldn't) */
        uint8_t *a1, *a2;
        uint8_t *f = swscaled(prof, 1, "709", 96, 54, &a1, 0), *n = swscaled(prof, 1, "601", 96, 54, &a2, 0);
        int moved = f && n && memcmp(f + 96 * 54, n + 96 * 54, 96 * 54 / 2);
        CHECK(moved, "fast scale: 709 into 601 not left to swscale");
        free(f);
        free(n);
        free(a1);
        free(a2);
    }
}

/* MLT's resize filter (patch 0015): a 4:3 yuv420p picture in the 16:9 frame
   padded as yuv420p (not made yuv422 for it), at the middle, its alpha too */
static void resize_pads(mlt_profile prof)
{
    int iw = 240, ih = 180, ow = prof->width, oh = prof->height, isize = iw * ih * 3 / 2;
    mlt_frame fr = mlt_frame_init(NULL);
    uint8_t *buf = mlt_pool_alloc(isize), *a = mlt_pool_alloc(iw * ih);
    memset(buf, 200, iw * ih);
    memset(buf + iw * ih, 90, iw * ih / 4);
    memset(buf + iw * ih * 5 / 4, 170, iw * ih / 4);
    memset(a, 255, iw * ih);
    mlt_frame_set_image(fr, buf, isize, mlt_pool_release);
    mlt_frame_set_alpha(fr, a, iw * ih, mlt_pool_release);
    mlt_properties fp = MLT_FRAME_PROPERTIES(fr);
    mlt_properties_set_int(fp, "format", mlt_image_yuv420p);
    mlt_properties_set_int(fp, "width", iw);
    mlt_properties_set_int(fp, "height", ih);
    mlt_properties_set_double(fp, "aspect_ratio", 1.0);
    mlt_properties_set(fp, "consumer.rescale", "bilinear");
    mlt_filter f = mlt_factory_filter(prof, "resize", NULL);
    mlt_filter_process(f, fr);
    mlt_image_format want = mlt_image_yuv420p;
    uint8_t *img = NULL;
    int w = ow, h = oh, size = 0;
    mlt_frame_get_image(fr, &img, &want, &w, &h, 0);
    uint8_t *al = mlt_frame_get_alpha_size(fr, &size);
    int ox = (ow - iw) / 2, ok = img && want == mlt_image_yuv420p && w == ow && h == oh;
    const uint8_t *u = ok ? img + ow * oh : NULL, *v = ok ? u + ow * oh / 4 : NULL;
    CHECK(ok && img[ow * 90 + 2] == 16 && img[ow * 90 + ox] == 200 && img[ow * 90 + ox - 1] == 16
              && img[ow * 90 + ox + iw - 1] == 200 && img[ow * 90 + ox + iw] == 16 && u[45 * ow / 2 + 1] == 128
              && u[45 * ow / 2 + ox / 2] == 90 && v[45 * ow / 2 + ox / 2 + iw / 2 - 1] == 170
              && v[45 * ow / 2 + ox / 2 + iw / 2] == 128,
          "resize: 4:3 in 16:9 not padded as yuv420p (%s %dx%d)", mlt_image_format_name(want), w, h);
    CHECK(al && size == ow * oh && al[ow * 90 + 2] == 0 && al[ow * 90 + ox] == 255 && al[ow * 90 + ox + iw] == 0,
          "resize: the alpha not padded with it");
    mlt_frame_close(fr);
    mlt_filter_close(f);
}

static void motion(const char *a, const char *ramp, const char *out)
{
    scale_planes();
    re_engine_io io = {show, NULL, clk, NULL, 48000, 2, NULL};
    re_project *p = re_project_new();
    re_project_add(p, a, -1);    /* (320x180: the project's size) */
    re_project_add(p, ramp, -1); /* 1 */
    re_item it;
    re_project_item(p, 1, &it);
    int s = it.start, n = it.length;
    re_engine *e = re_engine_open_producer(re_project_profile(p), re_project_producer(p), 1, &io);
    mlt_filter ours = mlt_factory_filter(re_project_profile(p), "affine", NULL);
    CHECK(ours && mlt_properties_get_int(MLT_FILTER_PROPERTIES(ours), "_reeledit_affine"),
          "motion: affine is the plus module's, not ours");
    mlt_filter_close(ours);
    fast_scale(re_project_profile(p));
    resize_pads(re_project_profile(p));
    int l0 = luma_xy(e, s + 2, 2, 90), m0 = luma_xy(e, s + 2, 160, 90);
    CHECK(it.picture && !it.moving && abs(l0 - ramp_y(2)) <= 3 && abs(m0 - ramp_y(160)) <= 3,
          "motion: the picture as it is: %d at the left, %d in the middle (picture %d)", l0, m0, it.picture);
    re_motion m, g;
    CHECK(!re_project_motion(p, 1, &g) && g.kind == 0 && re_project_motion(p, 9, &g) == -1, "motion: none at first");
    m.kind = 1; /* zoom in, to twice the size */
    m.amount = 100;
    CHECK(re_project_set_motion(p, 1, &m) == 1 && re_project_set_motion(p, 1, &m) == 0, "motion: zoom in (once)");
    re_engine_refresh(e);
    int la = luma_xy(e, s, 2, 90), lh = luma_xy(e, s + n / 2, 2, 90), lz = luma_xy(e, s + n - 1, 2, 90);
    int mz = luma_xy(e, s + n - 1, 160, 90);
    /* (at the end the left edge shows the picture's x 80; halfway, 1.5 times: x 54) */
    CHECK(abs(la - ramp_y(2)) <= 3 && abs(lh - ramp_y(54)) <= 4 && abs(lz - ramp_y(81)) <= 4 && abs(mz - ramp_y(160)) <= 3,
          "motion: zoomed in: the left edge %d, %d, %d (want %d, %d, %d); the middle %d", la, lh, lz, ramp_y(2),
          ramp_y(54), ramp_y(81), mz);
    re_project_item(p, 1, &it);
    CHECK(it.moving, "motion: the item doesn't say it moves");
    /* trimmed: all of the motion still there */
    re_project_begin(p);
    re_project_set_in_out(p, 1, it.in, it.in + n / 2 - 1);
    re_project_end(p);
    re_engine_refresh(e);
    lz = luma_xy(e, s + n / 2 - 1, 2, 90);
    CHECK(abs(lz - ramp_y(81)) <= 4, "motion: trimmed: the left edge at its end %d (want %d)", lz, ramp_y(81));
    re_project_undo(p);
    re_engine_close(e);
    e = re_engine_open_producer(re_project_profile(p), re_project_producer(p), 1, &io);
    /* pan left to right */
    m.kind = 3;
    m.amount = 100;
    re_project_set_motion(p, 1, &m);
    re_engine_refresh(e);
    la = luma_xy(e, s, 2, 90);
    int ra = luma_xy(e, s, 317, 90);
    lz = luma_xy(e, s + n - 1, 2, 90);
    int rz = luma_xy(e, s + n - 1, 317, 90);
    CHECK(abs(la - ramp_y(1)) <= 4 && abs(ra - ramp_y(158)) <= 4 && abs(lz - ramp_y(161)) <= 4 && abs(rz - ramp_y(318)) <= 4,
          "motion: panned: left %d right %d at first, %d %d at the end", la, ra, lz, rz);
    /* split: each part all of it */
    re_project_split(p, s + n / 2);
    re_engine_refresh(e);
    int l1 = luma_xy(e, s + n / 2 - 1, 2, 90), l2 = luma_xy(e, s + n / 2, 2, 90), l3 = luma_xy(e, s + n - 1, 2, 90);
    re_project_motion(p, 2, &g);
    CHECK(g.kind == 3 && g.amount == 100 && abs(l1 - ramp_y(161)) <= 4 && abs(l2 - ramp_y(1)) <= 4
              && abs(l3 - ramp_y(161)) <= 4,
          "motion: split: the second part %d; left edges %d %d %d", g.kind, l1, l2, l3);
    re_project_undo(p);
    re_project_motion(p, 1, &g);
    CHECK(g.kind == 3 && re_project_items(p) == 2, "motion: split undone");
    /* saved and opened: kept (MLT's affine, as Shotcut's) */
    CHECK(!re_project_save(p, out) && count(out, "mlt_service\">affine<") == 1 && count(out, "affineSizePosition") == 1,
          "motion: saved: %d affine filters", count(out, "mlt_service\">affine<"));
    re_engine_close(e);
    re_project_close(p);
    p = re_project_open(out, 1);
    CHECK(p && !re_project_motion(p, 1, &g) && g.kind == 3 && g.amount == 100, "motion: opened: %d", p ? g.kind : -9);
    e = re_engine_open_producer(re_project_profile(p), re_project_producer(p), 1, &io);
    lz = luma_xy(e, s + n - 1, 2, 90);
    CHECK(abs(lz - ramp_y(161)) <= 4, "motion: opened: the left edge at the end %d", lz);
    /* a dissolve into the next clip: the picture held at its last rect through it (nothing jumps) */
    re_project_add(p, ramp, -1);
    int d = re_project_dissolve(p, 1, 10, 0);
    re_engine_refresh(e);
    re_item di;
    re_project_item(p, d, &di);
    re_project_item(p, 1, &it);
    int before = luma_xy(e, it.start + it.length - 1, 2, 90), during = luma_xy(e, di.start + di.length / 2, 2, 90);
    /* (half the held picture's x 161, half the next one's x 2) */
    int want = (ramp_y(161) + ramp_y(2)) / 2;
    CHECK(d > 0 && abs(before - ramp_y(161)) <= 4 && abs(during - want) <= 8,
          "motion: through a dissolve: %d before it, %d in it (want about %d)", before, during, want);
    /* none: taken off */
    re_motion_none(&m);
    re_project_set_motion(p, 1, &m);
    re_engine_refresh(e);
    re_project_item(p, 1, &it);
    lz = luma_xy(e, it.start + it.length - 1, 2, 90);
    CHECK(!it.moving && abs(lz - ramp_y(2)) <= 3, "motion: none again: %d", lz);
    /* a video clip at another speed keeps its motion */
    m.kind = 1;
    m.amount = 50;
    re_project_set_motion(p, 0, &m);
    CHECK(re_project_speed(p, 0, 200) == 1 && !re_project_motion(p, 0, &g) && g.kind == 1 && g.amount == 50,
          "motion: kept through a speed change: %d %d", g.kind, g.amount);
    re_engine_close(e);
    re_project_close(p);
}

/* ---- freeze frames and colour clips: put in, played, saved, opened, undone */
static void freezes(const char *numbered, const char *pic, const char *out)
{
    re_engine_io io = {show, NULL, clk, NULL, 48000, 2, NULL};
    CHECK(re_project_add_fill(re_project_new(), 0, 0, 0) == -1, "colour clip: put in an empty project"); /* (leaked) */
    re_project *p = re_project_new();
    re_project_add(p, numbered, -1);
    int len = re_project_length(p), two = re_project_frames(p, 2);
    re_engine *e = re_engine_open_producer(re_project_profile(p), re_project_producer(p), 1, &io);
    int y10 = luma_at(e, 10), y11 = luma_at(e, 11), y30 = luma_at(e, 30);
    int f = re_project_freeze(p, 10, 0);
    re_item it;
    re_project_item(p, f, &it);
    CHECK(f == 1 && re_project_items(p) == 3 && it.held && it.held_frame == 10 && it.picture && !it.sound
              && it.length == two && re_project_length(p) == len + two && re_item_file_frame(&it, 5) == 10
              && !strncmp(it.name, "Freeze: ", 8),
          "freeze: at 10: item %d of %d, held %d (frame %d), %d long (%s)", f, re_project_items(p), it.held,
          it.held_frame, it.length, it.name);
    re_engine_close(e);
    e = re_engine_open_producer(re_project_profile(p), re_project_producer(p), 1, &io);
    int h0 = luma_at(e, 10), h1 = luma_at(e, 10 + two - 1), after = luma_at(e, 10 + two), next = luma_at(e, 11 + two);
    CHECK(y10 != y11 && y10 != y30 && abs(h0 - y10) <= 2 && abs(h1 - y10) <= 2 && abs(after - y10) <= 2
              && abs(next - y11) <= 2,
          "freeze: played: %d %d (frame 10's %d), then %d %d (10 and 11: %d %d)", h0, h1, y10, after, next, y10, y11);
    CHECK(re_project_speed(p, f, 200) == 0 && re_project_freeze(p, 12, 0) == -1, "freeze: a speed, or frozen again");
    CHECK(!re_project_save(p, out) && count(out, "reeleditFreeze") == 1, "freeze: saved");
    re_engine_close(e);
    re_project_close(p);
    p = re_project_open(out, 1);
    re_project_item(p, 1, &it);
    CHECK(p && it.held && it.held_frame == 10 && it.length == two, "freeze: opened: held %d at %d", it.held, it.held_frame);
    e = re_engine_open_producer(re_project_profile(p), re_project_producer(p), 1, &io);
    h1 = luma_at(e, 10 + two - 1);
    CHECK(abs(h1 - y10) <= 2, "freeze: opened, played: %d (%d)", h1, y10);
    CHECK(re_project_undo(p) == 0 && re_project_remove(p, 1, 1) && re_project_length(p) == len, "freeze: taken out");
    /* a colour clip at the end, white, then blue */
    int c = re_project_add_fill(p, len, 25, 0xFFFFFF);
    re_project_item(p, c, &it);
    CHECK(c == 2 && it.fill == 0xFFFFFF && it.picture && !it.sound && it.length == 25 && !strcmp(it.name, "White")
              && !re_project_item_file(p, c),
          "colour clip: item %d, colour %06x, %d long, %s; picture %d, sound %d, file %s", c, it.fill, it.length,
          it.name, it.picture, it.sound, re_project_item_file(p, c) ? re_project_item_file(p, c) : "none");
    re_engine_refresh(e);
    int w = luma_at(e, len + 5);
    CHECK(w >= 230, "colour clip: white: %d", w);
    CHECK(re_project_set_fill(p, c, 0x2050C0) == 1 && re_project_set_fill(p, c, 0x2050C0) == 0, "colour clip: blue (once)");
    re_engine_refresh(e);
    int b = luma_at(e, len + 5), cb = chroma(0);
    re_project_item(p, c, &it);
    CHECK(b > 40 && b < 120 && cb > 150 && it.fill == 0x2050C0 && !strcmp(it.name, "Blue"),
          "colour clip: blue: luma %d Cb %d (%s)", b, cb, it.name);
    CHECK(re_project_speed(p, c, 50) == 0 && re_project_freeze(p, len + 5, 0) == -1, "colour clip: a speed, or frozen");
    re_project_undo(p);
    re_project_item(p, c, &it);
    CHECK(it.fill == 0xFFFFFF, "colour clip: undone: %06x", it.fill);
    CHECK(!re_project_save(p, out), "colour clip: saved");
    re_engine_close(e);
    re_project_close(p);
    p = re_project_open(out, 1);
    re_project_item(p, 2, &it);
    CHECK(p && it.fill == 0xFFFFFF && it.length == 25, "colour clip: opened: %06x, %d long", it.fill, it.length);
    re_project_close(p);
    /* a picture isn't frozen */
    p = re_project_new();
    re_project_add(p, pic, -1);
    CHECK(re_project_freeze(p, 5, 0) == -1, "freeze: a picture");
    re_project_close(p);
}

static int chan_peak(re_project *p, int frame, int which);

/* ---- keyframes: an overlay moving from the top left corner to the whole frame, fading to half */
static void keyframes(const char *a, const char *logo, const char *out)
{
    re_engine_io io = {show, NULL, clk, NULL, 48000, 2, NULL};
    re_project *p = re_project_new();
    re_project_add(p, a, -1);
    re_project_add(p, a, -1);
    int ov = re_project_overlay_add(p, logo, 10, 50);
    re_okey k0 = {0, RE_PLACE_TOP_LEFT, 20, 100}, k1 = {40, RE_PLACE_FULL, 100, 50}, v;
    re_overlay o;
    CHECK(ov == 0 && re_project_overlay_keys(p, 0, NULL, 0) == 0, "keyframes: none at first");
    CHECK(re_project_overlay_key_set(p, 0, &k0) == 1 && re_project_overlay_key_set(p, 0, &k1) == 1
              && re_project_overlay_key_set(p, 0, &k1) == 0 && !re_project_overlay(p, 0, &o) && o.keys == 2,
          "keyframes: two set (once): %d", o.keys);
    re_engine *e = re_engine_open_producer(re_project_profile(p), re_project_producer(p), 1, &io);
    int tl = luma_xy(e, 10, 40, 27), mid0 = luma_xy(e, 10, 160, 90);
    int mid1 = luma_xy(e, 50, 160, 90), corner1 = luma_xy(e, 50, 2, 2), mid_half = luma_xy(e, 30, 160, 90);
    CHECK(tl > 220 && abs(mid0 - 81) <= 6, "keyframes: the first: the logo at the top left (%d), the middle red (%d)", tl,
          mid0);
    CHECK(abs(mid1 - 158) <= 10 && abs(corner1 - 81) <= 6, "keyframes: the second: the whole frame at half (%d), red at its corner (%d)",
          mid1, corner1);
    CHECK(abs(mid_half - 196) <= 14, "keyframes: halfway: growing, three quarters there: %d", mid_half);
    CHECK(!re_project_overlay_at_frame(p, 0, 20, &v) && v.place == RE_PLACE_TOP_LEFT && v.size == 60 && v.opacity == 75,
          "keyframes: at 20: place %d size %d opacity %d", v.place, v.size, v.opacity);
    /* a fade in to frame 20, halfway between the keyframes: the composite given the box there */
    re_project_overlay_fade(p, 0, 0, 20);
    re_engine_refresh(e);
    int at20 = luma_xy(e, 30, 160, 90);
    CHECK(abs(at20 - 196) <= 14, "keyframes: with a fade in, at its end (halfway between them): %d", at20);
    re_project_overlay_fade(p, 0, 0, 0);
    /* a fade out still fades it */
    re_project_overlay_fade(p, 0, 1, 10);
    re_engine_refresh(e);
    int faded = luma_xy(e, 59, 160, 90);
    CHECK(abs(faded - 81) <= 12, "keyframes: faded out at its end: %d", faded);
    re_project_overlay_fade(p, 0, 1, 0);
    /* copied and pasted, saved and opened */
    re_copy *c = re_project_copy(p, RE_COPY_OVERLAY, 0, 0);
    int t = 0;
    int pasted = re_project_paste(p, c, 80, &t);
    re_copy_free(c);
    re_okey got[RE_OKEYS];
    CHECK(pasted == 1 && re_project_overlay_keys(p, 1, got, RE_OKEYS) == 2 && got[1].frame == 40 && got[1].opacity == 50,
          "keyframes: pasted: %d", pasted);
    CHECK(!re_project_save(p, out) && count(out, "shotcut:reeledit_keys") == 2, "keyframes: saved");
    re_engine_close(e);
    re_project_close(p);
    p = re_project_open(out, 1);
    CHECK(p && re_project_overlay_keys(p, 0, got, RE_OKEYS) == 2 && got[0].place == RE_PLACE_TOP_LEFT && got[1].size == 100,
          "keyframes: opened");
    e = re_engine_open_producer(re_project_profile(p), re_project_producer(p), 1, &io);
    mid1 = luma_xy(e, 50, 160, 90);
    CHECK(abs(mid1 - 158) <= 10, "keyframes: opened, played: %d", mid1);
    /* one taken away, undone; all taken away: the first's settings the overlay's own */
    CHECK(re_project_overlay_key_remove(p, 0, 40) == 1 && re_project_overlay_keys(p, 0, got, RE_OKEYS) == 1
              && re_project_overlay_key_remove(p, 0, 7) == 0,
          "keyframes: one taken away");
    re_project_undo(p);
    CHECK(re_project_overlay_keys(p, 0, got, RE_OKEYS) == 2, "keyframes: undone");
    CHECK(re_project_overlay_keys_clear(p, 0) == 1 && !re_project_overlay(p, 0, &o) && o.keys == 0
              && o.place == RE_PLACE_TOP_LEFT && o.size == 20,
          "keyframes: cleared: place %d size %d", o.place, o.size);
    re_engine_close(e);
    re_project_close(p);
}

/* ---- the plus module's: effects, green screen, the loudness evened out, a countdown */
static void extras(const char *a, const char *b, const char *green, const char *quiet, const char *out)
{
    re_engine_io io = {show, NULL, clk, NULL, 48000, 2, NULL};
    re_project *p = re_project_new();
    re_project_add(p, a, -1);
    re_project_add(p, b, -1);
    re_engine *e = re_engine_open_producer(re_project_profile(p), re_project_producer(p), 1, &io);
    int y0 = luma_xy(e, 10, 160, 90);
    CHECK(re_project_effect(p, 0) == 0 && re_project_effect(p, 9) == -1, "effect: none at first");
    CHECK(re_project_set_effect(p, 0, 1) == 1 && re_project_set_effect(p, 0, 1) == 0, "effect: negative (once)");
    re_engine_refresh(e);
    int neg = luma_xy(e, 10, 160, 90), other = luma_xy(e, 100, 160, 90);
    re_item it;
    re_project_item(p, 0, &it);
    CHECK(abs(neg - (251 - y0)) <= 8 && it.effect == 1 && other < 60, "effect: negative: %d (was %d); the next clip %d", neg,
          y0, other);
    /* (through a dissolve: the clip before still negative there) */
    int dm = re_project_dissolve(p, 0, 10, 1);
    re_item di;
    re_project_item(p, dm, &di);
    re_engine_refresh(e);
    int in_mix = luma_xy(e, di.start + di.length / 2, 160, 90);
    CHECK(dm > 0 && abs(in_mix - (neg + other) / 2) <= 10, "effect: through a dissolve: %d (want about %d)", in_mix,
          (neg + other) / 2);
    re_project_undo(p);
    re_engine_close(e);
    e = re_engine_open_producer(re_project_profile(p), re_project_producer(p), 1, &io);
    re_project_set_effect(p, 0, 3);
    re_engine_refresh(e);
    int post = luma_xy(e, 10, 160, 90);
    CHECK(post <= 20, "effect: posterised: %d (red's 81 is below the middle: black)", post);
    re_project_set_effect(p, 0, 2);
    re_engine_refresh(e);
    int sketch = luma_xy(e, 10, 160, 90);
    {   /* (ours, not plus's; its yuv420p and yuv422 drawings the same, on a picture with edges) */
        mlt_filter lf = mlt_factory_filter(re_project_profile(p), "charcoal", NULL);
        CHECK(lf && mlt_properties_get(MLT_FILTER_PROPERTIES(lf), "_reeledit_look"), "effect: charcoal is plus's");
        int same = 1;
        uint8_t y420[64 * 36];
        for (int fmt = 0; fmt < 2 && lf; fmt++) {
            mlt_producer pic = mlt_factory_producer(re_project_profile(p), "color", "#ff000000");
            mlt_filter box = mlt_factory_filter(re_project_profile(p), "invert", NULL); /* (not it: a box drawn below) */
            (void) box;
            mlt_filter_close(box);
            mlt_producer_attach(pic, lf);
            mlt_frame fr = NULL;
            mlt_service_get_frame(MLT_PRODUCER_SERVICE(pic), &fr, 0);
            mlt_image_format want = fmt ? mlt_image_yuv422 : mlt_image_yuv420p;
            uint8_t *img = NULL;
            int fw = 64, fh = 36;
            mlt_frame_get_image(fr, &img, &want, &fw, &fh, 0);
            for (int i = 0; img && i < fw * fh; i++) {
                int v = fmt ? img[2 * i] : img[i];
                if (!fmt)
                    y420[i] = (uint8_t) v;
                else if (v != y420[i]) {
                    if (same)
                        printf("charcoal differs at %d: %d (yuv422) %d (yuv420p)\n", i, v, y420[i]);
                    same = 0;
                }
            }
            CHECK(img && (fmt ? want == mlt_image_yuv422 : want == mlt_image_yuv420p), "effect: charcoal's form %d", want);
            mlt_frame_close(fr);
            mlt_producer_detach(pic, lf);
            mlt_producer_close(pic);
        }
        /* (flat black: white inside, dark lines at its edges, where what's beyond counts as white) */
        CHECK(same && y420[0] < 100 && y420[64 * 18 + 32] == 235,
              "effect: charcoal's yuv420p and yuv422 differ, or flat black isn't white inside, edged: %d, %d",
              y420[64 * 18 + 32], y420[0]);
        /* (a known answer: a step of 10 across the middle; plus's sums give 251 - 1.5 * isqrt(1700) there) */
        mlt_frame fr = mlt_frame_init(NULL);
        int fw = 64, fh = 36, fsize = fw * fh * 3 / 2;
        uint8_t *buf = mlt_pool_alloc(fsize);
        for (int i = 0; i < fw * fh; i++)
            buf[i] = (uint8_t) (i % fw < 32 ? 100 : 110);
        memset(buf + fw * fh, 128, fsize - fw * fh);
        mlt_frame_set_image(fr, buf, fsize, mlt_pool_release);
        mlt_properties_set_int(MLT_FRAME_PROPERTIES(fr), "format", mlt_image_yuv420p);
        mlt_properties_set_int(MLT_FRAME_PROPERTIES(fr), "width", fw);
        mlt_properties_set_int(MLT_FRAME_PROPERTIES(fr), "height", fh);
        mlt_filter_process(lf, fr);
        mlt_image_format want = mlt_image_yuv420p;
        uint8_t *img = NULL;
        mlt_frame_get_image(fr, &img, &want, &fw, &fh, 0);
        CHECK(img && img[18 * 64 + 31] == 189 && img[18 * 64 + 32] == 189 && img[18 * 64 + 10] == 235,
              "effect: charcoal at a step of 10: %d %d (want 189), flat %d (235)", img ? img[18 * 64 + 31] : -1,
              img ? img[18 * 64 + 32] : -1, img ? img[18 * 64 + 10] : -1);
        mlt_frame_close(fr);
        mlt_filter_close(lf);
    }
    CHECK(abs(sketch - y0) > 40, "effect: a sketch: %d (was %d)", sketch, y0);
    re_project_split(p, 20);
    CHECK(re_project_effect(p, 1) == 2, "effect: split: the second part's %d", re_project_effect(p, 1));
    re_project_undo(p);
    CHECK(re_project_speed(p, 0, 50) == 1 && re_project_effect(p, 0) == 2, "effect: kept through a speed change");
    CHECK(!re_project_save(p, out) && count(out, "charcoal") >= 1, "effect: saved");
    /* green screen: a green video with a white box, over the whole frame */
    int ov = re_project_overlay_add(p, green, 0, 50);
    re_project_overlay_set(p, ov, RE_PLACE_FULL, -1, -1);
    re_engine_close(e);
    re_project_set_effect(p, 0, 0);
    re_project_set_effect(p, 1, 1); /* (not under the overlay) */
    e = re_engine_open_producer(re_project_profile(p), re_project_producer(p), 1, &io);
    y0 = luma_xy(e, 10, 10, 10);
    int box = luma_xy(e, 10, 160, 90);
    re_key k;
    CHECK(ov == 0 && !re_project_overlay_key(p, 0, &k) && k.kind == 0 && y0 > 120, "key: none at first: %d (green)", y0);
    mlt_filter ourk = mlt_factory_filter(re_project_profile(p), "chroma", NULL);
    CHECK(ourk && mlt_properties_get_int(MLT_FILTER_PROPERTIES(ourk), "_reeledit_chroma"), "key: chroma is plus's, not ours");
    mlt_filter_close(ourk);
    for (int fmt = 0; fmt < 2; fmt++) /* (asked for in yuv422 and in yuv420p: green keyed, red not) */
        for (int c = 0; c < 2; c++) {
            mlt_producer col = mlt_factory_producer(re_project_profile(p), "color", c ? "#ffff0000" : "#ff00ff00");
            mlt_filter kf = mlt_factory_filter(re_project_profile(p), "chroma", "#00ff00");
            mlt_producer_attach(col, kf);
            mlt_frame fr = NULL;
            mlt_service_get_frame(MLT_PRODUCER_SERVICE(col), &fr, 0);
            mlt_image_format want = fmt ? mlt_image_yuv420p : mlt_image_yuv422;
            uint8_t *img = NULL;
            int fw = 64, fh = 36;
            mlt_frame_get_image(fr, &img, &want, &fw, &fh, 0);
            uint8_t *al = mlt_frame_get_alpha(fr);
            CHECK(img && al && al[0] == (c ? 255 : 0) && al[fw * fh - 1] == (c ? 255 : 0),
                  "key: chroma in %s on %s: alpha %d", fmt ? "yuv420p" : "yuv422", c ? "red" : "green", al ? al[0] : -1);
            mlt_frame_close(fr);
            mlt_filter_close(kf);
            mlt_producer_close(col);
        }
    k.kind = 1;
    k.tolerance = RE_KEY_TOLERANCE;
    CHECK(re_project_overlay_set_key(p, 0, &k) == 1 && re_project_overlay_set_key(p, 0, &k) == 0, "key: green (once)");
    re_engine_refresh(e);
    int keyed = luma_xy(e, 10, 10, 10), box1 = luma_xy(e, 10, 160, 90);
    int red = 81; /* (a.mp4's) */
    CHECK(abs(keyed - red) <= 8 && abs(box1 - box) <= 4 && box > 200, "key: green keyed: %d at the corner (V1's %d), %d in the box",
          keyed, red, box1);
    k.tolerance = 40;
    re_project_overlay_set_key(p, 0, &k);
    re_project_overlay_key(p, 0, &k);
    CHECK(k.kind == 1 && k.tolerance == 40, "key: tolerance 40: %d", k.tolerance);
    k.kind = 2;
    k.tolerance = RE_KEY_TOLERANCE;
    re_project_overlay_set_key(p, 0, &k);
    re_engine_refresh(e);
    int blue = luma_xy(e, 10, 10, 10);
    CHECK(abs(blue - y0) <= 4, "key: blue: the green stays: %d", blue);
    k.kind = 1;
    re_project_overlay_set_key(p, 0, &k);
    re_copy *cp = re_project_copy(p, RE_COPY_OVERLAY, 0, 0);
    re_project_overlay_remove(p, 0);
    int at = 0;
    re_project_paste(p, cp, 10, &at);
    re_copy_free(cp);
    CHECK(!re_project_overlay_key(p, 0, &k) && k.kind == 1, "key: pasted: %d", k.kind);
    CHECK(!re_project_save(p, out) && count(out, "chroma") >= 1, "key: saved");
    re_engine_close(e);
    re_project_close(p);
    p = re_project_open(out, 1);
    CHECK(p && !re_project_overlay_key(p, 0, &k) && k.kind == 1 && k.tolerance == RE_KEY_TOLERANCE && re_project_effect(p, 1) == 1,
          "key: opened: %d %d; effect %d", k.kind, k.tolerance, re_project_effect(p, 1));
    re_project_close(p);
    /* the loudness: a quiet sound, 8 seconds of it, turned up towards -14 LUFS as it plays */
    p = re_project_new();
    for (int i = 0; i < 3; i++)
        re_project_add(p, a, -1);
    for (int i = 0; i < 4; i++) {
        int tk = 0, ix = 0;
        re_project_audio_add(p, quiet, i * 50, 0, &tk, &ix);
    }
    CHECK(re_project_loudness(p) == 0 && re_project_set_loudness(p, 3) == 0, "loudness: off at first");
    int before = 0, after = 0;
    for (int f = 0; f < 200; f++) { /* (frame by frame, as it plays) */
        int pk = chan_peak(p, f, 0);
        if (f < 10 && pk > before) before = pk;
        if (f > 180 && pk > after) after = pk;
    }
    CHECK(before > 50 && abs(after - before) < before / 10, "loudness: off: %d, then %d", before, after);
    CHECK(re_project_set_loudness(p, RE_LOUDNESS_WEB) == 1 && re_project_set_loudness(p, RE_LOUDNESS_WEB) == 0
              && re_project_loudness(p) == RE_LOUDNESS_WEB, "loudness: on (once)");
    int b1 = 0, a1 = 0;
    for (int f = 0; f < 200; f++) {
        int pk = chan_peak(p, f, 0);
        if (f < 10 && pk > b1) b1 = pk;
        if (f > 180 && pk > a1) a1 = pk;
    }
    /* (a sound much too quiet: turned up as far as it goes, 15 dB, from the start: MLT's filter starts at its first
       measurement) */
    CHECK(a1 > before * 4 && a1 < before * 7 && b1 > before * 4, "loudness: turned up: %d at first, %d after 7 seconds (%d as it is)",
          b1, a1, before);
    CHECK(!re_project_save(p, out) && count(out, "dynamic_loudness") == 1, "loudness: saved");
    re_project_undo(p);
    CHECK(re_project_loudness(p) == 0, "loudness: undone");
    re_project_close(p);
    p = re_project_open(out, 1);
    CHECK(p && re_project_loudness(p) == RE_LOUDNESS_WEB, "loudness: opened: %d", p ? re_project_loudness(p) : 9);
    re_project_close(p);
    /* a countdown before the film */
    p = re_project_new();
    re_project_add(p, a, -1);
    CHECK(re_project_add_countdown(p, 0, 5) == 0, "countdown: not put in");
    re_project_item(p, 0, &it);
    CHECK(it.countdown && it.length == 125 && !strcmp(it.name, "Countdown") && !re_project_item_file(p, 0)
              && re_project_speed(p, 0, 200) == 0, "countdown: %d, %d long, %s", it.countdown, it.length, it.name);
    e = re_engine_open_producer(re_project_profile(p), re_project_producer(p), 1, &io);
    int mid = luma_xy(e, 10, 160, 90), corner = luma_xy(e, 10, 5, 5), later = luma_xy(e, 112, 160, 90);
    int beep = 0, quietest = 99999;
    for (int f = 0; f < 125; f++) {
        int pk = chan_peak(p, f, 0);
        beep = pk > beep ? pk : beep;
        quietest = pk < quietest ? pk : quietest;
    }
    CHECK(mid >= 0 && corner >= 0 && (mid != corner || mid != later) && beep > 1000 && quietest < 100,
          "countdown: shown: %d in the middle, %d in the corner, %d later; its beep %d, quiet %d", mid, corner, later, beep,
          quietest);
    re_engine_close(e);
    re_project_close(p);
}

/* ---- wipes: a dissolve's picture changing by a shape, the other way round, softer; kept through a length change,
   undo, saving and opening */
static void wipes(const char *a, const char *b, const char *out)
{
    re_engine_io io = {show, NULL, clk, NULL, 48000, 2, NULL};
    re_project *p = re_project_new();
    re_project_add(p, a, -1);
    re_project_add(p, b, -1);
    int d = re_project_dissolve(p, 0, 20, 1);
    re_item m;
    re_project_item(p, d, &m);
    int mid = m.start + 10;
    re_engine *e = re_engine_open_producer(re_project_profile(p), re_project_producer(p), 1, &io);
    int ya = luma_xy(e, 2, 160, 90), yb = luma_xy(e, re_project_length(p) - 2, 160, 90);
    int l = luma_xy(e, mid, 10, 90), r = luma_xy(e, mid, 310, 90);
    re_wipe w;
    CHECK(abs(ya - yb) > 30 && abs(l - (ya + yb) / 2) <= 5 && abs(r - (ya + yb) / 2) <= 5 && !re_project_wipe(p, d, &w)
              && w.kind == 0 && re_project_wipe(p, 0, &w) == -1 && !strcmp(m.name, "Dissolve"),
          "wipe: a plain dissolve: %d %d halfway (the clips %d, %d); %s", l, r, ya, yb, m.name);
    w.kind = 1;
    w.softness = 0;
    w.reverse = 0;
    CHECK(re_project_set_wipe(p, d, &w) == 1 && re_project_set_wipe(p, d, &w) == 0, "wipe: from the left (once)");
    re_engine_refresh(e);
    l = luma_xy(e, mid, 10, 90), r = luma_xy(e, mid, 310, 90);
    re_project_item(p, d, &m);
    CHECK(abs(l - yb) <= 6 && abs(r - ya) <= 6 && !strcmp(m.name, "Wipe from the left"),
          "wipe: from the left: %d at the left (the next clip's %d), %d at the right (%d); %s", l, yb, r, ya, m.name);
    w.reverse = 1;
    re_project_set_wipe(p, d, &w);
    re_engine_refresh(e);
    l = luma_xy(e, mid, 10, 90), r = luma_xy(e, mid, 310, 90);
    CHECK(abs(l - ya) <= 6 && abs(r - yb) <= 6, "wipe: the other way round: %d %d", l, r);
    w.kind = 2;
    w.reverse = 0;
    re_project_set_wipe(p, d, &w);
    re_engine_refresh(e);
    int t = luma_xy(e, mid, 160, 5), bt = luma_xy(e, mid, 160, 175);
    CHECK(abs(t - yb) <= 6 && abs(bt - ya) <= 6, "wipe: from the top: %d at the top, %d at the bottom", t, bt);
    w.kind = 5;
    re_project_set_wipe(p, d, &w);
    re_engine_refresh(e);
    int c = luma_xy(e, mid, 160, 90), k = luma_xy(e, mid, 3, 3);
    luma_xy(e, mid, 160, 90);
    int cb_mid = chroma(0);
    CHECK(abs(c - yb) <= 6 && abs(k - ya) <= 6 && cb_mid > 200, "wipe: a circle: %d in the middle (Cb %d), %d in the corner",
          c, cb_mid, k);
    /* softer: the edge blurred (halfway across a bar, a mix of the two) */
    w.kind = 1;
    w.softness = 100;
    re_project_set_wipe(p, d, &w);
    re_engine_refresh(e);
    int edge = luma_xy(e, mid, 160, 90);
    CHECK(abs(edge - (ya + yb) / 2) <= 8, "wipe: soft: %d at the middle (between %d and %d)", edge, ya, yb);
    /* kept through a length change, saving, opening; undone */
    CHECK(re_project_dissolve_length(p, d, 30) == 1 && !re_project_wipe(p, d, &w) && w.kind == 1 && w.softness == 100,
          "wipe: a longer dissolve: %d", w.kind);
    CHECK(!re_project_save(p, out) && count(out, "luma01") == 1, "wipe: saved");
    re_engine_close(e);
    re_project_close(p);
    p = re_project_open(out, 1);
    CHECK(p && !re_project_wipe(p, d, &w) && w.kind == 1 && w.softness == 100 && w.reverse == 0, "wipe: opened: %d %d %d",
          w.kind, w.softness, w.reverse);
    e = re_engine_open_producer(re_project_profile(p), re_project_producer(p), 1, &io);
    re_project_item(p, d, &m);
    w.softness = 0;
    re_project_set_wipe(p, d, &w);
    re_engine_refresh(e);
    l = luma_xy(e, m.start + m.length / 2, 10, 90);
    CHECK(abs(l - yb) <= 6, "wipe: opened, played: %d (%d)", l, yb);
    re_project_undo(p);
    re_project_wipe(p, d, &w);
    CHECK(w.kind == 1 && w.softness == 100, "wipe: undone: softness %d", w.softness);
    re_engine_close(e);
    re_project_close(p);
}

/* ---- MLT's slices on threads of their own (patches/mlt 0026, 0027; mwc.c gives them MWC's cores): the same
   pictures as on the caller alone, to the bit: a dissolve, a luma wipe (soft), a picture-in-picture over the
   picture (composite), a big clip scaled for a preview (fast_scale) */
static void write_cube(const char *file, const char *head, int n, int invert, int red);
static void slice_pictures(const char *a, const char *b, const char *big, unsigned *hash, int *n)
{
    re_engine_io io = {show, NULL, clk, NULL, 48000, 2, NULL};
    *n = 0;
    write_cube("slices-test.cube", "LUT_3D_SIZE 5", 5, 0, 1);
    for (int pass = 0; pass < 3; pass++) {
        re_project *p = re_project_new();
        re_project_add(p, a, -1);
        re_project_add(p, b, -1);
        int d = re_project_dissolve(p, 0, 20, 1);
        re_item m;
        re_project_item(p, d, &m);
        if (pass) { /* (a soft circle wipe, and b over a, small, at the start) */
            re_wipe w = {5, 40, 0};
            re_project_set_wipe(p, d, &w);
            int o = re_project_overlay_add(p, b, 2, 20);
            if (o >= 0)
                re_project_overlay_set(p, o, 3, 33, 80);
        }
        if (pass == 2) { /* (ReelEdit's own, slices.h: a blur on the first clip, colour and a LUT on the second) */
            re_project_set_effect(p, 0, 4);
            re_colour c = {0};
            re_project_colour(p, 2, &c);
            c.brightness = 20;
            c.saturation = 150;
            re_project_set_colour(p, 2, &c);
            re_project_set_lut(p, 2, "slices-test.cube", 70);
        }
        re_engine *e = re_engine_open_producer(re_project_profile(p), re_project_producer(p), 1, &io);
        int frames[] = {4, 10, m.start + 5, m.start + 10, m.start + 15};
        for (int i = 0; i < 5 && e; i++) {
            re_engine_seek(e, frames[i]);
            re_engine_poll(e);
            hash[(*n)++] = shown_pos == frames[i] ? shown_hash : 0;
        }
        if (e)
            re_engine_close(e);
        re_project_close(p);
    }
    re_engine *e = re_engine_open(big, 0.25, &io); /* (2560x1440, shown smaller: the preview scaler) */
    for (int f = 1; f <= 3 && e; f++) {
        re_engine_seek(e, f);
        re_engine_poll(e);
        hash[(*n)++] = shown_pos == f ? shown_hash : 0;
    }
    if (e)
        re_engine_close(e);
}

/* The effects and the scaler in bands (slices.h): the same pictures with 3 MLT workers as on this thread alone, and
   as Beta 4 made them (its fx.c and scale.c, on one thread: the hashes) */
static uint32_t fnv32(const uint8_t *p, size_t n)
{
    uint32_t h = 2166136261u;
    while (n--)
        h = (h ^ *p++) * 16777619u;
    return h;
}

static void noise_picture(uint8_t *p, int w, int h)
{
    uint32_t s = 12345;
    for (int i = 0; i < w * h * 3 / 2; i++) {
        s = s * 1103515245u + 12345;
        p[i] = (uint8_t) (16 + (s >> 16) % 220);
    }
}

static void band_pictures(uint32_t *out, unsigned *shared)
{
    int W = 200, H = 134; /* (bands of 16 rows or more: uneven; the half height odd) */
    uint8_t *p = malloc(W * H * 3 / 2), *d = malloc(480 * 300);
    for (int k = RE_FX_BLUR; k <= RE_FX_BORDER; k++) {
        noise_picture(p, W, H);
        unsigned s = re_slices_shared();
        re_fx_apply(k, p, W, H, 0.7);
        out[k] = fnv32(p, W * H * 3 / 2);
        shared[k] = re_slices_shared() - s;
    }
    noise_picture(p, W, H);
    memset(d, 0, 480 * 300);
    unsigned s = re_slices_shared();
    re_scale_plane(p, W, H, W, d, 480, 7, 3, 470, 290, 5.5, 2.25, 0.41, 0.45);
    out[5] = fnv32(d, 480 * 300);
    shared[5] = re_slices_shared() - s;
    s = re_slices_shared();
    re_scale_plane(p, W, H, W, d, 480, 0, 0, 90, 60, 0, 0, 2.2, 2.2);
    out[6] = fnv32(d, 480 * 300);
    shared[6] = re_slices_shared() - s;
    free(p);
    free(d);
}

/* The moves (moves.c) at frames into the transition: push, push reversed, slide, zoom, dips to black and white;
   then (6) Sketch (looks.c's charcoal) on a, and (7) b over a, keyed (chroma.c) */
static void move_pictures(const char *a, const char *b, uint32_t *hash, unsigned *shared)
{
    re_engine_io io = {show, NULL, clk, NULL, 48000, 2, NULL};
    for (int k = 0; k < 8; k++) {
        re_project *p = re_project_new();
        re_project_add(p, a, -1);
        re_project_add(p, b, -1);
        int d = re_project_dissolve(p, 0, 20, 1);
        re_item m;
        re_project_item(p, d, &m);
        int f = m.start + (k == 3 ? 13 : 7); /* (the zoom past half way: b over a) */
        if (k < 6) {
            re_wipe w = {RE_WIPE_PUSH + (k ? k - 1 : 0), 0, k == 1};
            re_project_set_wipe(p, d, &w);
        } else if (k == 6) {
            re_project_set_effect(p, 0, 2);
            f = 4;
        } else {
            int o = re_project_overlay_add(p, b, 0, 20);
            re_key key = {1, 40};
            if (o >= 0) { /* (the whole frame: rows enough for bands) */
                re_project_overlay_set(p, o, -1, 100, -1);
                re_project_overlay_set_key(p, o, &key);
            }
            f = 4;
        }
        unsigned s = re_slices_shared();
        re_engine *e = re_engine_open_producer(re_project_profile(p), re_project_producer(p), 1, &io);
        hash[k] = 0;
        if (e) {
            re_engine_seek(e, f);
            re_engine_poll(e);
            hash[k] = shown_pos == f ? shown_hash : 0;
            re_engine_close(e);
        }
        shared[k] = re_slices_shared() - s;
        re_project_close(p);
    }
}

static void bands(const char *a, const char *b)
{
    static const uint32_t beta4[7] = {0xd8419855u, 0x1e2cef77u, 0x05e2e9d5u, 0x3411418fu,
                                      0x4d8e5d5au, 0xc01d92edu, 0xa1375c49u};
    uint32_t one[7], many[7];
    unsigned alone[7], shared[7], none = 0;
    uint32_t moves1[8], moves4[8];
    unsigned moved1[8], moved[8];
    mlt_slices_set_workers(0, NULL);
    band_pictures(one, alone);
    move_pictures(a, b, moves1, moved1);
    mlt_slices_set_workers(3, NULL);
    band_pictures(many, shared);
    move_pictures(a, b, moves4, moved);
    mlt_slices_set_workers(0, NULL);
    /* (each its own picture, the same in bands as alone, each shared once (none alone); as Beta 4's here, but the
       hashes go by the host's FFmpeg's test pictures, so they're not kept) */
    int moves_same = 1;
    for (int i = 0; i < 8; i++) {
        moves_same &= moves1[i] && moves1[i] == moves4[i] && !moved1[i];
        for (int j = 0; j < i; j++)
            moves_same &= moves1[i] != moves1[j];
    }
    for (int i = 0; i < 8; i++)
        moves_same &= moved[i] == 1;
    CHECK(moves_same, "bands: the moves, Sketch and the key the same alone and in bands, shared once each");
    if (!moves_same)
        for (int i = 0; i < 8; i++)
            printf("  move %d: %08x alone, %08x in bands, shared %u then %u\n", i, moves1[i], moves4[i], moved1[i],
                   moved[i]);
    int ok = 1;
    for (int i = 0; i < 7; i++) {
        ok &= one[i] == beta4[i] && many[i] == beta4[i];
        if (one[i] != beta4[i] || many[i] != beta4[i])
            printf("  picture %d: %08x alone, %08x in bands, %08x in Beta 4\n", i, one[i], many[i], beta4[i]);
    }
    for (int i = 0; i < 7; i++)
        none += alone[i];
    /* (with workers, shared out: sharpen (its soft copy's blur twice, then its sum), vignette, mirror once each, the scaler each time (both 60 rows or more);
       border's not banded) */
    int each = shared[1] == 3 && shared[2] == 1 && shared[3] == 1 && shared[4] == 0 && shared[5] == 1 && shared[6] == 1;
    CHECK(ok && !none && shared[0] > 0 && each,
          "bands: as Beta 4 %d; shared %u alone; with workers: blur %u, sharpen %u, vignette %u, mirror %u, border %u, "
          "scaled %u %u",
          ok, none, shared[0], shared[1], shared[2], shared[3], shared[4], shared[5], shared[6]);
}

static void slices(const char *a, const char *b, const char *big)
{
    unsigned one[24], many[24];
    int n1, n2;
    mlt_slices_set_workers(0, NULL);
    int count1 = mlt_slices_count_normal();
    unsigned shared0 = re_slices_shared();
    slice_pictures(a, b, big, one, &n1);
    unsigned shared1 = re_slices_shared();
    mlt_slices_set_workers(3, NULL);
    int count4 = mlt_slices_count_normal();
    slice_pictures(a, b, big, many, &n2);
    unsigned shared4 = re_slices_shared() - shared1; /* (ReelEdit's own bands shared out: the blur, colour, LUT) */
    shared1 -= shared0;
    mlt_slices_set_workers(0, NULL);
    int count_back = mlt_slices_count_normal(), same = n1 == n2 && n1 == 18, zeros = 0;
    for (int i = 0; i < n1 && i < n2; i++) {
        same &= one[i] == many[i];
        zeros += !one[i];
    }
    int changed = n1 == 18 && one[10] != one[0] && one[11] != one[1] && one[14] != one[4]; /* (the effects took) */
    CHECK(count1 == 1 && count4 == 4 && count_back == 1 && same && !zeros && changed && !shared1 && shared4 > 0,
          "slices: %d, %d with 3 workers, %d after; %d and %d pictures, the same %d, %d not shown, effects seen %d, "
          "ours shared %u then %u",
          count1, count4, count_back, n1, n2, same, zeros, changed, shared1, shared4);
    for (int i = 0; i < n1 && i < n2; i++)
        if (one[i] != many[i])
            printf("  picture %d: %08x on one thread, %08x on four\n", i, one[i], many[i]);
}

static int chan_peak(re_project *p, int frame, int which)
{
    mlt_producer prod = re_project_producer(p);
    mlt_frame f = NULL;
    mlt_producer_seek(prod, frame);
    if (mlt_service_get_frame(MLT_PRODUCER_SERVICE(prod), &f, 0) || !f)
        return -1;
    mlt_audio_format fmt = mlt_audio_s16;
    int freq = 48000, ch = 2, n = mlt_audio_calculate_frame_samples(25, freq, frame), peak = 0;
    int16_t *pcm = NULL;
    if (!mlt_frame_get_audio(f, (void **) &pcm, &fmt, &freq, &ch, &n) && pcm && ch == 2)
        for (int i = 0; i < n; i++)
            if (abs(pcm[i * 2 + which]) > peak)
                peak = abs(pcm[i * 2 + which]);
    mlt_frame_close(f);
    return peak;
}

/* A sound alone in a project (over a silent clip): its peak at frame 20 (past any filter's start) */
static int sound_peak(const char *silent, const char *sound, const re_sound_fx *fx)
{
    re_project *p = re_project_new();
    re_project_add(p, silent, -1);
    int k = 0, i = 0;
    re_project_audio_add(p, sound, 0, 0, &k, &i);
    re_project_mute(p, 0, 1);
    if (fx)
        re_project_audio_set_sound_fx(p, k, i, fx);
    chan_peak(p, 19, 0);
    int pk = chan_peak(p, 20, 0);
    re_project_close(p);
    return pk;
}

static void sound_fx(const char *snd, const char *out)
{
    re_project *p = re_project_new();
    re_project_add(p, snd, -1);
    re_project_add(p, snd, -1);
    re_sound_fx fx, g;
    CHECK(!re_project_sound_fx(p, 0, &g) && !g.pan && !g.rumble && !g.voice && !g.gate, "sound fx: none at first");
    int l0 = chan_peak(p, 10, 0), r0 = chan_peak(p, 10, 1);
    re_sound_fx_none(&fx);
    fx.pan = -100;
    CHECK(re_project_set_sound_fx(p, 0, &fx) == 1 && re_project_set_sound_fx(p, 0, &fx) == 0, "sound fx: panned (once)");
    int l1 = chan_peak(p, 10, 0), r1 = chan_peak(p, 10, 1), r2 = chan_peak(p, 100, 1);
    CHECK(l0 > 1000 && abs(r0 - l0) < l0 / 10 && l1 > l0 * 8 / 10 && r1 < l0 / 20 && r2 > l0 * 8 / 10,
          "sound fx: panned left: left %d right %d (were %d %d); the next clip's right %d", l1, r1, l0, r0, r2);
    fx.pan = 100;
    re_project_set_sound_fx(p, 0, &fx);
    CHECK(chan_peak(p, 10, 0) < l0 / 20 && chan_peak(p, 10, 1) > l0 * 8 / 10, "sound fx: panned right: %d %d",
          chan_peak(p, 10, 0), chan_peak(p, 10, 1));
    fx.pan = 300;
    re_project_set_sound_fx(p, 0, &fx);
    re_project_sound_fx(p, 0, &g);
    CHECK(g.pan == 100, "sound fx: kept in range: %d", g.pan);
    CHECK(re_project_undo(p) && !re_project_sound_fx(p, 0, &g) && g.pan == -100, "sound fx: undone: %d", g.pan);
    /* split, paste, save, open */
    fx.pan = -60;
    fx.rumble = fx.voice = fx.gate = 1;
    re_project_set_sound_fx(p, 0, &fx);
    CHECK(re_project_split(p, 30), "sound fx: split");
    re_sound_fx g2;
    re_project_sound_fx(p, 0, &g);
    re_project_sound_fx(p, 1, &g2);
    CHECK(!memcmp(&g, &g2, sizeof(g)) && g.pan == -60 && g.rumble && g.voice && g.gate, "sound fx: both parts");
    re_copy *cp = re_project_copy(p, RE_COPY_CLIP, 0, 0);
    int track = 0;
    CHECK(cp && re_project_paste(p, cp, 0, &track) == 0 && !re_project_sound_fx(p, 0, &g) && g.pan == -60 && g.gate,
          "sound fx: pasted: %d", g.pan);
    re_copy_free(cp);
    CHECK(re_project_save(p, out) == 0 && count(out, "reeleditPan") >= 3 && count(out, "reeleditGate") >= 3,
          "sound fx: saved: %d", count(out, "reeleditPan"));
    re_project_close(p);
    p = re_project_open(out, 1);
    CHECK(p && !re_project_sound_fx(p, 1, &g) && g.pan == -60 && g.rumble && g.voice && g.gate, "sound fx: opened");
    re_project_close(p);
    /* a dissolve: its end keeps the clip's pan */
    p = re_project_new();
    re_project_add(p, snd, -1);
    re_project_add(p, snd, -1);
    re_sound_fx_none(&fx);
    fx.pan = -100;
    re_project_set_sound_fx(p, 0, &fx);
    re_project_set_sound_fx(p, 1, &fx);
    int mx = re_project_dissolve(p, 0, 20, 1);
    re_item it;
    CHECK(mx >= 0 && !re_project_item(p, mx, &it) && it.mix, "sound fx: a dissolve");
    int mid = it.start + it.length / 2, right = chan_peak(p, mid, 1);
    re_sound_fx_none(&fx);
    re_project_set_sound_fx(p, 0, &fx);
    re_project_set_sound_fx(p, 2, &fx);
    int right_without = chan_peak(p, mid, 1);
    CHECK(right < right_without / 5 && right_without > 1000, "sound fx: through the dissolve: right %d panned, %d not",
          right, right_without);
    re_project_close(p);
    /* what each does to the sound */
    re_sound_fx_none(&fx);
    fx.rumble = 1;
    int hum = sound_peak(snd, "low.wav", NULL), hum_cut = sound_peak(snd, "low.wav", &fx);
    CHECK(hum > 2000 && hum_cut < hum / 2, "sound fx: rumble cut: a 50 Hz hum %d, then %d", hum, hum_cut);
    re_sound_fx_none(&fx);
    fx.voice = 1;
    int tone = sound_peak(snd, "tone3k.wav", NULL), clearer = sound_peak(snd, "tone3k.wav", &fx);
    CHECK(clearer > tone * 14 / 10, "sound fx: voice clearer: a 3 kHz tone %d, then %d", tone, clearer);
    re_sound_fx_none(&fx);
    fx.gate = 1;
    int quiet = sound_peak(snd, "quiet.wav", NULL), gated = sound_peak(snd, "quiet.wav", &fx);
    CHECK(quiet > 50 && gated < quiet / 3, "sound fx: quiet background turned down: %d, then %d", quiet, gated);
    /* the normalising level */
    unsigned char pk[200];
    memset(pk, 0, sizeof(pk));
    for (int f = 0; f < 100; f++)
        pk[f] = 64; /* (-12 dB) */
    pk[50] = 255; /* (a bang: not what decides it) */
    int db = 0;
    CHECK(!re_normal_level(pk, 200, 0, 200, &db) && db == 9, "sound fx: normalising -12 dB to -3: %+d dB", db);
    CHECK(re_normal_level(pk, 200, 100, 200, &db) == -1, "sound fx: nothing to normalise in silence");
    for (int f = 0; f < 100; f++)
        pk[f] = 2 + 1;
    CHECK(!re_normal_level(pk, 200, 0, 100, &db) && db == 12, "sound fx: very quiet: kept to +12: %+d", db);
}

/* ---- titles: text over the video (blocks for letters here: no Font
   Manager); its picture made by style; put on V2 at the lower third, its
   own size; changed (made again, its box with it); placed; kept through
   undo, saving and opening; on their own track, over a picture on V2 at
   the same time */
static int bright(int x0, int y0, int x1, int y1) /* (pixels of the shown picture brighter than 200) */
{
    int n = 0;
    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++)
            n += shown_luma[y * 320 + x] > 200;
    return n;
}

static void titles(const char *a, const char *full, const char *out)
{
    /* the pictures */
    re_title t;
    re_title_default(&t);
    snprintf(t.text, sizeof(t.text), "Hello\nWorld!");
    t.style = RE_TITLE_PLAIN;
    t.size = 10;
    uint8_t *rgba = NULL;
    int w = 0, h = 0, w2 = 0, h2 = 0;
    CHECK(!re_title_render(&t, 200, &rgba, &w, &h) && rgba && w > 6 * 12 && h >= 2 * 25,
          "titles: rendered: %dx%d", w, h);
    int lit = 0;
    for (int i = 0; i < w * h; i++)
        lit += rgba[i * 4 + 3] == 255 && rgba[i * 4] == 255;
    CHECK(lit > 100 && rgba[3] == 0, "titles: plain: %d white pixels, the corner's alpha %d", lit, rgba[3]);
    free(rgba);
    t.style = RE_TITLE_BOX;
    CHECK(!re_title_render(&t, 200, &rgba, &w2, &h2) && w2 > w && h2 > h && rgba[3] == 160 && rgba[0] == 0,
          "titles: a box: %dx%d, its corner %d,%d", w2, h2, rgba ? rgba[0] : -1, rgba ? rgba[3] : -1);
    free(rgba);
    t.style = RE_TITLE_OUTLINE;
    CHECK(!re_title_render(&t, 200, &rgba, &w2, &h2), "titles: an outline");
    int dark = 0;
    for (int i = 0; i < w2 * h2; i++)
        dark += rgba[i * 4 + 3] == 255 && rgba[i * 4] == 0;
    CHECK(dark > 50, "titles: an outline: %d black pixels", dark);
    free(rgba);
    t.style = RE_TITLE_SHADOW;
    t.align = RE_TITLE_LEFT;
    CHECK(!re_title_render(&t, 200, &rgba, &w2, &h2) && rgba[(2 * w2 + 2) * 4 + 3] == 0, "titles: a shadow");
    dark = 0;
    for (int i = 0; i < w2 * h2; i++)
        dark += rgba[i * 4 + 3] > 100 && rgba[i * 4] == 0;
    CHECK(dark > 20, "titles: a shadow: %d dark pixels", dark);
    free(rgba);

    /* on V2 */
    re_engine_io io = {show, NULL, clk, NULL, 48000, 2, NULL};
    re_project *p = re_project_new();
    re_project_add(p, a, -1);
    re_engine *e = re_engine_open_producer(re_project_profile(p), re_project_producer(p), 1, &io);
    re_title_default(&t);
    snprintf(t.text, sizeof(t.text), "Hello\nWorld");
    t.style = RE_TITLE_PLAIN;
    CHECK(re_project_title_add(p, &t, 10, 0) == 0, "titles: not added");
    re_overlay o;
    re_project_overlay(p, 0, &o);
    CHECK(o.title && !o.video && !o.sound && o.start == 10 && o.length == 65 && o.place == RE_PLACE_LOWER_THIRD
              && !strcmp(o.name, "Hello"),
          "titles: added: title %d video %d at %d for %d, place %d, \"%s\"", o.title, o.video, o.start, o.length,
          o.place, o.name);
    re_title g;
    CHECK(!re_project_title(p, 0, &g) && !strcmp(g.text, "Hello\nWorld") && g.size == t.size
              && !strcmp(g.font, t.font) && g.colour == 0xFFFFFF && g.style == RE_TITLE_PLAIN,
          "titles: read back: \"%s\" %s %d%% %06x style %d", g.text, g.font, g.size, g.colour, g.style);
    re_engine_refresh(e);
    luma_xy(e, 20, 0, 0);
    int bottom = bright(0, 120, 320, 180), top = bright(0, 0, 320, 120), left = bright(0, 120, 100, 180);
    int centre = bright(100, 120, 220, 180);
    CHECK(bottom > 100 && top == 0 && centre > left, "titles: shown at the lower third: %d bright below, %d above, "
          "%d centre, %d left", bottom, top, centre, left);
    luma_xy(e, 5, 0, 0);
    CHECK(bright(0, 0, 320, 180) == 0, "titles: not before it: %d", bright(0, 0, 320, 180));

    /* changed: bigger; one undo */
    t.size = 16;
    CHECK(re_project_title_set(p, 0, &t) == 1 && re_project_title_set(p, 0, &t) == 0, "titles: made bigger (once)");
    re_engine_refresh(e);
    luma_xy(e, 20, 0, 0);
    int bigger = bright(0, 0, 320, 180);
    CHECK(bigger > bottom * 2, "titles: bigger: %d bright (%d before)", bigger, bottom);
    snprintf(t.text, sizeof(t.text), "Bye");
    re_project_title_set(p, 0, &t);
    re_project_overlay(p, 0, &o);
    CHECK(!strcmp(o.name, "Bye"), "titles: renamed: \"%s\"", o.name);
    CHECK(re_project_undo(p) && !re_project_title(p, 0, &g) && !strcmp(g.text, "Hello\nWorld") && g.size == 16,
          "titles: undone: \"%s\" %d", g.text, g.size);

    /* placed top left */
    CHECK(re_project_overlay_set(p, 0, RE_PLACE_TOP_LEFT, -1, -1) == 1, "titles: placed");
    re_engine_close(e);
    e = re_engine_open_producer(re_project_profile(p), re_project_producer(p), 1, &io);
    luma_xy(e, 20, 0, 0);
    CHECK(bright(0, 0, 160, 90) > 100 && bright(160, 90, 320, 180) == 0, "titles: top left: %d there, %d bottom right",
          bright(0, 0, 160, 90), bright(160, 90, 320, 180));

    /* saved, opened */
    CHECK(re_project_save(p, out) == 0, "titles: not saved");
    re_engine_close(e);
    re_project_close(p);
    CHECK(count(out, "qtext") >= 1 && count(out, "Hello") >= 1, "titles: saved as qtext");
    p = re_project_open(out, 1);
    CHECK(p && !re_project_overlay(p, 0, &o) && o.title && !re_project_title(p, 0, &g) && g.size == 16
              && !strcmp(g.text, "Hello\nWorld"),
          "titles: opened: title %d, \"%s\" %d", o.title, g.text, g.size);
    e = re_engine_open_producer(re_project_profile(p), re_project_producer(p), 1, &io);
    luma_xy(e, 20, 0, 0);
    CHECK(bright(0, 0, 160, 90) > 100, "titles: opened, shown: %d", bright(0, 0, 160, 90));
    re_engine_close(e);
    CHECK(count(out, "shotcut:reeledit_titles") == 1 && o.track == 3 && re_project_track_overlays(p, 3) == 1
              && re_project_track_overlays(p, 2) == 0,
          "titles: on their own track: marked %d, track %d, %d there, %d on V2", count(out, "shotcut:reeledit_titles"),
          o.track, re_project_track_overlays(p, 3), re_project_track_overlays(p, 2));

    /* with a picture on V2 over the same frames: the picture (white, its
       right half) added where the title is; a black title, top right, over
       it (planted after V2's: on top); each found on its own track */
    CHECK(re_project_overlay_add(p, full, 0, 0) == 0, "titles: a picture on V2 under the title (V2's first: 0)");
    re_overlay pic;
    CHECK(!re_project_overlay(p, 0, &pic) && pic.track == 2 && !pic.title && pic.start == 0
              && !re_project_overlay(p, 1, &o) && o.track == 3 && o.title,
          "titles: V2's first (track %d, title %d at %d), then the title (track %d, title %d)", pic.track, pic.title,
          pic.start, o.track, o.title);
    CHECK(re_project_overlay_at_track(p, 2, 20) == 0 && re_project_overlay_at_track(p, 3, 20) == 1
              && re_project_overlay_at_track(p, 3, 5) == -1,
          "titles: at frame 20: V2's %d, the titles' %d; at 5, the titles' %d", re_project_overlay_at_track(p, 2, 20),
          re_project_overlay_at_track(p, 3, 20), re_project_overlay_at_track(p, 3, 5));
    re_project_title(p, 1, &g);
    g.colour = 0x000000;
    re_project_title_set(p, 1, &g);
    re_project_overlay_set(p, 1, RE_PLACE_TOP_RIGHT, -1, -1);
    e = re_engine_open_producer(re_project_profile(p), re_project_producer(p), 1, &io);
    luma_xy(e, 20, 0, 0);
    int black = 0, white = bright(160, 0, 320, 180);
    for (int y = 0; y < 90; y++)
        for (int x = 160; x < 320; x++)
            black += shown_luma[y * 320 + x] < 60;
    CHECK(black > 100 && white > 5000, "titles: over V2's picture: %d black (the title), %d white (the picture)",
          black, white);
    /* another title where one is: refused (the titles' track has no room
       there); one after it: on the titles' track too */
    CHECK(re_project_title_add(p, &g, 20, 0) < 0, "titles: a title over a title");
    CHECK(re_project_undo(p) && re_project_track_overlays(p, 2) == 1 && re_project_track_overlays(p, 3) == 1,
          "titles: undone (the place): %d on V2, %d titles", re_project_track_overlays(p, 2),
          re_project_track_overlays(p, 3));
    re_engine_close(e);
    re_project_close(p);
}

/* ---- export: a project (a clip faded in, a title over it, a sound clip
   after it) made into an MP4 at a smaller size: every frame, the picture's
   size, the length, sound; told each frame; stopped part way (no file
   left); bit rates by quality */
static int counted, stop_at;
static void count_progress(void *ctx, int done, int total)
{
    (void) ctx;
    (void) total;
    counted = done;
}
static int stop_when(void *ctx)
{
    (void) ctx;
    return stop_at > 0 && counted >= stop_at;
}

static void export(const char *a, const char *snd, const char *proj, const char *out)
{
    re_project *p = re_project_new();
    re_project_add(p, a, -1);
    re_project_add(p, snd, -1);
    re_project_fade(p, 0, 0, 10);
    re_title t;
    re_title_default(&t);
    snprintf(t.text, sizeof(t.text), "Export");
    re_project_title_add(p, &t, 5, 20);
    int len = re_project_length(p);
    CHECK(re_project_save(p, proj) == 0, "export: the project not saved");
    re_project_close(p);
    re_export_settings s = {90, RE_EXPORT_NORMAL, 0, "mpeg4"};
    char err[200];
    counted = 0;
    stop_at = 0;
    int r = re_export(proj, out, &s, count_progress, stop_when, NULL, err, sizeof(err));
    CHECK(r == 0 && counted == len, "export: %d (%s), told %d of %d frames", r, err, counted, len);
    { /* a project that can't be exported: which check failed, said */
        CHECK(re_export("no-such-project.mlt", "e-none.mp4", &s, NULL, NULL, NULL, err, sizeof(err)) < 0
                  && !strcmp(err, "no-such-project.mlt isn't there (or can't be opened)"),
              "export: a missing project: \"%s\"", err);
        FILE *g = fopen("e-garbled.mlt", "w");
        if (g) {
            fputs("<?xml version=\"1.0\"?><mlt><tractor", g); /* (cut short) */
            fclose(g);
        }
        CHECK(re_export("e-garbled.mlt", "e-none.mp4", &s, NULL, NULL, NULL, err, sizeof(err)) < 0
                  && !strcmp(err, "e-garbled.mlt (34 bytes) couldn't be loaded"),
              "export: a garbled project: \"%s\"", err);
        g = fopen("e-empty.mlt", "w"); /* (a project with nothing on its track) */
        if (g) {
            fputs("<?xml version=\"1.0\"?><mlt><playlist id=\"v1\"/><tractor id=\"t\"><track producer=\"v1\"/></tractor></mlt>\n", g);
            fclose(g);
        }
        CHECK(re_export("e-empty.mlt", "e-none.mp4", &s, NULL, NULL, NULL, err, sizeof(err)) < 0
                  && !strcmp(err, "e-empty.mlt has no frames in it"),
              "export: an empty project: \"%s\"", err);
        remove("e-garbled.mlt");
        remove("e-empty.mlt");
        remove("e-none.mp4");
    }
    AVFormatContext *fc = NULL;
    int w = 0, h = 0, audio = 0;
    double secs = 0;
    if (avformat_open_input(&fc, out, NULL, NULL) == 0 && avformat_find_stream_info(fc, NULL) >= 0) {
        for (unsigned i = 0; i < fc->nb_streams; i++) {
            AVCodecParameters *cp = fc->streams[i]->codecpar;
            if (cp->codec_type == AVMEDIA_TYPE_VIDEO) {
                w = cp->width;
                h = cp->height;
            } else if (cp->codec_type == AVMEDIA_TYPE_AUDIO && cp->codec_id == AV_CODEC_ID_AAC) {
                audio = 1;
            }
        }
        secs = fc->duration / (double) AV_TIME_BASE;
    }
    if (fc)
        avformat_close_input(&fc);
    CHECK(w == 160 && h == 90 && audio && secs > (len - 2) / 25.0 && secs < (len + 3) / 25.0,
          "export: %dx%d, sound %d, %.2f s (%d frames)", w, h, audio, secs, len);
    /* stopped part way */
    counted = 0;
    stop_at = 20;
    r = re_export(proj, out, &s, count_progress, stop_when, NULL, err, sizeof(err));
    FILE *f = fopen(out, "rb");
    CHECK(r == 1 && counted < len && !f, "export: stopped: %d, at %d, file left %d", r, counted, f != NULL);
    if (f)
        fclose(f);
    /* not a project */
    r = re_export("no-such.mlt", out, &s, NULL, NULL, NULL, err, sizeof(err));
    CHECK(r == -1 && err[0], "export: no project: %d \"%s\"", r, err);
    CHECK(re_export_bitrate(1920, 1080, 25, RE_EXPORT_NORMAL) == 5200000
              && re_export_bitrate(640, 360, 25, RE_EXPORT_SMALL) == 400000
              && re_export_bitrate(160, 90, 25, RE_EXPORT_HIGH) == 300000,
          "export: bit rates %d %d %d", re_export_bitrate(1920, 1080, 25, RE_EXPORT_NORMAL),
          re_export_bitrate(640, 360, 25, RE_EXPORT_SMALL), re_export_bitrate(160, 90, 25, RE_EXPORT_HIGH));
}

/* ---- volume keyframes: a clip's level from -30 dB to 0 (heard so), its
   level between; split (each part keeps them on the same sound); undone;
   cleared (the flat volume back); a sound on an audio track's; a
   dissolve's ends; saved and opened ---- */
static int both_peak(re_project *p, int frame)
{
    int l = chan_peak(p, frame, 0), r = chan_peak(p, frame, 1);
    return l > r ? l : r;
}

static void volume_keys(const char *snd, const char *tone, const char *out)
{
    re_project *p = re_project_new();
    re_project_add(p, snd, -1);
    int full = both_peak(p, 45);
    re_vkey k[8];
    CHECK(re_project_vkey_set(p, RE_SOUND_CLIP, 0, 0, 0, -30) && re_project_vkey_set(p, RE_SOUND_CLIP, 0, 0, 40, 0)
              && !re_project_vkey_set(p, RE_SOUND_CLIP, 0, 0, 40, 0) && re_project_vkeys(p, RE_SOUND_CLIP, 0, 0, k, 8) == 2
              && k[1].frame == 40 && k[1].db == 0,
          "volume keys: set: %d", re_project_vkeys(p, RE_SOUND_CLIP, 0, 0, k, 8));
    CHECK(re_project_vkey_level(p, RE_SOUND_CLIP, 0, 0, 20) == -15 && re_project_vkey_level(p, RE_SOUND_CLIP, 0, 0, 60) == 0,
          "volume keys: the level at 20: %d", re_project_vkey_level(p, RE_SOUND_CLIP, 0, 0, 20));
    int quiet = both_peak(p, 2), mid = both_peak(p, 20), loud = both_peak(p, 45);
    CHECK(full > 1000 && quiet < full / 20 && mid > quiet * 3 && mid < full / 2 && loud > full * 9 / 10,
          "volume keys: heard: %d, %d, %d (as it is: %d)", quiet, mid, loud, full);
    CHECK(re_project_split(p, 30) && re_project_vkeys(p, RE_SOUND_CLIP, 0, 1, k, 8) == 2 && k[1].frame == 10
              && re_project_vkey_level(p, RE_SOUND_CLIP, 0, 1, 0) == -8,
          "volume keys: split: the second part's at %d, its level at its start %d", k[1].frame,
          re_project_vkey_level(p, RE_SOUND_CLIP, 0, 1, 0));
    CHECK(both_peak(p, 45) > full * 9 / 10 && both_peak(p, 2) < full / 20, "volume keys: heard after the split: %d %d",
          both_peak(p, 2), both_peak(p, 45));
    CHECK(re_project_undo(p) && re_project_vkeys(p, RE_SOUND_CLIP, 0, 0, k, 8) == 2 && re_project_items(p) == 1,
          "volume keys: the split undone");
    CHECK(re_project_volume(p, 0, -6) == 1 && re_project_vkey_level(p, RE_SOUND_CLIP, 0, 0, 45) == 0,
          "volume keys: a flat volume while keyed: %d", re_project_vkey_level(p, RE_SOUND_CLIP, 0, 0, 45));
    CHECK(re_project_vkey_remove(p, RE_SOUND_CLIP, 0, 0, 40) && re_project_vkeys(p, RE_SOUND_CLIP, 0, 0, k, 8) == 1
              && re_project_vkeys_clear(p, RE_SOUND_CLIP, 0, 0) && !re_project_vkeys_clear(p, RE_SOUND_CLIP, 0, 0),
          "volume keys: removed, cleared");
    re_item it;
    re_project_item(p, 0, &it);
    int back = both_peak(p, 45);
    CHECK(it.volume == -6 && back < full * 6 / 10 && back > full * 4 / 10, "volume keys: cleared: the flat -6 dB back: %d (%d of %d)",
          it.volume, back, full);
    /* trimmed at its start: the keys stay on the same sound (the level at the new start: -15 dB, as at file
       frame 20) */
    re_project_vkey_set(p, RE_SOUND_CLIP, 0, 0, 0, -30);
    re_project_vkey_set(p, RE_SOUND_CLIP, 0, 0, 40, 0);
    re_project_begin(p);
    re_project_item(p, 0, &it);
    int trimmed = re_project_set_in_out(p, 0, it.in + 20, it.out);
    re_project_end(p);
    int at0 = both_peak(p, 2), at25 = both_peak(p, 25);
    CHECK(trimmed && re_project_vkey_level(p, RE_SOUND_CLIP, 0, 0, 0) == -15 && at0 > full / 12 && at0 < full / 3
              && at25 > full * 9 / 10,
          "volume keys: trimmed: the level at its start %d dB, heard %d then %d (of %d)",
          re_project_vkey_level(p, RE_SOUND_CLIP, 0, 0, 0), at0, at25, full);
    re_project_vkeys_clear(p, RE_SOUND_CLIP, 0, 0);
    /* a dissolve: its ends follow their clips' keys (both -60: the dissolve quiet) */
    re_project_add(p, snd, -1);
    int d = re_project_dissolve(p, 0, 10, 1);
    re_item di;
    re_project_item(p, d, &di);
    int loud_mix = both_peak(p, di.start + 5);
    re_project_vkey_set(p, RE_SOUND_CLIP, 0, 0, 0, -60);
    re_project_vkey_set(p, RE_SOUND_CLIP, 0, d + 1, 0, -60);
    int quiet_mix = both_peak(p, di.start + 5);
    CHECK(d > 0 && loud_mix > full / 2 && quiet_mix < full / 50, "volume keys: a dissolve's ends: %d, then %d", loud_mix,
          quiet_mix);
    re_project_undo(p);
    re_project_undo(p);
    re_project_undo(p);
    re_project_undo(p);
    /* a sound on an audio track */
    int ak = -1, ai = -1;
    CHECK(re_project_audio_add(p, tone, 0, 50, &ak, &ai) == 0 && re_project_vkey_set(p, RE_SOUND_AUDIO, ak, ai, 10, -12)
              && re_project_vkey_level(p, RE_SOUND_AUDIO, ak, ai, 30) == -12,
          "volume keys: a sound's: track %d, %d", ak, ai);
    CHECK(re_project_save(p, out) == 0, "volume keys: not saved");
    re_project_close(p);
    p = re_project_open(out, 1);
    CHECK(p && re_project_vkeys(p, RE_SOUND_AUDIO, 0, 0, k, 8) == 1 && k[0].frame == 10 && k[0].db == -12,
          "volume keys: saved and opened");
    re_project_close(p);
}

/* ---- titles that move (title.h): typed a letter at a time (the picture
   the whole text's size, letters shown as frames pass); rolled up the
   frame as end credits (below it, in the middle, above it; taller than
   the frame isn't shrunk); slid in from the left; kept when saved ---- */
static void lit_at(re_engine *e, int frame, int *n)
{
    re_engine_seek(e, frame);
    re_engine_poll(e);
    *n = shown_pos == frame && shown_w == 320 ? bright(0, 0, 320, 180) : -1;
}

static void titles_moving(const char *a, const char *out)
{
    re_title t;
    re_title_default(&t);
    snprintf(t.text, sizeof(t.text), "Hello\nAll");
    t.style = RE_TITLE_PLAIN;
    CHECK(re_title_typed(&t, 0, 25) == 1 && re_title_typed(&t, 10, 25) == 7 && re_title_typed(&t, 40, 25) == 8,
          "moving titles: typed letters %d %d %d", re_title_typed(&t, 0, 25), re_title_typed(&t, 10, 25),
          re_title_typed(&t, 40, 25));
    uint8_t *all = NULL, *part = NULL, *none = NULL;
    int w = 0, h = 0, w2 = 0, h2 = 0, w3 = 0, h3 = 0, lit_all = 0, lit_part = 0, lit_none = 0;
    re_title_render(&t, 200, &all, &w, &h);
    re_title_render_part(&t, 200, 3, &part, &w2, &h2);
    re_title_render_part(&t, 200, 0, &none, &w3, &h3);
    for (int i = 0; all && part && none && w == w2 && h == h2 && w == w3 && i < w * h; i++) {
        lit_all += all[i * 4 + 3] > 128;
        lit_part += part[i * 4 + 3] > 128;
        lit_none += none[i * 4 + 3] > 128;
    }
    CHECK(w == w2 && h == h2 && w == w3 && lit_all > 0 && lit_part > lit_all / 5 && lit_part < lit_all / 2 && !lit_none,
          "moving titles: typed 3 of 8: %dx%d (all %dx%d), lit %d of %d, none %d", w2, h2, w, h, lit_part, lit_all,
          lit_none);
    free(all);
    free(part);
    free(none);

    re_engine_io io = {show, NULL, clk, NULL, 48000, 2, NULL};
    re_project *p = re_project_new();
    re_project_add(p, a, -1);
    re_project_add(p, a, -1);
    t.anim = RE_TITLE_TYPE;
    t.size = 12;
    int i = re_project_title_add(p, &t, 0, 40);
    re_project_overlay_set(p, i, RE_PLACE_CENTRE, -1, -1);
    re_engine *e = re_engine_open_producer(re_project_profile(p), re_project_producer(p), 1, &io);
    int n0, n5, n30;
    lit_at(e, 0, &n0);
    lit_at(e, 5, &n5);
    lit_at(e, 30, &n30);
    CHECK(n0 > 0 && n5 > n0 && n30 > n5, "moving titles: typed: lit %d, %d, %d (frames 0, 5, 30)", n0, n5, n30);
    re_engine_close(e);
    /* rolled: six lines, taller than... no: from below to above */
    re_title r;
    re_title_default(&r);
    snprintf(r.text, sizeof(r.text), "One\nTwo\nThree\nFour\nFive\nSix");
    r.style = RE_TITLE_PLAIN;
    r.size = 8;
    r.anim = RE_TITLE_ROLL;
    re_project_title_set(p, i, &r);
    re_overlay o;
    double b[4];
    re_project_overlay(p, i, &o);
    e = re_engine_open_producer(re_project_profile(p), re_project_producer(p), 1, &io);
    int r0, r20, r39;
    lit_at(e, 0, &r0);
    lit_at(e, 20, &r20);
    lit_at(e, 39, &r39);
    CHECK(r0 == 0 && r20 > 100 && r39 == 0 && !re_project_overlay_box(p, i, 0, b),
          "moving titles: rolled: lit %d, %d, %d (frames 0, 20, 39)", r0, r20, r39);
    re_engine_close(e);
    /* end credits taller than the frame: not made smaller */
    char *c = r.text;
    c[0] = 0;
    for (int k = 0; k < 30; k++)
        snprintf(c + strlen(c), sizeof(r.text) - strlen(c), "%sLine %d", k ? "\n" : "", k);
    re_project_title_set(p, i, &r);
    CHECK(!re_project_overlay_box(p, i, 0, b) && b[3] > 100, "moving titles: credits taller than the frame: %g%% high",
          b[3]);
    /* slid in */
    snprintf(r.text, sizeof(r.text), "Slide");
    r.anim = RE_TITLE_SLIDE;
    r.size = 15;
    re_project_title_set(p, i, &r);
    re_project_overlay_set(p, i, RE_PLACE_TOP_RIGHT, -1, -1);
    e = re_engine_open_producer(re_project_profile(p), re_project_producer(p), 1, &io);
    int s0, s30, right;
    lit_at(e, 0, &s0);
    lit_at(e, 30, &s30);
    right = bright(160, 0, 320, 90);
    CHECK(s0 == 0 && s30 > 100 && right > s30 / 2, "moving titles: slid in: lit %d, then %d (%d at the top right)", s0,
          s30, right);
    re_engine_close(e);
    CHECK(re_project_save(p, out) == 0, "moving titles: not saved");
    re_project_close(p);
    p = re_project_open(out, 1);
    re_title back;
    CHECK(p && !re_project_title(p, i, &back) && back.anim == RE_TITLE_SLIDE, "moving titles: saved and opened: anim %d",
          p ? back.anim : -1);
    re_project_close(p);
}

/* ---- overlays dragged in the Viewer: put "where dragged" (RE_PLACE_FREE,
   its top left and size); shown there; kept in the frame; a title's size
   its own; with keyframes, moving between two dragged places; saved and
   opened again ---- */
static void dragged_overlays(const char *a, const char *full, const char *out)
{
    re_engine_io io = {show, NULL, clk, NULL, 48000, 2, NULL};
    re_project *p = re_project_new();
    re_project_add(p, a, -1);
    int i = re_project_overlay_add(p, full, 0, 25);
    re_overlay o;
    double b[4];
    CHECK(i == 0 && re_project_overlay_move(p, i, 100, 200, 30) == 1 && !re_project_overlay(p, i, &o)
              && o.place == RE_PLACE_FREE && o.x == 100 && o.y == 200 && o.size == 30,
          "dragged: moved: place %d at %d,%d size %d", o.place, o.x, o.y, o.size);
    CHECK(!re_project_overlay_box(p, i, 5, b) && fabs(b[0] - 10) < 0.01 && fabs(b[1] - 20) < 0.01
              && fabs(b[2] - 30) < 0.01 && fabs(b[3] - 30) < 0.01,
          "dragged: its box %g,%g %gx%g", b[0], b[1], b[2], b[3]);
    CHECK(re_project_overlay_move(p, i, 100, 200, 30) == 0, "dragged: moved where it is: a change");
    re_engine *e = re_engine_open_producer(re_project_profile(p), re_project_producer(p), 1, &io);
    int in = luma_xy(e, 5, 32 + 48, 36 + 27), outside = luma_xy(e, 5, 250, 150);
    CHECK(in > 200 && outside < 120, "dragged: shown there: inside %d, outside %d", in, outside);
    CHECK(re_project_overlay_move(p, i, 2000, -50, -1) == 1 && !re_project_overlay(p, i, &o) && o.x == 700 && o.y == 0,
          "dragged: kept in the frame: %d,%d", o.x, o.y);
    re_engine_refresh(e);
    CHECK(luma_xy(e, 5, 300, 20) > 200 && luma_xy(e, 5, 20, 20) < 120, "dragged: shown at the right: %d %d",
          luma_xy(e, 5, 300, 20), luma_xy(e, 5, 20, 20));
    /* keyframes: from one dragged place to another */
    re_okey k0 = {0, RE_PLACE_FREE, 20, 100, 0, 0}, k1 = {20, RE_PLACE_FREE, 20, 100, 800, 800}, v;
    CHECK(re_project_overlay_key_set(p, i, &k0) && re_project_overlay_key_set(p, i, &k1)
              && !re_project_overlay_at_frame(p, i, 10, &v) && v.place == RE_PLACE_FREE && v.x == 400 && v.y == 400
              && !re_project_overlay_box(p, i, 10, b) && fabs(b[0] - 40) < 0.01 && fabs(b[1] - 40) < 0.01,
          "dragged: keyframes: at 10 %d,%d (box %g,%g)", v.x, v.y, b[0], b[1]);
    re_engine_refresh(e);
    CHECK(luma_xy(e, 10, 160, 90) > 200 && luma_xy(e, 0, 160, 90) < 120 && luma_xy(e, 0, 32, 18) > 200,
          "dragged: keyframes shown: %d %d %d", luma_xy(e, 10, 160, 90), luma_xy(e, 0, 160, 90), luma_xy(e, 0, 32, 18));
    re_engine_close(e);
    CHECK(re_project_save(p, out) == 0, "dragged: not saved");
    re_project_close(p);
    p = re_project_open(out, 1);
    re_okey ks[4];
    int n = p ? re_project_overlay_keys(p, 0, ks, 4) : 0;
    CHECK(n == 2 && ks[1].place == RE_PLACE_FREE && ks[1].x == 800 && ks[1].y == 800,
          "dragged: saved and opened: %d keys (%d,%d)", n, n > 1 ? ks[1].x : -1, n > 1 ? ks[1].y : -1);
    CHECK(re_project_overlay_keys_clear(p, 0) && !re_project_overlay(p, 0, &o) && o.place == RE_PLACE_FREE && o.x == 0
              && o.y == 0,
          "dragged: keyframes cleared: the first's place kept: %d at %d,%d", o.place, o.x, o.y);
    /* a title: its size its own */
    re_title t;
    re_title_default(&t);
    snprintf(t.text, sizeof(t.text), "Moved");
    int ti = re_project_title_add(p, &t, 30, 20);
    re_overlay to;
    re_project_overlay(p, ti, &to);
    int size = to.size;
    CHECK(ti >= 0 && re_project_overlay_move(p, ti, 50, 50, 90) == 1 && !re_project_overlay(p, ti, &to)
              && to.place == RE_PLACE_FREE && to.size == size && !re_project_overlay_box(p, ti, 0, b) && fabs(b[0] - 5) < 0.01,
          "dragged: a title: place %d, size %d (was %d), box x %g", to.place, to.size, size, b[0]);
    re_project_close(p);
}

/* ---- the sound alone exported: a WAV (16-bit PCM) and an MP3 (LAME, the
   quality's bit rate), with no video stream, the project's length, every
   frame told, and the sound in it; a format's name and ending ---- */
static void stream_info(const char *file, int *video, int *codec, double *secs, int64_t *rate, double *peak)
{
    AVFormatContext *fc = NULL;
    *video = 0, *codec = -1, *secs = 0, *rate = 0, *peak = 0;
    if (avformat_open_input(&fc, file, NULL, NULL) || avformat_find_stream_info(fc, NULL) < 0) {
        if (fc)
            avformat_close_input(&fc);
        return;
    }
    int as = -1;
    for (unsigned i = 0; i < fc->nb_streams; i++) {
        AVCodecParameters *cp = fc->streams[i]->codecpar;
        if (cp->codec_type == AVMEDIA_TYPE_VIDEO)
            *video = 1;
        else if (cp->codec_type == AVMEDIA_TYPE_AUDIO) {
            *codec = cp->codec_id;
            *rate = cp->bit_rate;
            as = (int) i;
        }
    }
    *secs = fc->duration / (double) AV_TIME_BASE;
    const AVCodec *dc = as >= 0 ? avcodec_find_decoder(fc->streams[as]->codecpar->codec_id) : NULL;
    AVCodecContext *c = dc ? avcodec_alloc_context3(dc) : NULL;
    if (c && avcodec_parameters_to_context(c, fc->streams[as]->codecpar) >= 0 && avcodec_open2(c, dc, NULL) >= 0) {
        AVPacket *pk = av_packet_alloc();
        AVFrame *fr = av_frame_alloc();
        while (av_read_frame(fc, pk) >= 0) { /* (the loudest sample, as a fraction of full scale) */
            if (pk->stream_index == as && avcodec_send_packet(c, pk) >= 0)
                while (avcodec_receive_frame(c, fr) >= 0) {
                    for (int s = 0; s < fr->nb_samples * (fr->format == AV_SAMPLE_FMT_S16 ? fr->ch_layout.nb_channels : 1); s++) {
                        double v = fr->format == AV_SAMPLE_FMT_S16 ? ((int16_t *) fr->data[0])[s] / 32768.0
                                   : fr->format == AV_SAMPLE_FMT_FLTP ? ((float *) fr->data[0])[s]
                                   : fr->format == AV_SAMPLE_FMT_S16P ? ((int16_t *) fr->data[0])[s] / 32768.0 : 0;
                        if (fabs(v) > *peak)
                            *peak = fabs(v);
                    }
                }
            av_packet_unref(pk);
        }
        av_frame_free(&fr);
        av_packet_free(&pk);
    }
    avcodec_free_context(&c);
    avformat_close_input(&fc);
}

/* ---- MKV and GIF exports: the container, the video codec, the size; a GIF has no sound and is 480 lines at
   most unless asked */
static void probe(const char *file, char *fmt, int fmt_size, int *vcodec, int *w, int *h, int *audio, int *frames)
{
    AVFormatContext *fc = NULL;
    *fmt = 0, *vcodec = -1, *w = *h = *audio = *frames = 0;
    if (avformat_open_input(&fc, file, NULL, NULL) < 0)
        return;
    if (avformat_find_stream_info(fc, NULL) >= 0) {
        snprintf(fmt, fmt_size, "%s", fc->iformat->name);
        for (unsigned i = 0; i < fc->nb_streams; i++) {
            AVCodecParameters *cp = fc->streams[i]->codecpar;
            if (cp->codec_type == AVMEDIA_TYPE_VIDEO && *vcodec < 0) {
                *vcodec = cp->codec_id, *w = cp->width, *h = cp->height;
                AVPacket *pk = av_packet_alloc();
                while (pk && av_read_frame(fc, pk) >= 0) {
                    *frames += pk->stream_index == (int) i;
                    av_packet_unref(pk);
                }
                av_packet_free(&pk);
            }
            *audio |= cp->codec_type == AVMEDIA_TYPE_AUDIO;
        }
    }
    avformat_close_input(&fc);
}

static void other_exports(const char *proj, const char *big)
{
    char err[200], fmt[64];
    int vc, w, h, audio, frames;
    re_project *p = re_project_open(proj, 0);
    int len = p ? re_project_length(p) : 0;
    re_project_close(p);
    re_export_settings s = {0, RE_EXPORT_NORMAL, 0, NULL, 0, 0, 0, 0, 0, RE_EXPORT_MKV};
    int r = re_export(proj, "other-test.mkv", &s, NULL, NULL, NULL, err, sizeof(err));
    probe("other-test.mkv", fmt, sizeof(fmt), &vc, &w, &h, &audio, &frames);
    CHECK(r == 0 && strstr(fmt, "matroska") && vc != AV_CODEC_ID_NONE && vc >= 0 && w == 320 && h == 180 && audio
              && frames == len,
          "MKV export: %d (%s), %s, codec %d, %dx%d, sound %d, %d frames (%d)", r, err, fmt, vc, w, h, audio, frames, len);
    s.format = RE_EXPORT_GIF;
    r = re_export(proj, "other-test.gif", &s, NULL, NULL, NULL, err, sizeof(err));
    probe("other-test.gif", fmt, sizeof(fmt), &vc, &w, &h, &audio, &frames);
    CHECK(r == 0 && !strcmp(fmt, "gif") && vc == AV_CODEC_ID_GIF && w == 320 && h == 180 && !audio && frames == len
              && strstr(re_export_report(), "encoder gif,"),
          "GIF export: %d (%s), %s, codec %d, %dx%d, sound %d, %d frames (%d)", r, err, fmt, vc, w, h, audio, frames, len);
    /* a big project: the GIF 480 lines; asked for 360, 360 */
    p = re_project_new();
    re_project_add(p, big, -1);
    CHECK(!re_project_save(p, "other-big-test.mlt"), "GIF export: the big project saved");
    re_project_close(p);
    s.range = 1, s.in = 0, s.out = 2;
    r = re_export("other-big-test.mlt", "other-test.gif", &s, NULL, NULL, NULL, err, sizeof(err));
    probe("other-test.gif", fmt, sizeof(fmt), &vc, &w, &h, &audio, &frames);
    CHECK(r == 0 && h == RE_EXPORT_GIF_HEIGHT && frames == 3, "GIF export of a big project: %d (%s), %dx%d, %d frames", r,
          err, w, h, frames);
    s.height = 360;
    r = re_export("other-big-test.mlt", "other-test.gif", &s, NULL, NULL, NULL, err, sizeof(err));
    probe("other-test.gif", fmt, sizeof(fmt), &vc, &w, &h, &audio, &frames);
    CHECK(r == 0 && h == 360, "GIF export at 360 lines: %d (%s), %dx%d", r, err, w, h);
    CHECK(re_export_format_of("mkv") == RE_EXPORT_MKV && re_export_format_of("gif") == RE_EXPORT_GIF
              && !strcmp(re_export_format_name(RE_EXPORT_GIF), "gif") && re_export_is_sound(RE_EXPORT_MP3)
              && !re_export_is_sound(RE_EXPORT_GIF) && !re_export_is_sound(RE_EXPORT_MKV),
          "other exports: the formats' names");
    remove("other-test.mkv");
    remove("other-test.gif");
    remove("other-big-test.mlt");
}

static void sound_exports(const char *proj)
{
    re_project *p = re_project_open(proj, 0);
    int len = p ? re_project_length(p) : 0;
    re_project_close(p);
    char err[200];
    int video, codec;
    double secs, peak;
    int64_t rate;
    re_export_settings s = {0, RE_EXPORT_NORMAL, 1, NULL, 0, 0, 0, 0, 0, RE_EXPORT_WAV};
    counted = 0;
    stop_at = 0;
    int r = re_export(proj, "sound-test.wav", &s, count_progress, stop_when, NULL, err, sizeof(err));
    stream_info("sound-test.wav", &video, &codec, &secs, &rate, &peak);
    CHECK(r == 0 && counted == len && !video && codec == AV_CODEC_ID_PCM_S16LE && fabs(secs - len / 25.0) < 0.1
              && peak > 0.05,
          "sound export: WAV: %d (%s), told %d of %d, video %d, codec %d, %.2f s, peak %.3f", r, err, counted, len,
          video, codec, secs, peak);
    s.format = RE_EXPORT_MP3;
    s.quality = RE_EXPORT_HIGH;
    r = re_export(proj, "sound-test.mp3", &s, NULL, NULL, NULL, err, sizeof(err));
    stream_info("sound-test.mp3", &video, &codec, &secs, &rate, &peak);
    CHECK(r == 0 && !video && codec == AV_CODEC_ID_MP3 && rate >= 300000 && fabs(secs - len / 25.0) < 0.2
              && peak > 0.05,
          "sound export: MP3: %d (%s), video %d, codec %d, %lld bit/s, %.2f s, peak %.3f", r, err, video, codec,
          (long long) rate, secs, peak);
    s.quality = RE_EXPORT_SMALL;
    r = re_export(proj, "sound-test.mp3", &s, NULL, NULL, NULL, err, sizeof(err));
    stream_info("sound-test.mp3", &video, &codec, &secs, &rate, &peak);
    CHECK(r == 0 && rate > 100000 && rate < 160000, "sound export: MP3, small: %d (%s), %lld bit/s", r, err,
          (long long) rate);
    counted = 0;
    stop_at = 10; /* (stopped: nothing left) */
    r = re_export(proj, "sound-test2.wav", &s, count_progress, stop_when, NULL, err, sizeof(err));
    FILE *f = fopen("sound-test2.wav", "rb");
    CHECK(r == 1 && !f, "sound export: stopped: %d, file left %d", r, f != NULL);
    if (f)
        fclose(f);
    CHECK(!strcmp(re_export_format_name(RE_EXPORT_MP3), "mp3") && !strcmp(re_export_format_name(RE_EXPORT_WAV), "wav")
              && !strcmp(re_export_format_name(RE_EXPORT_MP4), "mp4") && re_export_format_of("wav") == RE_EXPORT_WAV
              && re_export_format_of("mp3") == RE_EXPORT_MP3 && re_export_format_of("ogg") == -1,
          "sound export: the formats' names");
    remove("sound-test.wav");
    remove("sound-test.mp3");
}

/* ---- markers: added in any order, kept by frame; one a frame (added again:
   renamed); renamed, removed; the next and the one before; none in an
   empty project; undone and redone; saved and opened again ---- */
static void markers(const char *a, const char *b, const char *out)
{
    re_project *p = re_project_new();
    re_marker m;
    CHECK(re_project_marker_add(p, 5, "x") < 0 && re_project_markers(p) == 0, "markers: one in an empty project");
    re_project_add(p, a, -1);
    re_project_add(p, b, -1);
    CHECK(re_project_marker_add(p, 100, "Two") == 0 && re_project_marker_add(p, 20, "One") == 0
              && re_project_marker_add(p, 140, "Three") == 2 && re_project_markers(p) == 3,
          "markers: added: %d", re_project_markers(p));
    CHECK(!re_project_marker(p, 0, &m) && m.frame == 20 && !strcmp(m.text, "One") && !re_project_marker(p, 2, &m)
              && m.frame == 140 && re_project_marker(p, 3, &m) < 0,
          "markers: not in frame order");
    CHECK(re_project_marker_add(p, 100, "Middle") == 1 && re_project_markers(p) == 3 && !re_project_marker(p, 1, &m)
              && !strcmp(m.text, "Middle"),
          "markers: added on a marker: %d, \"%s\"", re_project_markers(p), m.text);
    CHECK(re_project_marker_at(p, 140) == 2 && re_project_marker_at(p, 141) < 0, "markers: at");
    CHECK(re_project_marker_next(p, 20, 1) == 100 && re_project_marker_next(p, 99, 1) == 100
              && re_project_marker_next(p, 140, 1) < 0 && re_project_marker_next(p, 100, -1) == 20
              && re_project_marker_next(p, 20, -1) < 0 && re_project_marker_next(p, 0, 1) == 20,
          "markers: next and before");
    CHECK(re_project_marker_rename(p, 0, "Start") == 0 && re_project_marker_rename(p, 0, "Start") < 0
              && re_project_marker_rename(p, 7, "x") < 0,
          "markers: renamed");
    CHECK(re_project_marker_remove(p, 1) == 0 && re_project_markers(p) == 2 && !re_project_marker(p, 1, &m)
              && m.frame == 140 && re_project_marker_remove(p, 2) < 0,
          "markers: removed: %d", re_project_markers(p));
    CHECK(re_project_undo(p) && re_project_markers(p) == 3 && re_project_undo(p) && !re_project_marker(p, 0, &m)
              && !strcmp(m.text, "One") && re_project_redo(p) && !re_project_marker(p, 0, &m) && !strcmp(m.text, "Start"),
          "markers: undo and redo: %d, \"%s\"", re_project_markers(p), m.text);
    re_project_redo(p);
    { /* (Shotcut's, in any order: read by frame) */
        re_project *q = re_project_new();
        re_project_add(q, a, -1);
        mlt_properties qp = MLT_PRODUCER_PROPERTIES(re_project_producer(q));
        mlt_properties_set(qp, "shotcut:markers.0.start", "60");
        mlt_properties_set(qp, "shotcut:markers.0.text", "Late");
        mlt_properties_set(qp, "shotcut:markers.1.start", "10");
        mlt_properties_set(qp, "shotcut:markers.1.text", "Early");
        CHECK(re_project_markers(q) == 2 && !re_project_marker(q, 0, &m) && m.frame == 10 && !strcmp(m.text, "Early")
                  && re_project_marker_next(q, 0, 1) == 10,
              "markers: Shotcut's out of order: \"%s\" first", m.text);
        re_project_close(q);
    }
    CHECK(re_project_save(p, out) == 0, "markers: not saved");
    re_project_close(p);
    p = re_project_open(out, 1);
    CHECK(p && re_project_markers(p) == 2 && !re_project_marker(p, 0, &m) && m.frame == 20 && !strcmp(m.text, "Start")
              && !re_project_marker(p, 1, &m) && m.frame == 140 && !strcmp(m.text, "Three"),
          "markers: saved and opened: %d", p ? re_project_markers(p) : -1);
    re_project_close(p);
}

/* ---- File > Save frame: the frame under the playhead at the project's
   size (or one asked for), as RGBA; a colour clip's colour, a clip's; the
   engine plays on from where it was after it; written as a sprite and read
   back the same, and as a PNG ---- */
static void frame_grab(const char *a, const char *b)
{
    re_engine_io io = {show, NULL, clk, NULL, 48000, 2, NULL};
    re_project *p = re_project_new();
    re_project_add(p, a, -1);
    re_project_add(p, b, -1);
    CHECK(re_project_add_fill(p, 150, 25, 0x20C040) == 2, "frame grab: no colour clip");
    re_engine *e = re_engine_open_producer(re_project_profile(p), re_project_producer(p), 0.5, &io);
    uint8_t *rgba = NULL;
    int w = 0, h = 0;
    int r = re_engine_grab(e, 160, 0, 0, &rgba, &w, &h);
    uint8_t *px = rgba ? rgba + ((size_t) (h / 2) * w + w / 2) * 4 : NULL;
    CHECK(r == 0 && w == 320 && h == 180 && px && abs(px[0] - 0x20) < 8 && abs(px[1] - 0xC0) < 8 && abs(px[2] - 0x40) < 8,
          "frame grab: the colour clip: %d, %dx%d (not the preview's 160x90), %02x%02x%02x", r, w, h,
          px ? px[0] : 0, px ? px[1] : 0, px ? px[2] : 0);
    if (rgba && w == 320 && h == 180) { /* as a sprite: read back the same */
        CHECK(re_sprite_write_rgba("grab-test,ff9", "Frame", rgba, w, h) == 0, "frame grab: no sprite written");
        char names[4][13];
        uint8_t *back = NULL;
        int bw = 0, bh = 0, diff = 0;
        int n = re_sprites_names("grab-test,ff9", names, 4);
        if (n == 1 && !re_sprite_rgba("grab-test,ff9", 0, &back, &bw, &bh) && bw == w && bh == h)
            for (int i = 0; i < w * h * 4; i++)
                if ((i & 3) != 3 && back[i] != rgba[i])
                    diff++;
        CHECK(n == 1 && !strcmp(names[0], "frame") && bw == w && bh == h && back && !diff,
              "frame grab: the sprite read back: %d sprites (\"%s\"), %dx%d, %d bytes differ", n, n > 0 ? names[0] : "",
              bw, bh, diff);
        free(back);
        int pw = 0, ph = 0;
        CHECK(re_still_write_png("grab-test.png", rgba, w, h) == 0 && re_still_open("grab-test.png", &pw, &ph) == 0
                  && pw == w && ph == h,
              "frame grab: the PNG: %dx%d", pw, ph);
        remove("grab-test,ff9");
        remove("grab-test.png");
    }
    free(rgba);
    r = re_engine_grab(e, 10, 160, 90, &rgba, &w, &h); /* (a clip's, at a size asked for: a red's) */
    px = rgba ? rgba + ((size_t) (h / 2) * w + w / 2) * 4 : NULL;
    CHECK(r == 0 && w == 160 && h == 90 && px && px[0] > 150 && px[1] < 80 && px[2] < 80,
          "frame grab: a clip's frame, 160x90: %d, %dx%d, %02x%02x%02x", r, w, h, px ? px[0] : 0, px ? px[1] : 0,
          px ? px[2] : 0);
    free(rgba);
    CHECK(re_engine_grab(e, 9999, 0, 0, &rgba, &w, &h) < 0 && !rgba, "frame grab: past the end");
    int blue = luma_at(e, 100), red = luma_at(e, 11); /* (played on, right, from where it was) */
    CHECK(red > 0 && blue > 0 && red != blue && luma_at(e, 12) == red, "frame grab: played on after: %d %d", red, blue);
    re_engine_close(e);
    re_project_close(p);
}

/* ---- crop and turn (framing.c, reframe.c): set (kept within bounds); the
   picture cropped (what's left as big as fits), turned half round, turned
   a quarter (on its side, black beside it); before a pan and zoom; split,
   copied and pasted, a speed, undone; saved and opened; a dissolve's ends;
   taken off ---- */
static void framing(const char *a, const char *ramp, const char *out)
{
    re_engine_io io = {show, NULL, clk, NULL, 48000, 2, NULL};
    re_project *p = re_project_new();
    re_project_add(p, a, -1);    /* (320x180) */
    re_project_add(p, ramp, -1); /* 1 */
    re_item it;
    re_project_item(p, 1, &it);
    int s = it.start, n = it.length;
    re_framing f, g;
    CHECK(!re_project_framing(p, 1, &g) && re_framing_none(&g) && re_project_framing(p, 9, &g) == -1,
          "framing: none at first");
    memset(&f, 0, sizeof(f));
    f.left = 60; /* (kept to RE_CROP_MAX) */
    f.rotate = 270; /* (-90) */
    CHECK(re_project_set_framing(p, 1, &f) == 1 && !re_project_framing(p, 1, &g) && g.left == RE_CROP_MAX
              && g.rotate == -90 && re_project_set_framing(p, 1, &g) == 0,
          "framing: kept within bounds: %d, %d", g.left, g.rotate);
    re_project_undo(p);
    CHECK(!re_project_framing(p, 1, &g) && re_framing_none(&g), "framing: undone");
    re_engine *e = re_engine_open_producer(re_project_profile(p), re_project_producer(p), 1, &io);
    /* cropped by a quarter all round: the middle half, twice the size */
    f.left = f.right = f.top = f.bottom = 25;
    f.rotate = 0;
    re_project_set_framing(p, 1, &f);
    re_engine_refresh(e);
    int l = luma_xy(e, s + 2, 2, 90), m = luma_xy(e, s + 2, 160, 90), r = luma_xy(e, s + 2, 317, 90);
    CHECK(abs(l - ramp_y(81)) <= 4 && abs(m - ramp_y(160)) <= 4 && abs(r - ramp_y(238)) <= 4,
          "framing: cropped: %d %d %d (want %d %d %d)", l, m, r, ramp_y(81), ramp_y(160), ramp_y(238));
    /* only the sides: what's left at its own size, black beside it */
    f.top = f.bottom = 0;
    re_project_set_framing(p, 1, &f);
    re_engine_refresh(e);
    l = luma_xy(e, s + 2, 2, 90);
    m = luma_xy(e, s + 2, 100, 90);
    r = luma_xy(e, s + 2, 317, 90);
    CHECK(abs(l - 16) <= 3 && abs(r - 16) <= 3 && abs(m - ramp_y(100)) <= 4,
          "framing: the sides cropped: %d, %d (black), %d (want %d)", l, r, m, ramp_y(100));
    /* turned half round: right to left */
    memset(&f, 0, sizeof(f));
    f.rotate = 180;
    re_project_set_framing(p, 1, &f);
    re_engine_refresh(e);
    l = luma_xy(e, s + 2, 2, 90);
    r = luma_xy(e, s + 2, 317, 90);
    CHECK(abs(l - ramp_y(317)) <= 4 && abs(r - ramp_y(2)) <= 4, "framing: turned half round: %d %d", l, r);
    uint8_t *rgba = NULL; /* (a saved frame: RGBA, made from it) */
    int gw = 0, gh = 0;
    CHECK(!re_engine_grab(e, s + 2, 0, 0, &rgba, &gw, &gh) && gw == 320 && rgba[(90 * 320 + 2) * 4] > 230
              && rgba[(90 * 320 + 317) * 4] < 25,
          "framing: a saved frame turned too: %d, %d", rgba ? rgba[(90 * 320 + 2) * 4] : -1,
          rgba ? rgba[(90 * 320 + 317) * 4] : -1);
    free(rgba);
    /* a quarter clockwise: its left at the top, black beside it */
    f.rotate = 90;
    re_project_set_framing(p, 1, &f);
    re_engine_refresh(e);
    int side = luma_xy(e, s + 2, 20, 90), top = luma_xy(e, s + 2, 160, 20), bottom = luma_xy(e, s + 2, 160, 160);
    /* (9/16 the size: the frame's y 20 shows the picture's x 160 - 69.5 * 16 / 9) */
    CHECK(abs(side - 16) <= 3 && abs(top - ramp_y(36)) <= 5 && abs(bottom - ramp_y(284)) <= 5,
          "framing: a quarter: %d beside, %d at the top (want %d), %d at the bottom (want %d)", side, top, ramp_y(36),
          bottom, ramp_y(284));
    /* with a pan and zoom: the crop first (the motion moves over the cropped picture) */
    re_motion mo;
    mo.kind = 1;
    mo.amount = 50;
    memset(&f, 0, sizeof(f));
    re_project_set_framing(p, 1, &f); /* (none: the crop's filter put on after the motion's) */
    re_project_set_motion(p, 1, &mo);
    f.left = 10;
    re_project_set_framing(p, 1, &f);
    long fi = -1, ai = -1;
    if (!re_project_save(p, out)) { /* (the order of the filters in the saved file: MLT's) */
        FILE *sf = fopen(out, "r");
        static char xml[1 << 16];
        size_t got = sf ? fread(xml, 1, sizeof(xml) - 1, sf) : 0;
        xml[got] = 0;
        if (sf)
            fclose(sf);
        char *x = strstr(xml, ">reeledit_framing<"), *y = strstr(xml, ">affineSizePosition<");
        fi = x ? x - xml : -1;
        ai = y ? y - xml : -1;
    }
    CHECK(fi >= 0 && ai >= 0 && fi < ai, "framing: before the pan and zoom: %ld, %ld", fi, ai);
    re_motion_none(&mo);
    re_project_set_motion(p, 1, &mo);
    /* split: both parts; a speed; copied and pasted */
    f.rotate = 180;
    re_project_set_framing(p, 1, &f);
    re_project_split(p, s + n / 2);
    CHECK(!re_project_framing(p, 2, &g) && g.left == 10 && g.rotate == 180, "framing: split: %d %d", g.left,
          g.rotate);
    re_project_undo(p);
    re_project_set_framing(p, 0, &f); /* (a video's: a picture has no speed) */
    CHECK(re_project_speed(p, 0, 50) == 1 && !re_project_framing(p, 0, &g) && g.left == 10 && g.rotate == 180,
          "framing: kept through a speed change: %d %d", g.left, g.rotate);
    re_project_undo(p);
    re_project_undo(p);
    re_copy *c = re_project_copy(p, RE_COPY_CLIP, 0, 1);
    re_project_item(p, 1, &it);
    int pasted = c ? re_project_paste(p, c, it.start + it.length, NULL) : -1;
    CHECK(pasted > 0 && !re_project_framing(p, pasted, &g) && g.left == 10 && g.rotate == 180,
          "framing: pasted: %d: %d %d", pasted, g.left, g.rotate);
    re_copy_free(c);
    re_project_undo(p);
    /* saved and opened */
    CHECK(!re_project_save(p, out) && count(out, "reeledit_framing") == 2, "framing: saved: %d",
          count(out, "reeledit_framing"));
    re_engine_close(e);
    re_project_close(p);
    p = re_project_open(out, 1);
    CHECK(p && !re_project_framing(p, 1, &g) && g.left == 10 && g.rotate == 180, "framing: opened: %d %d",
          p ? g.left : -9, p ? g.rotate : -9);
    e = re_engine_open_producer(re_project_profile(p), re_project_producer(p), 1, &io);
    re_project_item(p, 1, &it);
    l = luma_xy(e, it.start + 2, 160, 90);
    CHECK(l >= 0 && abs(l - ramp_y(160 + 16)) <= 5, "framing: opened: the middle %d (want %d)", l, ramp_y(176));
    /* a dissolve into the next clip: its end turned as the clip is */
    re_project_add(p, ramp, -1);
    int d = re_project_dissolve(p, 1, 10, 0);
    re_engine_refresh(e);
    re_item di;
    re_project_item(p, d, &di);
    int during = luma_xy(e, di.start + 1, 40, 90);
    /* (mostly the turned clip: at the left, the picture's x 296) */
    CHECK(d > 0 && during > ramp_y(200), "framing: through a dissolve: %d at x 40 (want bright)", during);
    /* taken off */
    memset(&f, 0, sizeof(f));
    CHECK(re_project_set_framing(p, 1, &f) == 1 && !re_project_framing(p, 1, &g) && re_framing_none(&g),
          "framing: taken off");
    re_engine_refresh(e);
    re_project_item(p, 1, &it);
    l = luma_xy(e, it.start + 2, 2, 90);
    CHECK(abs(l - ramp_y(2)) <= 3, "framing: as it was: %d", l);
    re_engine_close(e);
    re_project_close(p);
    /* a big picture cropped: asked for bigger, so the part kept is sharp (fine stripes still there) */
    int bw = 1280, bh = 720;
    uint8_t *big = malloc((size_t) bw * bh * 4);
    for (int y = 0; big && y < bh; y++)
        for (int x = 0; x < bw; x++) {
            uint8_t v = (x / 2) % 2 ? 255 : 0;
            uint8_t *q = big + ((size_t) y * bw + x) * 4;
            q[0] = q[1] = q[2] = v;
            q[3] = 255;
        }
    CHECK(big && !re_still_write_png("stripes-test.png", big, bw, bh), "framing: no stripes picture");
    free(big);
    p = re_project_new();
    re_project_add(p, a, -1);
    re_project_add(p, "stripes-test.png", -1);
    f.left = f.right = f.top = f.bottom = 37;
    f.rotate = 0;
    re_project_set_framing(p, 1, &f);
    re_project_item(p, 1, &it);
    e = re_engine_open_producer(re_project_profile(p), re_project_producer(p), 1, &io);
    int edges = 0, prev = luma_xy(e, it.start + 2, 100, 90);
    for (int x = 101; prev >= 0 && x < 220; x++) {
        int v = shown_luma[90 * 320 + x];
        edges += abs(v - prev) > 60;
        prev = v;
    }
    CHECK(edges > 30, "framing: a big picture cropped: %d sharp edges in 120 pixels (want stripes)", edges);
    re_engine_close(e);
    re_project_close(p);
    remove("stripes-test.png");
}

/* ---- colour LUTs (cube.c, cubelook.c): .cube files checked (3D, 1D, a
   domain; not one, too few lines, not there); one on a clip: the identity
   leaves it as it was, an inverting one inverts it (the picture, and a
   saved frame's colours), half strength between; red everywhere; split,
   a speed, copied and pasted, undone; saved as Shotcut's and opened; a
   dissolve's end; taken off ---- */
static void write_cube(const char *file, const char *head, int n, int invert, int red)
{
    FILE *f = fopen(file, "w");
    if (!f)
        return;
    fprintf(f, "# a test\nTITLE \"test\"\n%s\n", head);
    if (strstr(head, "1D")) {
        for (int i = 0; i < n; i++) {
            double v = (double) i / (n - 1);
            v = invert ? 1 - v : v;
            fprintf(f, "%f %f %f\n", v, v, v);
        }
    } else {
        for (int b = 0; b < n; b++)
            for (int g = 0; g < n; g++)
                for (int r = 0; r < n; r++) {
                    double c[3] = {(double) r / (n - 1), (double) g / (n - 1), (double) b / (n - 1)};
                    for (int k = 0; k < 3; k++)
                        c[k] = red ? (k == 0) : invert ? 1 - c[k] : c[k];
                    fprintf(f, "%f %f %f\n", c[0], c[1], c[2]);
                }
    }
    fclose(f);
}

static void cube_luts(const char *a, const char *ramp, const char *out)
{
    const char *why = NULL;
    char inv[PATH_MAX + 32]; /* (a whole path, as a dropped file's: MLT gives a relative one the project's place) */
    if (!getcwd(inv, PATH_MAX))
        inv[0] = 0;
    strcat(inv, "/invert-test.cube");
    write_cube("same-test.cube", "LUT_3D_SIZE 5", 5, 0, 0);
    write_cube("invert-test.cube", "LUT_3D_SIZE 3", 3, 1, 0);
    write_cube("invert1d-test.cube", "LUT_1D_SIZE 16", 16, 1, 0);
    write_cube("red-test.cube", "LUT_3D_SIZE 2", 2, 0, 1);
    write_cube("half-test.cube", "DOMAIN_MAX 2 2 2\nLUT_3D_SIZE 2", 2, 0, 0); /* (0..2 in, 0..1 out: halved) */
    write_cube("short-test.cube", "LUT_3D_SIZE 4", 3, 0, 0);                  /* (27 lines of 64) */
    FILE *nf = fopen("notone-test.cube", "w");
    if (nf) {
        fputs("hello there\n", nf);
        fclose(nf);
    }
    CHECK(!re_cube_check("same-test.cube", &why) && !why && !re_cube_check("invert1d-test.cube", NULL),
          "LUTs: good files refused: %s", why ? why : "");
    CHECK(re_cube_check("short-test.cube", &why) == -1 && why && re_cube_check("notone-test.cube", &why) == -1
              && re_cube_check("nothere-test.cube", &why) == -1 && strstr(why, "read"),
          "LUTs: bad files taken: %s", why ? why : "");
    for (int bt709 = 0; bt709 < 2; bt709++) { /* (red's luma by the colour space: 601's 0.299, 709's 0.2126) */
        uint8_t *t = re_cube_table("red-test.cube", bt709), img[6] = {128, 128, 128, 128, 128, 128};
        if (t)
            re_cube_yuv420p(t, img, 2, 2, 100);
        int want = bt709 ? 63 : 81;
        CHECK(t && abs(img[0] - want) <= 2 && img[5] > 200, "LUTs: red in BT.%s: Y %d (want %d), V %d",
              bt709 ? "709" : "601", img[0], want, img[5]);
        if (t && !bt709) { /* (half: half way, its colour too) */
            uint8_t half[6] = {128, 128, 128, 128, 128, 128};
            re_cube_yuv420p(t, half, 2, 2, 50);
            CHECK(abs(half[0] - (128 + want) / 2) <= 2 && abs(half[4] - (128 + img[4]) / 2) <= 2
                      && abs(half[5] - (128 + img[5]) / 2) <= 2,
                  "LUTs: red at half strength: Y %d, U %d, V %d", half[0], half[4], half[5]);
        }
        free(t);
    }
    re_engine_io io = {show, NULL, clk, NULL, 48000, 2, NULL};
    re_project *p = re_project_new();
    re_project_add(p, a, -1);    /* (320x180) */
    re_project_add(p, ramp, -1); /* 1 */
    re_item it;
    re_project_item(p, 1, &it);
    int s = it.start, n = it.length;
    char file[256];
    int st = 0;
    CHECK(!re_project_lut(p, 1, file, sizeof(file), &st) && !file[0] && re_project_lut(p, 9, file, sizeof(file), &st) == -1,
          "LUTs: none at first");
    re_engine *e = re_engine_open_producer(re_project_profile(p), re_project_producer(p), 1, &io);
    int l0 = luma_xy(e, s + 2, 40, 90), r0 = luma_xy(e, s + 2, 280, 90);
    CHECK(re_project_set_lut(p, 1, "same-test.cube", 100) == 1 && re_project_set_lut(p, 1, "same-test.cube", 100) == 0,
          "LUTs: put on (once)");
    re_engine_refresh(e);
    int l = luma_xy(e, s + 2, 40, 90), r = luma_xy(e, s + 2, 280, 90);
    CHECK(abs(l - l0) <= 2 && abs(r - r0) <= 2, "LUTs: the identity: %d %d (were %d %d)", l, r, l0, r0);
    re_project_set_lut(p, 1, "invert-test.cube", 100);
    re_engine_refresh(e);
    l = luma_xy(e, s + 2, 40, 90);
    r = luma_xy(e, s + 2, 280, 90);
    CHECK(abs(l - (251 - l0)) <= 3 && abs(r - (251 - r0)) <= 3, "LUTs: inverted: %d %d (want %d %d)", l, r, 251 - l0,
          251 - r0);
    re_project_set_lut(p, 1, "invert1d-test.cube", 100);
    re_engine_refresh(e);
    l = luma_xy(e, s + 2, 40, 90);
    CHECK(abs(l - (251 - l0)) <= 3, "LUTs: inverted by a 1D one: %d (want %d)", l, 251 - l0);
    re_project_set_lut(p, 1, "invert-test.cube", 50);
    re_engine_refresh(e);
    l = luma_xy(e, s + 2, 40, 90);
    CHECK(!re_project_lut(p, 1, file, sizeof(file), &st) && st == 50 && abs(l - 125) <= 3,
          "LUTs: half strength: %d, %d (want about 125)", st, l);
    re_project_set_lut(p, 1, "half-test.cube", 100);
    re_engine_refresh(e);
    r = luma_xy(e, s + 2, 280, 90);
    CHECK(abs(r - (16 + (r0 - 16) / 2)) <= 4, "LUTs: a domain of 0..2: %d (want %d)", r, 16 + (r0 - 16) / 2);
    re_project_set_lut(p, 1, "red-test.cube", 100);
    uint8_t *rgba = NULL;
    int gw = 0, gh = 0;
    re_engine_grab(e, s + 2, 0, 0, &rgba, &gw, &gh);
    uint8_t *px = rgba && gw == 320 ? rgba + (90 * 320 + 160) * 4 : NULL;
    CHECK(px && px[0] > 220 && px[1] < 40 && px[2] < 40, "LUTs: all red, a saved frame: %02x%02x%02x",
          px ? px[0] : 0, px ? px[1] : 0, px ? px[2] : 0);
    free(rgba);
    /* split; a speed (a video's); copied and pasted */
    re_project_set_lut(p, 1, inv, 70);
    re_project_split(p, s + n / 2);
    CHECK(!re_project_lut(p, 2, file, sizeof(file), &st) && !strcmp(file, inv) && st == 70,
          "LUTs: split: \"%s\" %d", file, st);
    re_project_undo(p);
    re_project_set_lut(p, 0, inv, 70);
    CHECK(re_project_speed(p, 0, 50) == 1 && !re_project_lut(p, 0, file, sizeof(file), &st)
              && !strcmp(file, inv) && st == 70,
          "LUTs: kept through a speed change: \"%s\" %d", file, st);
    re_project_undo(p);
    re_project_undo(p);
    re_copy *c = re_project_copy(p, RE_COPY_CLIP, 0, 1);
    re_project_item(p, 1, &it);
    int pasted = c ? re_project_paste(p, c, it.start + it.length, NULL) : -1;
    CHECK(pasted > 0 && !re_project_lut(p, pasted, file, sizeof(file), &st) && !strcmp(file, inv)
              && st == 70,
          "LUTs: pasted: %d: \"%s\" %d", pasted, file, st);
    re_copy_free(c);
    re_project_undo(p);
    /* saved (as Shotcut's LUT (3D)) and opened */
    CHECK(!re_project_save(p, out) && count(out, "avfilter.lut3d") == 1 && count(out, ">lut3d<") == 1
              && count(out, "invert-test.cube") == 1,
          "LUTs: saved: %d %d", count(out, "avfilter.lut3d"), count(out, ">lut3d<"));
    re_engine_close(e);
    re_project_close(p);
    p = re_project_open(out, 1);
    CHECK(p && !re_project_lut(p, 1, file, sizeof(file), &st) && !strcmp(file, inv) && st == 70,
          "LUTs: opened: \"%s\" %d", p ? file : "", p ? st : -9);
    e = re_engine_open_producer(re_project_profile(p), re_project_producer(p), 1, &io);
    re_project_item(p, 1, &it);
    l = luma_xy(e, it.start + 2, 40, 90);
    int want = l0 + (251 - 2 * l0) * 70 / 100;
    CHECK(abs(l - want) <= 4, "LUTs: opened: %d (want %d)", l, want);
    /* a dissolve into the next clip: its end with the LUT too */
    re_project_set_lut(p, 1, inv, 100);
    re_project_add(p, ramp, -1);
    int d = re_project_dissolve(p, 1, 10, 0);
    re_engine_refresh(e);
    re_item di;
    re_project_item(p, d, &di);
    int during = luma_xy(e, di.start + 1, 40, 90);
    CHECK(d > 0 && during > 180, "LUTs: through a dissolve: %d (want bright: mostly the inverted clip)", during);
    /* taken off */
    CHECK(re_project_set_lut(p, 1, NULL, 100) == 1 && !re_project_lut(p, 1, file, sizeof(file), &st) && !file[0],
          "LUTs: taken off");
    re_engine_refresh(e);
    re_project_item(p, 1, &it);
    l = luma_xy(e, it.start + 2, 40, 90);
    CHECK(abs(l - l0) <= 2, "LUTs: as it was: %d", l);
    re_engine_close(e);
    re_project_close(p);
    const char *files[] = {"same-test.cube", "invert-test.cube", "invert1d-test.cube", "red-test.cube",
                           "half-test.cube", "short-test.cube", "notone-test.cube"};
    for (int k = 0; k < 7; k++)
        remove(files[k]);
}

/* ---- subtitles (subtitles.c): an .srt (CRLF, a BOM, UTF-8, tags,
   entities, out of order, one running into the next, one past the end) and
   a .vtt (no hours, settings, a NOTE); added as titles, one undo ---- */
static void subtitles(const char *a)
{
    FILE *f = fopen("subs-test.srt", "wb");
    if (f) {
        fputs("\xEF\xBB\xBF" "1\r\n00:00:01,000 --> 00:00:02,500\r\n<i>Caf\xC3\xA9</i> &amp; tea\r\nline two\r\n\r\n"
              "3\r\n00:00:00,200 --> 00:00:00,600\r\n{\\an8}First \xE2\x80\x99here\xE2\x80\x99\r\n\r\n"
              "2\r\n00:00:02,000 --> 00:00:03,000\r\nRuns into\r\n\r\n"
              "4\r\n01:00:00,000 --> 01:00:01,000\r\nPast the end\r\n\r\n", f);
        fclose(f);
    }
    if ((f = fopen("subs-test.vtt", "wb"))) {
        fputs("WEBVTT\n\nNOTE a comment\nnot a cue\n\n00:01.500 --> 00:02.000 align:start line:0\n"
              "Hello &lt;you&gt;\n\n", f);
        fclose(f);
    }
    re_cue *c = NULL;
    int n = re_subtitles_read("subs-test.srt", &c);
    CHECK(n == 4 && fabs(c[0].start - 0.2) < 1e-6 && !strcmp(c[0].text, "First 'here'")
              && fabs(c[1].start - 1.0) < 1e-6 && fabs(c[1].end - 2.5) < 1e-6
              && !strcmp(c[1].text, "Caf\xE9 & tea\nline two") && !strcmp(c[2].text, "Runs into")
              && fabs(c[3].start - 3600) < 1e-6,
          "subtitles: the .srt read: %d, \"%s\", \"%s\"", n, n > 0 ? c[0].text : "", n > 1 ? c[1].text : "");
    free(c);
    n = re_subtitles_read("subs-test.vtt", &c);
    CHECK(n == 1 && fabs(c[0].start - 1.5) < 1e-6 && fabs(c[0].end - 2.0) < 1e-6 && !strcmp(c[0].text, "Hello <you>"),
          "subtitles: the .vtt read: %d, \"%s\"", n, n > 0 ? c[0].text : "");
    free(c);
    CHECK(re_subtitles_read("nothere-test.srt", &c) == -1, "subtitles: a file not there");
    re_project *p = re_project_new();
    re_project_add(p, a, -1);
    re_project_add(p, a, -1);
    double fps = re_project_fps(p);
    re_title look;
    re_title_default(&look);
    int added = -1, skipped = -1;
    int r = re_project_subtitles_add(p, "subs-test.srt", &look, &added, &skipped);
    CHECK(r == 3 && added == 3 && skipped == 1 && re_project_track_overlays(p, 3) == 3,
          "subtitles: added %d (%d), skipped %d, %d on the titles track", r, added, skipped,
          re_project_track_overlays(p, 3));
    re_overlay o0, o1, o2;
    re_title t1;
    re_project_overlay(p, 0, &o0);
    re_project_overlay(p, 1, &o1);
    re_project_overlay(p, 2, &o2);
    re_project_title(p, 1, &t1);
    int f2 = (int) lround(2.0 * fps);
    CHECK(o0.title && o0.start == (int) lround(0.2 * fps) && o1.start == (int) lround(1.0 * fps)
              && o1.start + o1.length == f2 && !strcmp(t1.text, "Caf\xE9 & tea\nline two") && o2.start == f2,
          "subtitles: placed %d, %d+%d (cut to %d), %d: \"%s\"", o0.start, o1.start, o1.length, f2, o2.start,
          t1.text);
    /* written back as SubRip */
    char got[600] = "";
    int written = re_project_subtitles_write(p, "subs-out-test.srt");
    if ((f = fopen("subs-out-test.srt", "rb"))) {
        got[fread(got, 1, sizeof(got) - 1, f)] = 0;
        fclose(f);
    }
    CHECK(written == 3 && strstr(got, "2\r\n00:00:01,000 --> 00:00:02,000\r\nCaf\xC3\xA9 & tea\r\nline two\r\n\r\n3\r\n"),
          "subtitles: written %d: %s", written, got);
    n = re_subtitles_read("subs-out-test.srt", &c);
    CHECK(n == 3 && fabs(c[0].start - o0.start / fps) < 1e-3 && fabs(c[1].end - f2 / fps) < 1e-3
              && !strcmp(c[1].text, "Caf\xE9 & tea\nline two") && !strcmp(c[2].text, "Runs into"),
          "subtitles: read back: %d, %g, \"%s\"", n, n > 0 ? c[0].start : -1.0, n > 1 ? c[1].text : "");
    free(c);
    re_project_undo(p);
    CHECK(re_project_overlays(p) == 0, "subtitles: one undo: %d left", re_project_overlays(p));
    remove("subs-none-test.srt");
    CHECK(re_project_subtitles_write(p, "subs-none-test.srt") == 0 && !fopen("subs-none-test.srt", "rb"),
          "subtitles: none to write: no file");
    /* only titles: not a video on V2 */
    CHECK(re_project_overlay_add(p, a, 5, 10) >= 0 && re_project_title_add(p, &look, 30, 10) >= 0
              && re_project_subtitles_write(p, "subs-out-test.srt") == 1,
          "subtitles: a video and a title: %d written", re_project_subtitles_write(p, "subs-out-test.srt"));
    re_project_close(p);
    remove("subs-test.srt");
    remove("subs-test.vtt");
}

/* ---- the project's shape (shape.c): chosen before the first clip (its
   size, the clip's rate), changed later (the size, not the rate), the
   picture fitted with black around it; saved; the first clip's again only
   while empty ---- */
static void shapes(const char *a, const char *ramp, const char *out)
{
    re_engine_io io = {show, NULL, clk, NULL, 48000, 2, NULL};
    re_project *p = re_project_new();
    int w, h;
    CHECK(re_project_set_shape(p, 1080, 1920) == 1 && re_project_set_shape(p, 0, 0) == 1
              && re_project_set_shape(p, 1080, 1920) == 1,
          "shapes: chosen while empty");
    re_project_add(p, a, -1);
    double fps = re_project_fps(p);
    re_project *q = re_project_new();
    re_project_add(q, a, -1);
    double clip_fps = re_project_fps(q);
    re_project_close(q);
    CHECK(re_project_shape(p, &w, &h) == 2 && w == 1080 && h == 1920 && fabs(fps - clip_fps) < 1e-6
              && re_project_profile(p)->display_aspect_num == 9 && re_project_profile(p)->display_aspect_den == 16,
          "shapes: vertical chosen first: %dx%d at %g fps (the clip's %g)", w, h, fps, clip_fps);
    CHECK(re_project_set_shape(p, 0, 0) == 0, "shapes: the first clip's again with clips in it");
    re_project_add(p, ramp, -1);
    unsigned was = re_project_modified(p);
    CHECK(re_project_set_shape(p, 720, 1280) == 1 && re_project_shape(p, &w, &h) == 3 && w == 720 && h == 1280
              && re_project_modified(p) && fabs(re_project_fps(p) - fps) < 1e-6
              && re_project_set_shape(p, 720, 1280) == 0,
          "shapes: changed later: %dx%d", w, h);
    re_engine *e = re_engine_open_producer(re_project_profile(p), re_project_producer(p), 1, &io);
    re_item it;
    re_project_item(p, 1, &it);
    uint8_t *rgba = NULL;
    int gw = 0, gh = 0;
    re_engine_grab(e, it.start + 2, 0, 0, &rgba, &gw, &gh);
    int top = rgba && gw == 720 ? rgba[(40 * 720 + 360) * 4 + 1] : -1;
    int mid = rgba && gw == 720 ? rgba[(640 * 720 + 360) * 4 + 1] : -1;
    CHECK(gw == 720 && gh == 1280 && top >= 0 && top < 20 && mid > 60,
          "shapes: the picture fitted, black above: %dx%d, top %d, middle %d", gw, gh, top, mid);
    free(rgba);
    re_engine_close(e);
    CHECK(!re_project_save(p, out) && count(out, "width=\"720\"") >= 1 && count(out, "height=\"1280\"") >= 1,
          "shapes: saved");
    re_project_close(p);
    p = re_project_open(out, 1);
    CHECK(p && re_project_shape(p, &w, &h) == 3 && w == 720 && h == 1280, "shapes: opened: %dx%d", p ? w : 0,
          p ? h : 0);
    re_project_close(p);
}

/* ---- ripple across all tracks (ripple.c): a V1 clip removed, a ripple
   trim, a clip inserted: the overlay, the sound and the marker after the
   point move with it, what's before stays; one undo; off: nothing moves;
   no further than the gap ---- */
static void ripple_all(const char *a, const char *logo, const char *tone)
{
    re_project *p = re_project_new();
    re_project_add(p, a, -1);
    re_project_add(p, a, -1);
    re_project_add(p, a, -1);
    re_item i0, i1, i2;
    re_project_item(p, 0, &i0);
    re_project_item(p, 1, &i1);
    re_project_item(p, 2, &i2);
    int L = i1.length;
    re_project_set_ripple_all(p, 1);
    int early = re_project_overlay_add(p, logo, 2, 5);           /* (before the point: stays) */
    int late = re_project_overlay_add(p, logo, i2.start + 3, 5); /* (after it: moves) */
    int track = -1, si = -1;
    re_project_audio_add(p, tone, i2.start + 4, 5, &track, &si);
    re_project_marker_add(p, i2.start + 6, "Here");
    CHECK(early >= 0 && late >= 0 && track >= 0, "ripple all: set up");
    re_overlay o;
    re_audio au;
    re_marker mk;
    /* the middle clip removed (ripple): everything after moves back by its length */
    CHECK(re_project_remove(p, 1, 1) == 1, "ripple all: removed");
    re_project_overlay(p, 1, &o);
    int late_start = o.start;
    re_project_overlay(p, 0, &o);
    re_project_audio(p, track, 0, &au);
    re_project_marker(p, 0, &mk);
    CHECK(o.start == 2 && late_start == i2.start + 3 - L && au.start == i2.start + 4 - L && mk.frame == i2.start + 6 - L,
          "ripple all: after a removal: early %d, late %d (want %d), sound %d, marker %d", o.start, late_start,
          i2.start + 3 - L, au.start, mk.frame);
    re_project_undo(p);
    re_project_overlay(p, 1, &o);
    re_project_marker(p, 0, &mk);
    CHECK(o.start == i2.start + 3 && mk.frame == i2.start + 6, "ripple all: undone: %d, marker %d", o.start, mk.frame);
    /* a ripple trim (W: the second clip's end 10 frames sooner) */
    CHECK(re_project_trim(p, i1.start + L - 10, 1) == 1, "ripple all: trimmed");
    re_project_overlay(p, 1, &o);
    re_project_audio(p, track, 0, &au);
    CHECK(o.start == i2.start + 3 - 10 && au.start == i2.start + 4 - 10, "ripple all: after a trim: %d, sound %d",
          o.start, au.start);
    re_project_undo(p);
    /* a clip put in at the start: everything moves on */
    re_project_add(p, a, 0);
    re_project_overlay(p, 0, &o);
    int e0 = o.start;
    re_project_overlay(p, 1, &o);
    CHECK(e0 == 2 + i0.length && o.start == i2.start + 3 + i0.length, "ripple all: after an insert: %d, %d", e0,
          o.start);
    re_project_undo(p);
    /* off: nothing moves */
    re_project_set_ripple_all(p, 0);
    re_project_remove(p, 1, 1);
    re_project_overlay(p, 1, &o);
    CHECK(re_project_overlays(p) < 2 || o.start == i2.start + 3, "ripple all off: moved to %d", o.start);
    re_project_undo(p);
    /* no further than the gap: an overlay over the cut stays, the one after it stops at its end */
    re_project_set_ripple_all(p, 1);
    re_project_overlay_remove(p, 0);
    int over = re_project_overlay_add(p, logo, i1.start + L - 3, 6); /* (over the 2nd clip's end) */
    re_project_overlay(p, over, &o);
    int over_end = o.start + o.length;
    int third = re_project_overlay_add(p, logo, i2.start + 20, 5); /* (17 after the one after the cut) */
    re_project_remove(p, 1, 1);
    re_overlay a0, a1, a2;
    re_project_overlay(p, 0, &a0);
    re_project_overlay(p, 1, &a1);
    re_project_overlay(p, 2, &a2);
    CHECK(third >= 0 && a0.start == i1.start + L - 3 && a1.start == over_end && a2.start == a1.start + 17,
          "ripple all: no further than the gap: %d, %d, %d (the first ends at %d)", a0.start, a1.start, a2.start,
          over_end);
    re_project_close(p);
}

/* ---- the meters' levels (meter.c): the piece being heard, by channel;
   mono on both; held and falling at 24 dB a second; nothing playing: the
   floor ---- */
static void meters(void)
{
    re_meter m;
    re_meter_clear(&m);
    int16_t loud[2 * 100], quiet[2 * 100], mono[50];
    for (int i = 0; i < 100; i++) {
        loud[2 * i] = (int16_t) (i == 50 ? 32767 : 100); /* (L at 0 dB) */
        loud[2 * i + 1] = (int16_t) (i == 20 ? -16384 : 0); /* (R at -6 dB) */
        quiet[2 * i] = quiet[2 * i + 1] = (int16_t) (i == 10 ? 1036 : 0); /* (-30 dB) */
    }
    for (int i = 0; i < 50; i++)
        mono[i] = (int16_t) (i == 5 ? 3277 : 0); /* (-20 dB) */
    re_meter_add(&m, loud, 100, 2);  /* frames 0..99 */
    re_meter_add(&m, quiet, 100, 2); /* 100..199 */
    re_meter_add(&m, mono, 50, 1);   /* 200..249 */
    double l, r;
    re_meter_level(&m, 10, 0, &l, &r);
    CHECK(fabs(l) < 0.01 && fabs(r + 6.02) < 0.1, "meters: the first piece: %.2f %.2f", l, r);
    re_meter_level(&m, 150, 0.5, &l, &r); /* (half a second: fallen 12 dB, still above -30) */
    CHECK(fabs(l + 12) < 0.01 && fabs(r + 18.02) < 0.1, "meters: held and falling: %.2f %.2f", l, r);
    re_meter_level(&m, 150, 2, &l, &r); /* (two seconds more: at the quiet piece's) */
    CHECK(fabs(l + 30) < 0.1 && fabs(r + 30) < 0.1, "meters: the quiet piece: %.2f %.2f", l, r);
    re_meter_level(&m, 220, 0, &l, &r);
    CHECK(fabs(l + 20) < 0.1 && fabs(r + 20) < 0.1, "meters: mono on both: %.2f %.2f", l, r);
    re_meter_level(&m, 9999, 10, &l, &r);
    CHECK(l == RE_METER_FLOOR && r == RE_METER_FLOOR, "meters: nothing there: %.2f %.2f", l, r);
}

/* ---- ducking (duck.c): V1 silent, then sound, then silent; the music
   under it brought down 12 dB over the sound with ramps, as keyframes;
   again: the same (keys replaced); one undo; all the tracks at once ---- */
static void ducking(const char *quiet_clip, const char *sound_clip)
{
    re_project *p = re_project_new();
    re_project_add(p, quiet_clip, -1);
    re_project_add(p, sound_clip, -1);
    re_project_add(p, quiet_clip, -1);
    re_item it;
    re_project_item(p, 1, &it);
    int k = -1, i = -1;
    re_project_audio_add(p, "music10.wav", 0, 0, &k, &i);
    float db[3];
    re_project_v1_levels(p, 30, 1, &db[0]);
    re_project_v1_levels(p, it.start + 20, 1, &db[1]);
    re_project_v1_levels(p, it.start + it.length + 20, 1, &db[2]);
    CHECK(db[0] < -80 && db[1] > -30 && db[2] < -80, "ducking: V1's levels %.1f %.1f %.1f", db[0], db[1], db[2]);
    int runs = re_project_duck(p, k, i, RE_DUCK_DB, RE_DUCK_THRESHOLD);
    int before = re_project_vkey_level(p, RE_SOUND_AUDIO, k, i, it.start - 20);
    int during = re_project_vkey_level(p, RE_SOUND_AUDIO, k, i, it.start + it.length / 2);
    int after = re_project_vkey_level(p, RE_SOUND_AUDIO, k, i, it.start + it.length + 20);
    int ramp = re_project_vkey_level(p, RE_SOUND_AUDIO, k, i, it.start - 4); /* (half way down) */
    re_vkey keys[RE_VKEYS];
    int n = re_project_vkeys(p, RE_SOUND_AUDIO, k, i, keys, RE_VKEYS);
    CHECK(runs == 1 && n == 4 && before == 0 && during == -12 && after == 0 && ramp < 0 && ramp > -12,
          "ducking: %d runs, %d keys: before %d, during %d, after %d, ramp %d", runs, n, before, during, after, ramp);
    CHECK(keys[1].frame == it.start && keys[2].frame == it.start + it.length - 1, "ducking: down at %d to %d",
          keys[1].frame, keys[2].frame);
    CHECK(re_project_duck(p, k, i, RE_DUCK_DB, RE_DUCK_THRESHOLD) == 1
              && re_project_vkeys(p, RE_SOUND_AUDIO, k, i, keys, RE_VKEYS) == 4,
          "ducking again: not the same");
    re_project_undo(p); /* (the second made no change: no undo point of its own) */
    CHECK(re_project_vkeys(p, RE_SOUND_AUDIO, k, i, keys, RE_VKEYS) == 0 && re_project_audio_count(p, k) == 1,
          "ducking: not undone in one");
    re_project_audio_add(p, "tone880.wav", it.start + 10, 0, &k, &i); /* (a second track's, under the sound) */
    int all = re_project_duck_all(p, -20, RE_DUCK_THRESHOLD);
    CHECK(all == 2 && re_project_vkey_level(p, RE_SOUND_AUDIO, k, i, 20) == -20, "ducking all: %d sounds, %d dB (%d %d)",
          all, re_project_vkey_level(p, RE_SOUND_AUDIO, k, i, 20), k, i);
    re_project_undo(p);
    CHECK(re_project_vkeys(p, RE_SOUND_AUDIO, k, i, keys, RE_VKEYS) == 0, "ducking all: not undone in one");
    re_project_close(p);
    /* a short pause in the speech (0.4 s) kept down; a long one (1.2 s) let up */
    for (int gap = 10; gap <= 30; gap += 20) {
        p = re_project_new();
        re_project_add(p, sound_clip, -1);
        re_project_remove_range(p, 30, 30 + gap - 1, 0); /* (lifted: a gap) */
        re_project_audio_add(p, "music10.wav", 0, 0, &k, &i);
        runs = re_project_duck(p, k, i, RE_DUCK_DB, RE_DUCK_THRESHOLD);
        CHECK(runs == (gap < 15 ? 1 : 2), "ducking: a pause of %d frames: %d runs", gap, runs);
        re_project_close(p);
    }
}

/* ---- transitions that move (moves.c): push, slide, zoom, dips; reverse;
   kept and read back; saved and opened; back to a dissolve ---- */
static void moving_transitions(const char *ramp, const char *b, const char *out)
{
    re_engine_io io = {show, NULL, clk, NULL, 48000, 2, NULL};
    re_project *p = re_project_new();
    re_project_add(p, b, -1);    /* (the project's size: 320x180) */
    re_project_add(p, ramp, -1); /* (a picture changing across: a move shows) */
    re_project_add(p, b, -1);
    int d = re_project_dissolve(p, 1, 20, 1);
    re_item m;
    re_project_item(p, d, &m);
    int mid = m.start + 10, quarter = m.start + 5;
    re_engine *e = re_engine_open_producer(re_project_profile(p), re_project_producer(p), 1, &io);
    int yb = luma_xy(e, re_project_length(p) - 2, 160, 90);
    re_wipe w = {RE_WIPE_PUSH, 0, 0}, got;
    /* push: the next clip in from the right, the last pushed out to the left */
    CHECK(re_project_set_wipe(p, d, &w) == 1 && !re_project_wipe(p, d, &got) && got.kind == RE_WIPE_PUSH,
          "moves: push set: %d", got.kind);
    re_engine_refresh(e);
    int l = luma_xy(e, mid, 40, 90), r = luma_xy(e, mid, 280, 90);
    re_project_item(p, d, &m);
    CHECK(abs(l - ramp_y(200)) <= 4 && abs(r - yb) <= 4 && !strcmp(m.name, "Push"),
          "moves: push halfway: %d (want %d) %d (%d); %s", l, ramp_y(200), r, yb, m.name);
    int lq = luma_xy(e, quarter, 300, 90), rq = luma_xy(e, quarter, 200, 90);
    CHECK(abs(lq - yb) <= 4 && abs(rq - ramp_y(280)) <= 4, "moves: push a quarter in: %d at the right, %d further in",
          lq, rq);
    w.reverse = 1; /* (from the left) */
    re_project_set_wipe(p, d, &w);
    re_engine_refresh(e);
    l = luma_xy(e, mid, 40, 90), r = luma_xy(e, mid, 280, 90);
    CHECK(abs(l - yb) <= 4 && abs(r - ramp_y(120)) <= 4, "moves: push from the left: %d %d", l, r);
    w.kind = RE_WIPE_PUSH + 1; /* slide in */
    w.reverse = 0;
    re_project_set_wipe(p, d, &w);
    re_engine_refresh(e);
    l = luma_xy(e, quarter, 40, 90), r = luma_xy(e, quarter, 300, 90);
    CHECK(abs(l - ramp_y(40)) <= 4 && abs(r - yb) <= 4, "moves: slide a quarter in: %d %d", l, r);
    w.kind = RE_WIPE_PUSH + 2; /* zoom */
    re_project_set_wipe(p, d, &w);
    re_engine_refresh(e);
    int c = luma_xy(e, mid, 160, 90), k = luma_xy(e, mid, 3, 3);
    CHECK(abs(c - yb) <= 4 && abs(k - ramp_y(3)) <= 4, "moves: zoom halfway: %d in the middle, %d in the corner", c, k);
    w.kind = RE_WIPE_PUSH + 3; /* dip to black */
    re_project_set_wipe(p, d, &w);
    re_engine_refresh(e);
    int dm = luma_xy(e, mid, 160, 90), dq = luma_xy(e, quarter, 160, 90);
    CHECK(dm < 30 && abs(dq - (16 + (ramp_y(160) - 16) / 2)) <= 6,
          "moves: dip to black: %d halfway, %d a quarter (want %d)", dm, dq, 16 + (ramp_y(160) - 16) / 2);
    w.kind = RE_WIPE_PUSH + 4; /* dip to white */
    re_project_set_wipe(p, d, &w);
    re_engine_refresh(e);
    dm = luma_xy(e, mid, 160, 90);
    CHECK(dm > 220, "moves: dip to white: %d halfway", dm);
    re_engine_close(e);
    CHECK(!re_project_save(p, out) && count(out, "reeledit_move") == 1, "moves: saved");
    re_project_close(p);
    p = re_project_open(out, 1);
    CHECK(p && !re_project_wipe(p, d, &got) && got.kind == RE_WIPE_PUSH + 4, "moves: opened: %d", p ? got.kind : -9);
    w.kind = 0;
    re_project_set_wipe(p, d, &w);
    e = re_engine_open_producer(re_project_profile(p), re_project_producer(p), 1, &io);
    re_project_item(p, d, &m);
    l = luma_xy(e, m.start + 10, 40, 90);
    CHECK(!re_project_wipe(p, d, &got) && got.kind == 0 && abs(l - (ramp_y(40) + yb) / 2) <= 5,
          "moves: back to a dissolve: %d, %d", got.kind, l);
    re_engine_close(e);
    re_project_close(p);
}

/* ---- colour keyframes (colour.c, lut.c): keys set, the colour between
   them in the picture; before the first and after the last; split (both
   parts keep them); saved and opened; a dissolve's end; removed; cleared ---- */
/* ---- detach.c: a clip's sound on an audio track */
static void detach(const char *snd, const char *pic, const char *out)
{
    re_project *p = re_project_new();
    re_project_add(p, snd, -1);
    re_project_add(p, snd, -1);
    re_item it;
    re_project_item(p, 0, &it);
    re_project_set_in_out(p, 0, 5, it.out);
    re_project_volume(p, 0, -6);
    re_project_sound_fade(p, 0, 0, 10);
    re_sound_fx fx;
    re_project_sound_fx(p, 0, &fx);
    fx.pan = -50;
    re_project_set_sound_fx(p, 0, &fx);
    re_project_item(p, 0, &it);
    int loud = peak_at(p, 40), len = re_project_length(p);
    int k = -1, i = -1;
    CHECK(re_project_detach_sound(p, 0, &k, &i) == 0 && k == 0 && i == 0, "detach: done: track %d, %d", k, i);
    re_audio a;
    re_item now;
    re_project_item(p, 0, &now);
    re_sound_fx afx;
    CHECK(!re_project_audio(p, 0, 0, &a) && a.start == it.start && a.length == it.length && a.in == 5 && a.volume == -6
              && a.fade_in == 10 && !a.muted && now.muted && re_project_length(p) == len
              && !re_project_audio_sound_fx(p, 0, 0, &afx) && afx.pan == -50,
          "detach: the sound at %d for %d from %d, %d dB, fade %d, pan %d; the clip muted %d", a.start, a.length, a.in,
          a.volume, a.fade_in, afx.pan, now.muted);
    int heard = peak_at(p, 40);
    CHECK(abs(heard - loud) * 10 <= loud, "detach: heard the same: %d (was %d)", heard, loud);
    CHECK(re_project_detach_sound(p, 0, NULL, NULL) == -1, "detach: again (muted)");
    CHECK(re_project_undo(p) && re_project_audio_tracks(p) == 0 && (re_project_item(p, 0, &now), !now.muted),
          "detach: one undo: %d tracks, muted %d", re_project_audio_tracks(p), now.muted);
    re_project_redo(p);
    CHECK(!re_project_save(p, out), "detach: saved");
    re_project_close(p);
    p = re_project_open(out, 1);
    CHECK(p && re_project_audio_count(p, 0) == 1 && abs(peak_at(p, 40) - loud) * 10 <= loud, "detach: opened: %d",
          p ? peak_at(p, 40) : -1);
    re_project_close(p);
    /* not a picture (no sound) */
    p = re_project_new();
    re_project_add(p, pic, -1);
    CHECK(re_project_detach_sound(p, 0, NULL, NULL) == -1 && re_project_audio_tracks(p) == 0, "detach: a picture");
    re_project_close(p);
}

/* ---- slip.c: slip and slide */
static void slips(const char *numbered)
{
    re_engine_io io = {show, NULL, clk, NULL, 48000, 2, NULL};
    re_project *p = re_project_new();
    re_item x, y, z;
    re_project_add(p, numbered, -1); /* (75 frames, frame N's luma 16 + 2N) */
    re_project_split(p, 20);
    re_project_split(p, 40);
    re_project_set_in_out(p, 1, 30, 49);
    CHECK(!strcmp(layout(p), "c20 c20 c35"), "slip: set up: %s", layout(p));
    /* a slip: the middle clip shows 35-54, in the same place */
    CHECK(re_project_slip(p, 1, 5) == 1 && !strcmp(layout(p), "c20 c20 c35"), "slip: by 5: %s", layout(p));
    re_project_item(p, 1, &y);
    CHECK(y.in == 35 && y.out == 54 && y.start == 20, "slip: in %d out %d at %d", y.in, y.out, y.start);
    re_engine *e = re_engine_open_producer(re_project_profile(p), re_project_producer(p), 1, &io);
    CHECK(abs(luma_at(e, 20) - (16 + 2 * 35)) <= 2 && abs(luma_at(e, 40) - (16 + 2 * 40)) <= 2,
          "slip: frame 20 shows %d (%d), 40 %d (%d)", luma_at(e, 20), 16 + 70, luma_at(e, 40), 16 + 80);
    re_engine_close(e);
    /* as far as the file goes */
    CHECK(re_project_slip(p, 1, 1000) == 1 && (re_project_item(p, 1, &y), y.in == 55 && y.out == 74),
          "slip: to the file's end: in %d out %d", y.in, y.out);
    CHECK(re_project_slip(p, 1, 1) == 0, "slip: past the file's end");
    CHECK(re_project_slip(p, 1, -1000) == 1 && (re_project_item(p, 1, &y), y.in == 0 && y.out == 19),
          "slip: to the file's start: in %d out %d", y.in, y.out);
    CHECK(re_project_undo(p) && (re_project_item(p, 1, &y), y.in == 55), "slip: one undo: in %d", y.in);
    re_project_set_in_out(p, 1, 30, 49);
    /* a slide: the middle clip 4 frames on, its neighbours trimmed */
    CHECK(re_project_slide(p, 1, 4) == 1 && !strcmp(layout(p), "c24 c20 c31") && re_project_length(p) == 75,
          "slide: by 4: %s, %d", layout(p), re_project_length(p));
    re_project_item(p, 0, &x);
    re_project_item(p, 1, &y);
    re_project_item(p, 2, &z);
    CHECK(x.out == 23 && y.in == 30 && y.start == 24 && z.in == 44 && z.out == 74,
          "slide: out %d; in %d at %d; in %d out %d", x.out, y.in, y.start, z.in, z.out);
    CHECK(re_project_slide(p, 1, 1000) == 1 && !strcmp(layout(p), "c54 c20 c1"), "slide: right to the end: %s",
          layout(p));
    CHECK(re_project_slide(p, 1, -1000) == 1 && !strcmp(layout(p), "c1 c20 c54"), "slide: left to the start: %s",
          layout(p));
    re_project_item(p, 2, &z);
    CHECK(z.in == 21, "slide: the third's in %d, not 21", z.in);
    CHECK(re_project_slide(p, 0, 3) == 0 && re_project_slide(p, 2, -3) == 0 && re_project_slide(p, 1, 0) == 0,
          "slide: the first or last, or nothing to do");
    CHECK(re_project_undo(p) && !strcmp(layout(p), "c54 c20 c1"), "slide: one undo: %s", layout(p));
    /* a gap before: it's longer or shorter */
    re_project_undo(p);
    re_project_undo(p); /* (to c20 c20 c35, in 30) */
    CHECK(!strcmp(layout(p), "c20 c20 c35"), "slide: undone to %s", layout(p));
    re_project_remove_range(p, 0, 19, 0); /* (the first lifted: a gap) */
    CHECK(!strcmp(layout(p), "g20 c20 c35"), "slide: with a gap: %s", layout(p));
    CHECK(re_project_slide(p, 1, -6) == 1 && !strcmp(layout(p), "g14 c20 c41"), "slide: into the gap: %s",
          layout(p));
    re_project_item(p, 2, &z);
    CHECK(z.in == 34, "slide: into the gap: the third's in %d", z.in);
    /* not next to a dissolve */
    re_project_undo(p);
    re_project_undo(p);
    int m = re_project_dissolve(p, 1, 4, 1);
    CHECK(m == 2 && re_project_slip(p, 1, 2) == 0 && re_project_slide(p, 1, 2) == 0 && re_project_slip(p, 3, 2) == 0
              && re_project_slip(p, 2, 2) == 0,
          "slip and slide: refused by a dissolve (%d): %s", m, layout(p));
    re_project_close(p);
    /* the clip after kept to its file's start */
    p = re_project_new();
    re_project_add(p, numbered, -1);
    re_project_split(p, 20);
    re_project_split(p, 40);
    re_project_set_in_out(p, 2, 2, 36);
    CHECK(re_project_slide(p, 1, -10) == 1 && !strcmp(layout(p), "c18 c20 c37"), "slide: to the next's file start: %s",
          layout(p));
    re_project_close(p);
}

/* ---- fx.c: Blur, Sharpen, Vignette, Mirror and Border */
static void more_effects(const char *ramp_clip, const char *b, const char *out)
{
    /* the sums on a made picture, 64x36 */
    enum { W = 64, H = 36 };
    static uint8_t pic[W * H * 3 / 2];
    int cw = W / 2, chh = H / 2;
#define FILL(fn)                                                                                                          \
    for (int j = 0; j < H; j++)                                                                                           \
        for (int i = 0; i < W; i++)                                                                                       \
            pic[j * W + i] = (uint8_t) (fn);                                                                              \
    memset(pic + W * H, 128, (size_t) cw * chh);                                                                          \
    memset(pic + W * H + cw * chh, 200, (size_t) cw * chh)
    FILL(i < W / 2 ? 30 : 220); /* (a hard edge down the middle) */
    for (int j = 0; j < chh; j++)
        pic[W * H + cw * chh + j * cw + 3] = 100; /* (and a line in V) */
    re_fx_apply(RE_FX_BLUR, pic, W, H, 1.0);
    int edge0 = pic[18 * W + 31], edge1 = pic[18 * W + 32], far0 = pic[18 * W + 2], far1 = pic[18 * W + 61];
    CHECK(edge0 > 40 && edge0 < 125 && edge1 > 125 && edge1 < 210 && far0 == 30 && far1 == 220
              && pic[W * H + cw * chh + 20] == 200 && pic[W * H + cw * chh + 3] > 110,
          "fx: blur softens the edge (%d %d), leaves the flat (%d %d)", edge0, edge1, far0, far1);
    FILL(j < H / 2 ? 30 : 220); /* (and across) */
    re_fx_apply(RE_FX_BLUR, pic, W, H, 1.0);
    int above = pic[15 * W + 10], below = pic[21 * W + 10], e17 = pic[17 * W + 10], e18 = pic[18 * W + 10];
    CHECK(above > 32 && above < 90 && below < 218 && below > 160 && e17 < e18 && e17 > 60 && e18 < 190,
          "fx: blur across: %d %d %d %d", above, e17, e18, below);
    FILL(i < W / 2 ? 100 : 140);
    re_fx_apply(RE_FX_SHARPEN, pic, W, H, 1.0);
    int s0 = pic[18 * W + 31], s1 = pic[18 * W + 32];
    CHECK(s0 < 100 && s1 > 140 && pic[18 * W + 2] == 100 && pic[18 * W + 60] == 140,
          "fx: sharpen pushes the edge apart: %d %d", s0, s1);
    FILL(200);
    re_fx_apply(RE_FX_VIGNETTE, pic, W, H, 1.0);
    int mid = pic[18 * W + 32], corner = pic[0], side = pic[18 * W + 0];
    CHECK(mid == 200 && corner < 16 + (200 - 16) * 0.45 && corner >= 16 && side > corner && side < 200
              && pic[W * H + cw * chh] < 200 && pic[W * H + cw * chh + 9 * cw + 16] == 200,
          "fx: vignette: the middle %d, the side %d, the corner %d", mid, side, corner);
    FILL(i * 3);
    pic[W * H + 0] = 77;
    re_fx_apply(RE_FX_MIRROR, pic, W, H, 1.0);
    CHECK(pic[5 * W + 0] == (W - 1) * 3 && pic[5 * W + W - 1] == 0 && pic[W * H + cw - 1] == 77 && pic[W * H] == 128,
          "fx: mirror: %d .. %d", pic[5 * W], pic[5 * W + W - 1]);
    FILL(60);
    re_fx_apply(RE_FX_BORDER, pic, W, H, 1.0);
    CHECK(pic[0] == 235 && pic[18 * W + 0] == 235 && pic[18 * W + 1] == 235 && pic[18 * W + 2] == 60
              && pic[18 * W + W - 1] == 235 && pic[(H - 1) * W + 30] == 235 && pic[18 * W + 32] == 60
              && pic[W * H + cw * chh] == 128 && pic[W * H + cw * chh + 9 * cw + 16] == 200
              && pic[W * H + cw * chh + 9 * cw + cw - 1] == 128,
          "fx: border: %d %d %d", pic[0], pic[18 * W + 2], pic[18 * W + 32]);
#undef FILL

    /* on a clip: ramp.png (light to the right) after b (which sets 320x180) */
    re_engine_io io = {show, NULL, clk, NULL, 48000, 2, NULL};
    re_project *p = re_project_new();
    re_project_add(p, b, -1);
    re_project_add(p, ramp_clip, -1);
    re_item it;
    re_project_item(p, 1, &it);
    int f = it.start + 5;
    re_engine *e = re_engine_open_producer(re_project_profile(p), re_project_producer(p), 1, &io);
    int left = luma_xy(e, f, 20, 90), right = luma_xy(e, f, 300, 90);
    CHECK(re_project_set_effect(p, 1, 7) == 1, "fx: Mirror set");
    re_engine_refresh(e);
    int ml = luma_xy(e, f, 20, 90), mr = luma_xy(e, f, 300, 90);
    CHECK(abs(ml - right) <= 3 && abs(mr - left) <= 3 && left < right - 100, "fx: a mirrored clip: %d %d (was %d %d)", ml,
          mr, left, right);
    re_project_set_effect(p, 1, 8);
    re_engine_refresh(e);
    int bl = luma_xy(e, f, 1, 90), br = luma_xy(e, f, 318, 90), bm = luma_xy(e, f, 160, 90);
    CHECK(bl >= 230 && br >= 230 && abs(bm - ramp_y(160)) <= 4, "fx: a border: %d %d, the middle %d", bl, br, bm);
    re_project_set_effect(p, 1, 6);
    re_engine_refresh(e);
    int vc = luma_xy(e, f, 2, 2), vm = luma_xy(e, f, 160, 90);
    CHECK(vc < 25 && abs(vm - ramp_y(160)) <= 4, "fx: a vignette: the corner %d, the middle %d", vc, vm);
    re_project_set_effect(p, 1, 4);
    re_project_item(p, 1, &it);
    CHECK(it.effect == 4 && !strcmp(re_effects[4], "Blur"), "fx: Blur: %d", it.effect);
    CHECK(!re_project_save(p, out) && count(out, "reeledit_blur") >= 1, "fx: saved");
    re_engine_close(e);
    re_project_close(p);
    p = re_project_open(out, 1);
    CHECK(p && re_project_effect(p, 1) == 4, "fx: read back: %d", p ? re_project_effect(p, 1) : -1);
    re_project_close(p);
}

static void colour_keys(const char *ramp_clip, const char *b, const char *out)
{
    re_engine_io io = {show, NULL, clk, NULL, 48000, 2, NULL};
    re_project *p = re_project_new();
    re_project_add(p, b, -1); /* (blue, 3 s) */
    re_project_add(p, b, -1);
    (void) ramp_clip;
    re_item it;
    re_project_item(p, 0, &it);
    re_engine *e = re_engine_open_producer(re_project_profile(p), re_project_producer(p), 1, &io);
    int y0 = luma_xy(e, 10, 160, 90);
    re_colour dark, light, c;
    re_colour_none(&dark);
    re_colour_none(&light);
    dark.brightness = -50;
    light.brightness = 50;
    CHECK(re_project_ckey_set(p, 0, 10, &dark) == 1 && re_project_ckey_set(p, 0, 50, &light) == 1
              && re_project_ckey_set(p, 0, 50, &light) == 0,
          "colour keys: set");
    re_ckey k[RE_CKEYS];
    CHECK(re_project_ckeys(p, 0, k, RE_CKEYS) == 2 && k[0].frame == 10 && k[1].c.brightness == 50
              && !re_project_colour(p, 0, &c) && c.brightness == -50,
          "colour keys: read back; flat the first's (%d)", c.brightness);
    re_project_colour_at(p, 0, 30, &c);
    CHECK(c.brightness == 0, "colour keys: half way: %d", c.brightness);
    re_engine_refresh(e);
    int y_dark = luma_xy(e, 5, 160, 90), y_mid = luma_xy(e, 30, 160, 90), y_light = luma_xy(e, 60, 160, 90);
    CHECK(y_dark < y0 - 30 && abs(y_mid - y0) <= 3 && y_light > y0 + 30,
          "colour keys: the picture: %d before, %d half way (as it is: %d), %d after", y_dark, y_mid, y0, y_light);
    /* split: both parts */
    re_project_split(p, 40);
    re_ckey k2[RE_CKEYS];
    int n1 = re_project_ckeys(p, 0, k, RE_CKEYS), n2 = re_project_ckeys(p, 1, k2, RE_CKEYS);
    re_engine_refresh(e);
    int y45 = luma_xy(e, 45, 160, 90);
    CHECK(n1 == 2 && n2 == 2 && k2[1].frame == 10 && y45 > y0 + 5, "colour keys: split: %d, %d (%d); at 45 %d", n1, n2,
          n2 > 1 ? k2[1].frame : -1, y45);
    re_project_undo(p);
    /* a dissolve into the next clip: its end follows the keys */
    int d = re_project_dissolve(p, 0, 10, 0);
    re_engine_refresh(e);
    re_item di;
    re_project_item(p, d, &di);
    CHECK(d > 0, "colour keys: a dissolve");
    re_project_undo(p);
    re_engine_close(e);
    CHECK(!re_project_save(p, out) && count(out, RE_CKEYS_PROPERTY) == 1, "colour keys: saved");
    re_project_close(p);
    p = re_project_open(out, 1);
    CHECK(p && re_project_ckeys(p, 0, k, RE_CKEYS) == 2, "colour keys: opened");
    CHECK(re_project_ckey_remove(p, 0, 10) == 1 && re_project_ckeys(p, 0, k, RE_CKEYS) == 1
              && !re_project_colour(p, 0, &c) && c.brightness == 50,
          "colour keys: removed: flat %d", c.brightness);
    CHECK(re_project_ckeys_clear(p, 0) == 1 && re_project_ckeys(p, 0, k, RE_CKEYS) == 0 && !re_project_colour(p, 0, &c)
              && c.brightness == 50,
          "colour keys: cleared, the colour kept: %d", c.brightness);
    re_project_close(p);
}

/* ---- audio tracks: tones put on them stack (a sound where one plays goes
   on the next track; where there's room, on the first); mixed with V1's;
   muted, a level, faded; moved; removed (the empty last track with it);
   a video's sound alone (its pictures hidden); a picture refused; undo;
   saved and opened */
static void audio_tracks(const char *a, const char *snd, const char *pic, const char *out)
{
    re_engine_io io = {show, NULL, clk, NULL, 48000, 2, NULL};
    re_project *p = re_project_new();
    re_project_add(p, a, -1);
    re_project_add(p, a, -1); /* (150 frames, silent) */
    int k = -1, i = -1;
    CHECK(re_project_audio_add(p, "tone880.wav", 10, 0, &k, &i) == 0 && k == 0 && i == 0
              && re_project_audio_tracks(p) == 1,
          "audio: the first: track %d, %d; %d tracks", k, i, re_project_audio_tracks(p));
    re_audio s;
    re_project_audio(p, 0, 0, &s);
    CHECK(s.start == 10 && s.length == 50 && s.source_length == 50 && !strcmp(s.name, "tone880.wav"),
          "audio: %d for %d of %d, \"%s\"", s.start, s.length, s.source_length, s.name);
    int one = peak_at(p, 20);
    CHECK(one > 1000 && peak_at(p, 5) < 30, "audio: heard: %d at 20, %d before it", one, peak_at(p, 5));
    /* stacked: where it plays, the next track; after it, the first again */
    CHECK(re_project_audio_add(p, "tone1320.wav", 20, 0, &k, &i) == 0 && k == 1 && re_project_audio_tracks(p) == 2,
          "audio: stacked: track %d, %d tracks", k, re_project_audio_tracks(p));
    CHECK(re_project_audio_add(p, "tone880.wav", 70, 0, &k, &i) == 0 && k == 0 && i == 1,
          "audio: after it, on the first: track %d, %d", k, i);
    int both = peak_at(p, 30);
    CHECK(both > one * 3 / 2, "audio: two at once: %d (one %d)", both, one);
    /* muted, a level, a fade */
    CHECK(re_project_audio_mute(p, 1, 0, 1) == 1 && abs(peak_at(p, 30) - one) < one / 10,
          "audio: the second muted: %d (one %d)", peak_at(p, 30), one);
    CHECK(re_project_audio_volume(p, 0, 0, -12) == 1 && peak_at(p, 20) < one / 3 && peak_at(p, 20) > one / 5,
          "audio: -12 dB: %d (%d)", peak_at(p, 20), one);
    CHECK(re_project_audio_fade(p, 0, 0, 0, 10) == 1 && peak_at(p, 10) < 30, "audio: faded in: %d", peak_at(p, 10));
    re_project_audio(p, 0, 0, &s);
    CHECK(s.volume == -12 && s.fade_in == 10, "audio: read back: %d dB, fade %d", s.volume, s.fade_in);
    /* moved, its start trimmed (its in with it) */
    CHECK(re_project_audio_span(p, 1, 0, 100, 50) == 1, "audio: moved");
    re_project_audio(p, 1, 0, &s);
    CHECK(s.start == 100 && s.length == 50, "audio: moved: %d for %d", s.start, s.length);
    CHECK(re_project_audio_span(p, 1, 0, 110, 40) == 1, "audio: start trimmed");
    re_project_audio(p, 1, 0, &s);
    CHECK(s.start == 110 && s.in == 10 && s.length == 40, "audio: trimmed: %d, in %d, %d", s.start, s.in, s.length);
    /* removed: the empty last track goes; undone */
    CHECK(re_project_audio_remove(p, 1, 0) == 1 && re_project_audio_tracks(p) == 1, "audio: removed: %d tracks",
          re_project_audio_tracks(p));
    CHECK(re_project_undo(p) && re_project_audio_tracks(p) == 2 && re_project_audio_count(p, 1) == 1,
          "audio: undone: %d tracks", re_project_audio_tracks(p));
    /* a video's sound: its pictures hidden; a picture refused */
    re_engine *e = re_engine_open_producer(re_project_profile(p), re_project_producer(p), 1, &io);
    int red = luma_at(e, 130);
    CHECK(re_project_audio_add(p, snd, 120, 0, &k, &i) == 0 && peak_at(p, 125) > 1000, "audio: a video's sound: %d",
          peak_at(p, 125));
    re_engine_refresh(e);
    CHECK(abs(luma_at(e, 130) - red) <= 4, "audio: its pictures hidden: luma %d (red %d)", luma_at(e, 130), red);
    re_engine_close(e);
    CHECK(re_project_audio_add(p, pic, 0, 0, &k, &i) == RE_SOUND_NO_SOUND, "audio: a picture not refused");
    /* saved and opened: the tracks, their sounds and mixes */
    int before = peak_at(p, 30);
    CHECK(re_project_save(p, out) == 0, "audio: not saved");
    re_project_close(p);
    p = re_project_open(out, 1);
    CHECK(p && re_project_audio_tracks(p) == 2 && re_project_audio_count(p, 0) == 3 && abs(peak_at(p, 30) - before) < 50,
          "audio: opened: %d tracks, %d on A1, %d at 30 (%d)", p ? re_project_audio_tracks(p) : -1,
          p ? re_project_audio_count(p, 0) : -1, p ? peak_at(p, 30) : -1, before);
    re_project_close(p);
}

/* ---- three-point editing: a source's marked frames inserted (what's
   there split, what follows moving on) and overwritten (what's there
   taken away for its length), past the end, never into a dissolve; the
   clips list: added once, removed, saved and opened */
static void source_editing(const char *a, const char *b, const char *numbered, const char *out)
{
    re_engine_io io = {show, NULL, clk, NULL, 48000, 2, NULL};
    re_project *p = re_project_new();
    re_project_add(p, a, -1);
    re_project_add(p, b, -1);
    re_engine *e = re_engine_open_producer(re_project_profile(p), re_project_producer(p), 1, &io);
    int red = luma_at(e, 50), blue = luma_at(e, 100);
    CHECK(re_project_insert(p, numbered, 10, 19, 30) == 1 && !strcmp(layout(p), "c30 c10 c45 c75")
              && re_project_length(p) == 160,
          "source: inserted: %s, %d", layout(p), re_project_length(p));
    re_engine_close(e);
    e = re_engine_open_producer(re_project_profile(p), re_project_producer(p), 1, &io);
    CHECK(abs(luma_at(e, 30) - (16 + 2 * 10)) <= 3 && abs(luma_at(e, 39) - (16 + 2 * 19)) <= 3
              && abs(luma_at(e, 40) - red) <= 3 && abs(luma_at(e, 29) - red) <= 3,
          "source: inserted frames: %d %d (frames 10, 19), %d %d either side (red %d)", luma_at(e, 30),
          luma_at(e, 39), luma_at(e, 29), luma_at(e, 40), red);
    CHECK(re_project_undo(p) && !strcmp(layout(p), "c75 c75"), "source: insert undone: %s", layout(p));
    CHECK(re_project_overwrite(p, numbered, 0, 9, 70) == 1 && !strcmp(layout(p), "c70 c10 c70")
              && re_project_length(p) == 150,
          "source: overwritten: %s, %d", layout(p), re_project_length(p));
    re_engine_close(e);
    e = re_engine_open_producer(re_project_profile(p), re_project_producer(p), 1, &io);
    CHECK(abs(luma_at(e, 70) - 16) <= 3 && abs(luma_at(e, 79) - (16 + 18)) <= 3 && abs(luma_at(e, 80) - blue) <= 3
              && abs(luma_at(e, 69) - red) <= 3,
          "source: overwritten frames: %d %d, %d after (blue %d), %d before (red %d)", luma_at(e, 70),
          luma_at(e, 79), luma_at(e, 80), blue, luma_at(e, 69), red);
    re_engine_close(e);
    CHECK(re_project_overwrite(p, numbered, 0, 9, 160) == 4 && !strcmp(layout(p), "c70 c10 c70 g10 c10"),
          "source: past the end: %s", layout(p));
    CHECK(re_project_insert(p, numbered, 0, 4, 0) == 0 && re_project_length(p) == 175, "source: at the start: %s",
          layout(p));
    CHECK(re_project_insert(p, numbered, 5, 4, 10) == -1 && re_project_overwrite(p, numbered, 0, 500, 10) == -1,
          "source: in after out, out past the file");
    re_project_close(p);
    p = re_project_new();
    re_project_add(p, a, -1);
    re_project_add(p, b, -1);
    re_project_dissolve(p, 0, 20, 1);
    CHECK(re_project_insert(p, numbered, 0, 9, 70) == -1 && re_project_overwrite(p, numbered, 0, 9, 60) == -1,
          "source: into a dissolve: %s", layout(p));
    /* the clips list */
    re_project_save(p, out);
    CHECK(!re_project_modified(p) && re_project_clip_add(p, a) == 0 && re_project_clip_add(p, b) == 1
              && re_project_clip_add(p, a) == 0 && re_project_clips(p) == 2 && re_project_modified(p),
          "clips: added: %d, modified %d", re_project_clips(p), re_project_modified(p));
    re_project_clip_add(p, numbered);
    CHECK(re_project_clip_remove(p, 1) == 1 && re_project_clips(p) == 2 && !strcmp(re_project_clip(p, 1), numbered),
          "clips: removed: %d", re_project_clips(p));
    CHECK(re_project_save(p, out) == 0, "clips: not saved");
    re_project_close(p);
    p = re_project_open(out, 1);
    CHECK(p && re_project_clips(p) == 2 && !strcmp(re_project_clip(p, 0), a) && !strcmp(re_project_clip(p, 1), numbered),
          "clips: opened: %d", p ? re_project_clips(p) : -1);
    re_project_close(p);
}

/* ---- rolls: a cut moved, the clips either side changed, the length kept -- */
static void rolls(const char *numbered, const char *b)
{
    re_engine_io io = {show, NULL, clk, NULL, 48000, 2, NULL};
    re_project *p = re_project_new();
    re_item x, y;
    re_project_add(p, numbered, -1);
    re_project_split(p, 30);
    re_project_set_in_out(p, 1, 40, 74); /* numbered 0-29, then 40-74 */
    CHECK(!strcmp(layout(p), "c30 c35"), "rolls: set up: %s", layout(p));
    unsigned ch = re_project_changes(p);
    CHECK(re_project_roll(p, 0, 35) == 1 && !strcmp(layout(p), "c35 c30") && re_project_length(p) == 65,
          "rolls: to 35: %s, %d", layout(p), re_project_length(p));
    re_project_item(p, 0, &x);
    re_project_item(p, 1, &y);
    CHECK(x.out == 34 && y.in == 45 && y.start == 35 && re_project_changes(p) > ch, "rolls: out %d, in %d, at %d",
          x.out, y.in, y.start);
    re_engine *e = re_engine_open_producer(re_project_profile(p), re_project_producer(p), 1, &io);
    CHECK(abs(luma_at(e, 35) - (16 + 2 * 45)) <= 2 && abs(luma_at(e, 34) - (16 + 2 * 34)) <= 2,
          "rolls: frames 34, 35 show %d, %d (not %d, %d)", luma_at(e, 34), luma_at(e, 35), 16 + 68, 16 + 90);
    re_engine_close(e);
    /* kept to the files, a frame each side */
    CHECK(re_project_roll(p, 0, 1000) == 1 && !strcmp(layout(p), "c64 c1"), "rolls: right to the end: %s",
          layout(p));
    CHECK(re_project_roll(p, 0, -50) == 1 && !strcmp(layout(p), "c1 c64"), "rolls: left to the start: %s",
          layout(p));
    re_project_item(p, 1, &y);
    CHECK(y.in == 11, "rolls: left to the start: the second's in %d, not 11", y.in);
    CHECK(re_project_roll(p, 0, 1) == 0 && re_project_roll(p, 1, 10) == 0 && re_project_roll(p, -1, 10) == 0,
          "rolls: nothing to do, or no cut");
    /* one undo */
    CHECK(re_project_undo(p) && !strcmp(layout(p), "c64 c1"), "rolls: undone: %s", layout(p));
    /* a drag's many steps: one undo */
    re_project_begin(p);
    re_project_roll(p, 0, 40);
    re_project_roll(p, 0, 50);
    re_project_end(p);
    CHECK(!strcmp(layout(p), "c50 c15") && re_project_undo(p) && !strcmp(layout(p), "c64 c1"),
          "rolls: a drag, undone: %s", layout(p));
    /* into a gap, out of one */
    re_project_add(p, b, -1);
    re_project_remove(p, 1, 0); /* c64 g1 c75 */
    CHECK(!strcmp(layout(p), "c64 g1 c75"), "rolls: a gap: %s", layout(p));
    CHECK(re_project_roll(p, 1, 55) == 0 && !strcmp(layout(p), "c64 g1 c75"),
          "rolls: the gap's end left (the clip after has nothing before it): %s", layout(p));
    CHECK(re_project_roll(p, 0, 60) == 1 && !strcmp(layout(p), "c60 g5 c75"), "rolls: into the gap: %s", layout(p));
    CHECK(re_project_roll(p, 1, 67) == 1 && !strcmp(layout(p), "c60 g7 c73") && (re_project_item(p, 2, &y), y.in == 2),
          "rolls: the gap's end right: %s, in %d", layout(p), y.in);
    CHECK(re_project_roll(p, 1, 60) == 1 && !strcmp(layout(p), "c60 g5 c75"),
          "rolls: the gap's end left, as far as the clip after has frames: %s", layout(p));
    re_project_roll(p, 1, 67);
    CHECK(re_project_roll(p, 0, 70) == 1 && !strcmp(layout(p), "c66 g1 c73"), "rolls: the gap keeps a frame: %s",
          layout(p));
    /* a clip at its file's end: not further */
    re_project_close(p);
    p = re_project_new();
    re_project_add(p, numbered, -1);
    re_project_add(p, b, -1);
    CHECK(re_project_roll(p, 0, 100) == 0 && !strcmp(layout(p), "c75 c75"), "rolls: past the file's end: %s",
          layout(p));
    /* not a dissolve */
    re_project_close(p);
    p = re_project_new();
    re_project_add(p, numbered, -1);
    re_project_split(p, 30);
    int mix = re_project_dissolve(p, 0, 10, 1);
    CHECK(mix == 1 && re_project_roll(p, 0, 25) == 0 && re_project_roll(p, 1, 25) == 0,
          "rolls: a dissolve rolled (%s)", layout(p));
    re_project_close(p);
}

/* ---- copy and paste --------------------------------------------------------- */
static void copy_paste(const char *a, const char *snd, const char *pic)
{
    re_project *p = re_project_new();
    re_item it;
    re_project_add(p, a, -1);
    re_project_add(p, snd, -1);
    re_project_set_in_out(p, 1, 5, 64); /* numbered-snd's 5-64 */
    re_project_fade(p, 1, 0, 10);
    re_project_sound_fade(p, 1, 1, 6);
    re_project_volume(p, 1, -6);
    re_project_mute(p, 1, 1);
    re_copy *c = re_project_copy(p, RE_COPY_CLIP, 0, 1);
    CHECK(c && re_copy_kind(c) == RE_COPY_CLIP && re_copy_length(c) == 60, "copy: a clip: %d",
          c ? re_copy_length(c) : -1);
    CHECK(!re_project_copy(p, RE_COPY_CLIP, 0, 7) && !re_project_copy(p, RE_COPY_OVERLAY, 0, 0)
              && !re_project_copy(p, RE_COPY_SOUND, 0, 0),
          "copy: something that isn't there");
    /* the original deleted: still pasted */
    re_project_remove(p, 1, 1);
    CHECK(!strcmp(layout(p), "c75"), "copy: set up: %s", layout(p));
    CHECK(re_project_paste(p, c, 30, NULL) == 1 && !strcmp(layout(p), "c30 c60 c45"), "paste: a clip at 30: %s",
          layout(p));
    re_project_item(p, 1, &it);
    CHECK(it.in == 5 && it.out == 64 && it.fade_in == 10 && it.sound_fade_in == 10 && it.fade_out == 0
              && it.sound_fade_out == 6 && it.volume == -6 && it.muted,
          "paste: the clip's in %d out %d, fades %d %d %d %d, %d dB", it.in, it.out, it.fade_in, it.sound_fade_in,
          it.fade_out, it.sound_fade_out, it.volume);
    CHECK(re_project_undo(p) && !strcmp(layout(p), "c75"), "paste: one undo: %s", layout(p));
    CHECK(re_project_undo(p) && !strcmp(layout(p), "c75 c60"), "paste: undone, then the delete before it: %s",
          layout(p));
    re_project_redo(p);
    re_project_redo(p);
    CHECK(re_project_paste(p, c, 1000, NULL) == 3 && !strcmp(layout(p), "c30 c60 c45 c60"), "paste: at the end: %s",
          layout(p));
    /* not into a dissolve: nothing done, no undo point */
    int mix = re_project_dissolve(p, 0, 10, 1);
    unsigned ch = re_project_changes(p);
    int len = re_project_length(p);
    re_item m;
    re_project_item(p, mix, &m);
    CHECK(mix >= 0 && re_project_paste(p, c, m.start + 2, NULL) < 0 && re_project_changes(p) == ch
              && re_project_length(p) == len,
          "paste: into a dissolve");
    re_copy_free(c);

    /* overlays: a picture, a title */
    int ov = re_project_overlay_add(p, pic, 0, 25);
    re_project_overlay_set(p, ov, RE_PLACE_TOP_LEFT, 30, 60);
    re_project_overlay_fade(p, ov, 1, 5);
    c = re_project_copy(p, RE_COPY_OVERLAY, 0, ov);
    int at = re_project_paste(p, c, 100, NULL);
    re_overlay o, q;
    CHECK(at == 1 && !re_project_overlay(p, 1, &o) && o.start == 100 && o.length == 25 && o.place == RE_PLACE_TOP_LEFT
              && o.size == 30 && o.opacity == 60 && o.fade_out == 5 && o.fade_in == 0,
          "paste: a picture: %d, at %d, %d long, place %d size %d opacity %d, fades %d %d", at, o.start, o.length,
          o.place, o.size, o.opacity, o.fade_in, o.fade_out);
    re_copy_free(c);
    re_title t, t2;
    re_title_default(&t);
    snprintf(t.text, sizeof(t.text), "Copied");
    int ti = re_project_title_add(p, &t, 40, 20);
    c = re_project_copy(p, RE_COPY_OVERLAY, 0, ti);
    at = re_project_paste(p, c, 150, NULL);
    snprintf(t2.text, sizeof(t2.text), "x");
    CHECK(at >= 0 && !re_project_title(p, at, &t2) && !strcmp(t2.text, "Copied"), "paste: a title: %d", at);
    snprintf(t2.text, sizeof(t2.text), "Changed");
    re_project_title_set(p, at, &t2);
    CHECK(!re_project_title(p, ti, &t) && !strcmp(t.text, "Copied") && !re_project_overlay(p, at, &q)
              && !strcmp(q.name, "Changed"),
          "paste: the copy's title changed the original's: %s", t.text);
    re_copy_free(c);

    /* sounds: stacked, trimmed */
    int k, i;
    re_project_audio_add(p, "tone880.wav", 10, 0, &k, &i);
    re_project_audio_span(p, 0, 0, 15, 45); /* (its start trimmed: in 5) */
    re_project_audio_volume(p, 0, 0, -12);
    re_project_audio_fade(p, 0, 0, 0, 7);
    c = re_project_copy(p, RE_COPY_SOUND, 0, 0);
    int tr = -1;
    at = re_project_paste(p, c, 20, &tr);
    re_audio s1;
    CHECK(at == 0 && tr == 1 && !re_project_audio(p, 1, 0, &s1) && s1.start == 20 && s1.length == 45 && s1.in == 5
              && s1.volume == -12 && s1.fade_in == 7 && !s1.muted,
          "paste: a sound: %d on A%d at %d, %d long, in %d, %d dB, fade %d", at, tr + 1, s1.start, s1.length, s1.in,
          s1.volume, s1.fade_in);
    re_copy_free(c);
    re_project_close(p);
}

/* ---- speeds: timewarp clips -------------------------------------------------- */
static void speeds(const char *numbered, const char *snd, const char *pic, const char *a, const char *out)
{
    re_engine_io io = {show, NULL, clk, NULL, 48000, 2, NULL};
    re_project *p = re_project_new();
    re_item it;
    re_project_add(p, numbered, -1);
    re_project_add(p, a, -1);
    CHECK(re_project_speed(p, 0, 200) == 1 && !strcmp(layout(p), "c38 c75"), "speed: 200%%: %s", layout(p));
    re_project_item(p, 0, &it);
    CHECK(it.speed == 200 && !strcmp(it.name, "numbered.mp4") && re_project_item_file(p, 0)
              && !strcmp(re_project_item_file(p, 0), numbered) && re_item_file_frame(&it, 10) == 20,
          "speed: 200%%: speed %d, name %s, file frame %d", it.speed, it.name, re_item_file_frame(&it, 10));
    re_engine *e = re_engine_open_producer(re_project_profile(p), re_project_producer(p), 1, &io);
    CHECK(abs(luma_at(e, 10) - (16 + 2 * 20)) <= 3, "speed: 200%%: frame 10 shows %d, not file frame 20's %d",
          luma_at(e, 10), 16 + 40);
    re_engine_close(e);
    CHECK(re_project_undo(p) && !strcmp(layout(p), "c75 c75"), "speed: one undo: %s", layout(p));
    re_project_redo(p);
    CHECK(re_project_speed(p, 0, 50) == 1 && !strcmp(layout(p), "c150 c75"), "speed: 50%%: %s", layout(p));
    e = re_engine_open_producer(re_project_profile(p), re_project_producer(p), 1, &io);
    CHECK(abs(luma_at(e, 100) - (16 + 2 * 50)) <= 3, "speed: 50%%: frame 100 shows %d, not file frame 50's %d",
          luma_at(e, 100), 16 + 100);
    re_engine_close(e);
    CHECK(re_project_speed(p, 0, -100) == 1 && !strcmp(layout(p), "c75 c75"), "speed: reversed: %s", layout(p));
    re_project_item(p, 0, &it);
    e = re_engine_open_producer(re_project_profile(p), re_project_producer(p), 1, &io);
    CHECK(it.speed == -100 && re_item_file_frame(&it, 0) == 74 && abs(luma_at(e, 0) - (16 + 2 * 74)) <= 3
              && abs(luma_at(e, 70) - (16 + 2 * 4)) <= 3,
          "speed: reversed: frames 0, 70 show %d, %d", luma_at(e, 0), luma_at(e, 70));
    re_engine_close(e);
    /* a part of the file, kept through speeds */
    CHECK(re_project_speed(p, 0, 100) == 1 && re_project_set_in_out(p, 0, 20, 59) && !strcmp(layout(p), "c40 c75"),
          "speed: trimmed: %s", layout(p));
    re_project_speed(p, 0, -100);
    re_project_item(p, 0, &it);
    e = re_engine_open_producer(re_project_profile(p), re_project_producer(p), 1, &io);
    CHECK(it.length == 40 && re_item_file_frame(&it, it.in) == 59 && abs(luma_at(e, 0) - (16 + 2 * 59)) <= 3
              && abs(luma_at(e, 39) - (16 + 2 * 20)) <= 3,
          "speed: trimmed, reversed: %d long, file frame %d; frames 0, 39 show %d, %d", it.length,
          re_item_file_frame(&it, it.in), luma_at(e, 0), luma_at(e, 39));
    re_engine_close(e);
    re_project_speed(p, 0, 200);
    re_project_speed(p, 0, 100);
    re_project_item(p, 0, &it);
    CHECK(it.in == 20 && it.out == 59 && it.speed == 100, "speed: there and back: in %d out %d, %d%%", it.in, it.out,
          it.speed);
    /* saved, opened */
    re_project_speed(p, 0, 200);
    CHECK(!re_project_save(p, out), "speed: not saved");
    re_project *q = re_project_open(out, 1);
    CHECK(q && !re_project_item(q, 0, &it) && it.speed == 200 && it.length == 20 && it.in == 10,
          "speed: opened: %d%%, %d long, in %d", q ? it.speed : -1, q ? it.length : -1, q ? it.in : -1);
    re_project_close(q);
    /* refused: no change, out of range, beside a dissolve */
    CHECK(re_project_speed(p, 0, 200) == 0 && re_project_speed(p, 0, 0) == 0 && re_project_speed(p, 0, 5) == 0
              && re_project_speed(p, 0, 3000) == 0 && re_project_speed(p, 9, 200) == 0,
          "speed: a change that isn't one");
    int mix = re_project_dissolve(p, 0, 5, 1);
    CHECK(mix == 1 && re_project_speed(p, 0, 100) == 0 && re_project_speed(p, 2, 50) == 0, "speed: beside a dissolve");
    re_project_close(p);
    /* its sound's level and fades kept; a picture refused */
    p = re_project_new();
    re_project_add(p, snd, -1);
    re_project_volume(p, 0, -6);
    re_project_fade(p, 0, 0, 10);
    char q2[300];
    snprintf(q2, sizeof(q2), "qimage:%s", pic);
    re_project_add(p, q2, -1);
    CHECK(re_project_speed(p, 0, 200) == 1 && !re_project_item(p, 0, &it) && it.volume == -6 && it.fade_in == 10
              && it.sound,
          "speed: the sound's level %d, fade %d", it.volume, it.fade_in);
    CHECK(peak_48k(p, 20) > 1000, "speed: 200%%: the sound at 48 kHz: %d", peak_48k(p, 20));
    re_project_speed(p, 0, -50);
    CHECK(peak_48k(p, 40) > 1000, "speed: -50%%: the sound at 48 kHz: %d", peak_48k(p, 40));
    re_project_save(p, out);
    re_project *q3 = re_project_open(out, 1);
    CHECK(q3 && peak_48k(q3, 40) > 1000, "speed: opened: the sound at 48 kHz: %d", q3 ? peak_48k(q3, 40) : -2);
    re_project_close(q3);
    re_project_undo(p);
    CHECK(peak_48k(p, 20) > 1000, "speed: undone: the sound at 48 kHz: %d", peak_48k(p, 20));
    CHECK(re_project_speed(p, 1, 200) == 0, "speed: a picture sped up");
    re_project_close(p);
}

/* ---- render previews: the costly stretches, their signatures, a stretch
   exported, a playlist playing the files made ------------------------------ */
static void render_previews(const char *a, const char *b, const char *numbered, const char *pic, const char *out)
{
    re_engine_io io = {show, NULL, clk, NULL, 48000, 2, NULL};
    re_project *p = re_project_new();
    re_stretch s[8];
    re_project_add(p, numbered, -1);
    re_project_add(p, b, -1);
    re_project_add(p, numbered, -1); /* 0-74 numbered, 75-149 blue, 150-224 numbered */
    CHECK(re_render_stretches(p, s, 8) == 0, "render: costly stretches with no effects");
    re_project_speed(p, 1, 200);
    CHECK(re_render_stretches(p, s, 8) == 1 && s[0].start == 75 && s[0].length == 38, "render: a clip at 200%%: %d+%d",
          s[0].start, s[0].length);
    re_project_speed(p, 1, 100);
    re_project_fade(p, 0, 0, 10);
    int ov = re_project_overlay_add(p, pic, 150, 25);
    int n = re_render_stretches(p, s, 8);
    CHECK(ov >= 0 && n == 2 && s[0].start == 0 && s[0].length == 10 && s[1].start == 150 && s[1].length == 25,
          "render: stretches: %d: %d+%d, %d+%d", n, s[0].start, s[0].length, s[1].start, s[1].length);
    /* near: one */
    re_project_overlay_add(p, pic, 30, 10);
    n = re_render_stretches(p, s, 8);
    CHECK(n == 2 && s[0].start == 0 && s[0].length == 40, "render: near ones joined: %d, %d+%d", n, s[0].start,
          s[0].length);
    uint64_t sig = s[1].sig;
    CHECK(sig == re_render_signature(p, 150, 25) && sig != s[0].sig, "render: signatures");
    /* an edit elsewhere: the same; in it: another; moved along: the same */
    re_project_fade(p, 0, 1, 5);
    CHECK(re_render_signature(p, 150, 25) == sig, "render: an edit elsewhere changed the signature");
    re_project_overlay_set(p, re_project_overlay_at(p, 160), -1, -1, 50);
    uint64_t sig50 = re_render_signature(p, 150, 25);
    CHECK(sig50 != sig, "render: the overlay's opacity didn't change the signature");
    re_project_overlay_set(p, re_project_overlay_at(p, 160), -1, -1, 100);
    CHECK(re_render_signature(p, 150, 25) == sig, "render: back as it was: another signature");
    re_project_set_in_out(p, 2, 1, 74);
    CHECK(re_render_signature(p, 150, 25) != sig, "render: the clip's in didn't change the signature");
    re_project_set_in_out(p, 2, 0, 74);
    sig = re_render_signature(p, 150, 25);

    /* a stretch exported: its frames only */
    CHECK(!re_project_save(p, out), "render: not saved");
    re_export_settings es = {90, RE_EXPORT_NORMAL, 0, "mpeg4", 1, 150, 174};
    char err[200];
    int r = re_export(out, "render-test.mp4", &es, NULL, NULL, NULL, err, sizeof(err));
    re_project *made = r == 0 ? re_project_open("render-test.mp4", 0) : NULL;
    CHECK(r == 0 && made && re_project_length(made) == 25, "render: exported %d (%s), %d frames", r, err,
          made ? re_project_length(made) : -1);
    if (made)
        re_project_close(made);
    es.in = 200;
    es.out = 300;
    CHECK(re_export(out, "render-test2.mp4", &es, NULL, NULL, NULL, err, sizeof(err)) < 0, "render: past the end");

    /* the files played in place of their stretches: b.mp4 (blue) "made" of the second */
    re_previews *v = re_previews_new();
    int got = -1;
    CHECK(re_previews_producer(v, p, &got) == NULL && got == 0, "render: a playlist with nothing rendered");
    char copy[300];
    snprintf(copy, sizeof(copy), "render-copy.mp4");
    FILE *in = fopen(b, "rb"), *o = fopen(copy, "wb");
    char buf[8192];
    size_t k;
    while (in && o && (k = fread(buf, 1, sizeof(buf), in)) > 0)
        fwrite(buf, 1, k, o);
    if (in) fclose(in);
    if (o) fclose(o);
    CHECK(!re_previews_add(v, sig, 25, copy) && re_previews_find(v, sig, 25) && !re_previews_find(v, sig, 24)
              && re_previews_count(v) == 1,
          "render: a file kept");
    mlt_producer pl = re_previews_producer(v, p, &got);
    CHECK(pl && got == 25 && mlt_producer_get_length(pl) == re_project_length(p), "render: the playlist: %d frames, %d",
          got, pl ? mlt_producer_get_length(pl) : -1);
    re_engine *e = re_engine_open_producer(re_project_profile(p), re_project_producer(p), 1, &io);
    int live = luma_at(e, 160);
    re_engine_set_producer(e, pl);
    int red = luma_at(e, 160), before = luma_at(e, 100), after = luma_at(e, 200);
    CHECK(abs(red - 41) <= 3 && abs(live - red) > 20 && abs(before - luma_at(e, 100)) <= 1
              && abs(after - (16 + 2 * 50)) <= 3,
          "render: played: %d at 160 (live %d), %d at 100, %d at 200", red, live, before, after);
    re_engine_set_producer(e, re_project_producer(p));
    CHECK(abs(luma_at(e, 160) - live) <= 2, "render: back to the project: %d (%d)", luma_at(e, 160), live);
    re_engine_close(e);
    mlt_producer_close(pl);
    /* the stretch changed: its file not played */
    re_project_overlay_set(p, re_project_overlay_at(p, 160), -1, -1, 50);
    CHECK(re_previews_producer(v, p, &got) == NULL, "render: a changed stretch played from its old file");
    /* a stretch of V1's moved along (V2's stay where they are): played still */
    re_project_overlay_remove(p, re_project_overlay_at(p, 160));
    re_project_fade(p, 2, 0, 10);
    n = re_render_stretches(p, s, 8);
    CHECK(n == 2 && s[1].start == 150 && s[1].length == 10, "render: a fade: %d, %d+%d", n, s[1].start, s[1].length);
    re_previews_add(v, s[1].sig, 10, copy);
    re_project_insert(p, numbered, 0, 49, 75); /* (50 frames in before it, outside it) */
    n = re_render_stretches(p, s, 8);
    pl = re_previews_producer(v, p, &got);
    CHECK(n == 2 && s[1].start == 200 && pl && got == 10, "render: moved along: at %d, %d from files", s[1].start, got);
    if (pl)
        mlt_producer_close(pl);
    re_previews_free(v);
    FILE *gone = fopen(copy, "rb");
    CHECK(!gone, "render: the file kept after the list was freed");
    if (gone)
        fclose(gone);
    re_project_close(p);
}

/* ---- proxies: which files want one, one made, the project swapped to
   it and back, saved with the file's name, leftovers wiped -------------------- */
/* ---- Latin-1 names and text (RISC OS's): UTF-8 in the XML, read back
   (patches/mlt 0021; an export failed: a clip's name had hard spaces) ---- */
extern void mlt_xml_set_latin1(int on);
static int utf8_valid(const char *s)
{
    const unsigned char *u = (const unsigned char *) s;
    while (*u) {
        if (*u < 0x80) { u++; continue; }
        if ((*u & 0xE0) == 0xC0 && (u[1] & 0xC0) == 0x80) { u += 2; continue; }
        return 0;
    }
    return 1;
}
static char *slurp(const char *file)
{
    FILE *f = fopen(file, "rb");
    if (!f)
        return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    rewind(f);
    char *x = malloc((size_t) n + 1);
    if (x && fread(x, 1, (size_t) n, f) != (size_t) n) {
        free(x);
        x = NULL;
    }
    if (x)
        x[n] = 0;
    fclose(f);
    return x;
}
static void latin1(const char *a, const char *out)
{
    char name[300], cmd[700], err[200];
    snprintf(name, sizeof(name), "The\xA0" "Clip\xA0\xA3" ".mp4"); /* (hard spaces, a pound: as RISC OS names them) */
    snprintf(cmd, sizeof(cmd), "cp '%s' '%s'", a, name);
    CHECK(system(cmd) == 0, "latin1: no copy of %s", a);
    char whole[PATH_MAX + 300]; /* (as the project names it: from the root) */
    if (!getcwd(whole, PATH_MAX))
        return;
    strcat(whole, "/");
    strcat(whole, name);
    mlt_xml_set_latin1(1);
    re_project *p = re_project_new();
    re_project_add(p, name, -1);
    re_title t;
    memset(&t, 0, sizeof(t));
    snprintf(t.text, sizeof(t.text), "Caf\xE9\n\xA3" "5");
    snprintf(t.font, sizeof(t.font), "Homerton.Bold");
    t.size = 10;
    t.colour = 0xFFFFFF;
    re_project_title_add(p, &t, 2, 10);
    CHECK(re_project_save(p, "latin1.mlt") == 0, "latin1: not saved");
    char *x = slurp("latin1.mlt");
    CHECK(x && utf8_valid(x) && strstr(x, "The\xC2\xA0" "Clip\xC2\xA0\xC2\xA3" ".mp4") && strstr(x, "Caf\xC3\xA9"),
          "latin1: the file isn't UTF-8, or the names not in it");
    free(x);
    /* (undo: a snapshot of it, made again) */
    re_project_split(p, 5);
    CHECK(re_project_undo(p) == 1 && re_project_item_file(p, 0) && !strcmp(re_project_item_file(p, 0), whole),
          "latin1: undone, the clip's file \"%s\"", re_project_item_file(p, 0) ? re_project_item_file(p, 0) : "-");
    /* (a proxy for it: swapped in the XML and back) */
    char whole_a[PATH_MAX];
    if (!realpath(a, whole_a))
        snprintf(whole_a, sizeof(whole_a), "%s", a);
    re_project_set_proxy(p, re_project_item_file(p, 0), whole_a);
    re_project_use_proxies(p, 1);
    re_project_apply_proxies(p);
    CHECK(re_project_item_file(p, 0) && !strcmp(re_project_item_file(p, 0), whole_a), "latin1: the proxy not swapped in (%s)",
          re_project_item_file(p, 0) ? re_project_item_file(p, 0) : "-");
    re_project_use_proxies(p, 0);
    re_project_apply_proxies(p);
    CHECK(re_project_item_file(p, 0) && !strcmp(re_project_item_file(p, 0), whole), "latin1: the proxy not swapped out");
    re_project_close(p);
    p = re_project_open("latin1.mlt", 1);
    re_title back;
    memset(&back, 0, sizeof(back));
    CHECK(p && re_project_length(p) > 0 && !strcmp(re_project_item_file(p, 0), whole), "latin1: read back: %s",
          p ? re_project_item_file(p, 0) : "-");
    int tr = p ? re_project_title(p, 0, &back) : -9;
    CHECK(tr == 0 && !strcmp(back.text, t.text), "latin1: the title read back: %d \"%s\"", tr, back.text);
    re_project_close(p);
    /* (a file written before, its Latin-1 left as it was: read as Latin-1) */
    mlt_xml_set_latin1(0);
    p = re_project_new();
    re_project_add(p, name, -1);
    re_project_save(p, "latin1-old.mlt");
    re_project_close(p);
    x = slurp("latin1-old.mlt");
    CHECK(x && !utf8_valid(x), "latin1: the old kind of file not made");
    free(x);
    mlt_xml_set_latin1(1);
    p = re_project_open("latin1-old.mlt", 1);
    CHECK(p && re_project_length(p) > 0 && !strcmp(re_project_item_file(p, 0), whole),
          "latin1: an old file not read: %s", p ? re_project_item_file(p, 0) : "-");
    re_project_close(p);
    re_export_settings es = {90, RE_EXPORT_NORMAL, 0, "mpeg4"};
    CHECK(re_export("latin1-old.mlt", out, &es, NULL, NULL, NULL, err, sizeof(err)) == 0, "latin1: export: %s", err);
    mlt_xml_set_latin1(0);
    remove("latin1.mlt");
    remove("latin1-old.mlt");
    remove(name);
}

/* ---- an encoder failing: the try stopped at once (the VideoCore's
   encoder, out of memory, failed for every frame of a 9979-frame export,
   which went on to the end) ---- */
static int fail_send_after = -1, sends, stall_at = -1, stalls_left, stalling, video_tries;
int __real_avcodec_send_frame(AVCodecContext *c, const AVFrame *f);
int __wrap_avcodec_send_frame(AVCodecContext *c, const AVFrame *f)
{
    /* (as the VideoCore's encoder stopping part way: its message, then errors) */
    if (stall_at >= 0 && f && c->codec_type == AVMEDIA_TYPE_VIDEO) {
        if (c->frame_number == 0) /* (a try's first frame) */
            sends = 0, stalling = stalls_left > 0 ? stalls_left-- : 0, video_tries++;
        if (stalling && sends++ >= stall_at) {
            if (sends == stall_at + 1)
                av_log(NULL, AV_LOG_ERROR, "[h264_encvchiq @ %p] No packet from the VideoCore in 5 s\n", (void *) c);
            if (sends & 1)
                return AVERROR_EXTERNAL;
        }
    }
    /* (every other frame from then on: MLT's own stop, after three errors in a row, never comes, as on the Pi) */
    if (fail_send_after >= 0 && f && sends++ >= fail_send_after && (sends & 1))
        return AVERROR(EINVAL);
    return __real_avcodec_send_frame(c, f);
}
/* (the decoders asked for: the VideoCore's put out of use after a stall) */
static char prefer_spec[64];
void __real_mlt_avformat_prefer_limit(const char *spec);
void __wrap_mlt_avformat_prefer_limit(const char *spec)
{
    snprintf(prefer_spec, sizeof(prefer_spec), "%s", spec ? spec : "(none)");
    __real_mlt_avformat_prefer_limit(spec);
}
/* (UnixLib's call, as with MWC: who asked, and how many threads the encoder had then) */
static int mwc_on, mwc_off, mwc_now;
static int mwc_attrs;
int pthread_attr_setmwc_np(pthread_attr_t *attr, int on)
{
    (void) attr;
    mwc_attrs += on == 1;
    return 0;
}
/* (MWC level 16's priorities, as UnixLib gives them: -16 .. 15 once a worker's made; 0 .. 0 here at first, as
   without MWC; the other policies as glibc's) */
static int prio_max, prio_set, prio_value;
int sched_get_priority_max(int policy)
{
    return policy == SCHED_OTHER ? prio_max : 99;
}
int pthread_setschedparam(pthread_t t, int policy, const struct sched_param *sp)
{
    (void) t;
    prio_set++;
    prio_value = policy == SCHED_OTHER ? sp->sched_priority : -99;
    return prio_max >= sp->sched_priority ? 0 : 22;
}
int pthread_mwc_default_np(int on)
{
    if (on)
        mwc_on++;
    else
        mwc_off++;
    mwc_now = on;
    return 0;
}
/* (an export, with what it says on stdout) */
static int export_said(const char *project, const char *out, const re_export_settings *es, char *err, int errsize,
                       char *text, int textsize)
{
    fflush(stdout);
    int saved = dup(1);
    FILE *said = tmpfile();
    dup2(fileno(said), 1);
    int r = re_export(project, out, es, NULL, NULL, NULL, err, errsize);
    fflush(stdout);
    dup2(saved, 1);
    close(saved);
    rewind(said);
    text[fread(text, 1, textsize - 1, said)] = 0;
    fclose(said);
    return r;
}
static int shown_frames;
static void count_shown(void *ctx, int done, int total)
{
    (void) ctx;
    (void) total;
    shown_frames = done;
}
static void encoder_fails(const char *a, const char *out)
{
    /* the lines that mean it, and not a decoder's */
    CHECK(!re_export_watch("[h264_reelhw @ 0x6e8] Output enable: ENOMEM")
              && !re_export_watch("[swscaler @ 0x6e9] No accelerated colorspace conversion found")
              && re_export_watch("[h264_encvchiq @ 0x831a2480] Input enable: ENOSPC"),
          "encoder: the lines watched for");
    re_project *p = re_project_new();
    re_project_add(p, a, -1);
    re_project_add(p, a, -1);
    int len = re_project_length(p);
    re_project_save(p, "enc-fail.mlt");
    re_project_close(p);
    re_export_settings es = {90, RE_EXPORT_NORMAL, 0, "mpeg4"};
    char err[200];
    re_export_watch_messages();
    fail_send_after = 3;
    sends = 0;
    shown_frames = 0;
    int r = re_export("enc-fail.mlt", out, &es, count_shown, NULL, NULL, err, sizeof(err));
    fail_send_after = -1;
    re_engine_messages(NULL);
    re_engine_messages_most(MLT_LOG_INFO, AV_LOG_VERBOSE);
    FILE *left = fopen(out, "rb");
    CHECK(r < 0 && strstr(err, "the video encoder mpeg4 failed") && shown_frames < 20 && !left,
          "encoder: failing from frame 3 of %d: %d, \"%s\", stopped after %d frames, file left %d", len, r, err,
          shown_frames, left != NULL);
    if (left)
        fclose(left);
    /* (and the next try is a fresh one: it works) */
    CHECK(re_export("enc-fail.mlt", out, &es, NULL, NULL, NULL, err, sizeof(err)) == 0, "encoder: afterwards: %s", err);
    /* the VideoCore's encoder stopping part way: not tried again (the next one stops too until the
       Pi is restarted), and said (RE_EXPORT_STALLED, for the editor), on stdout */
    re_export_watch_messages();
    stall_at = 2, stalls_left = 2, sends = 0, video_tries = 0;
    char text[4096] = "";
    r = export_said("enc-fail.mlt", out, &es, err, sizeof(err), text, sizeof(text));
    stall_at = -1;
    re_engine_messages(NULL);
    re_engine_messages_most(MLT_LOG_INFO, AV_LOG_VERBOSE);
    CHECK(r < 0 && strstr(err, "No packet from the VideoCore") && video_tries == 1 && stalls_left == 1
              && strstr(text, RE_EXPORT_STALLED ": restart the Pi"),
          "encoder: a stall: %d, \"%s\", %d tries, said \"%.200s\"", r, err, video_tries, text);
    /* with another encoder to try after it: that one decodes on the ARM, the VideoCore's decoders put out of use
       (they went quiet with its encoder on the Pi), from the project opened again */
    re_export_settings two = es;
    two.vcodec = "mpeg4,mpeg4";
    re_export_watch_messages();
    stall_at = 2, stalls_left = 1, sends = 0, video_tries = 0, prefer_spec[0] = 0;
    r = export_said("enc-fail.mlt", out, &two, err, sizeof(err), text, sizeof(text));
    stall_at = -1;
    re_engine_messages(NULL);
    re_engine_messages_most(MLT_LOG_INFO, AV_LOG_VERBOSE);
    CHECK(r == 0 && video_tries == 2 && !strcmp(prefer_spec, "h264_reelhw=0,hevc_hwdec=0")
              && strstr(text, "decoding on the ARM") && strstr(re_export_report(), "encoder mpeg4, "),
          "encoder: a stall, then the next: %d (%s), %d tries, decoders \"%s\", said \"%.300s\"", r, err,
          video_tries, prefer_spec, text);
    mlt_avformat_prefer_limit(NULL);
    /* MWC (mwc.c, mwcwrap.c): a software video encoder's threads on its cores, only while it opens, as many as
       there are cores; nothing without MWC or with ReelEdit$MWC 0; decoders never */
    long cores = 3; /* (MWC$Cores; sysconf without it, below) */
    setenv("MWC$Level", "15", 1);
    setenv("MWC$Cores", "3", 1);
    re_mwc_children(0); /* (the editor's: encoders only; re_export_main, run above, set it) */
    mwc_on = mwc_off = mwc_now = 0;
    r = export_said("enc-fail.mlt", out, &es, err, sizeof(err), text, sizeof(text));
    const char *named;
    int threads = re_mwc_encoder_threads(&named);
    char want[80];
    snprintf(want, sizeof(want), "the encoder mpeg4 ran %ld threads on MWC's cores", cores > 8 ? 8 : cores);
    CHECK(cores < 2 || (r == 0 && mwc_on == 1 && mwc_off == 1 && !mwc_now && threads == (cores > 8 ? 8 : cores)
                        && !strcmp(named, "mpeg4") && strstr(text, want)),
          "mwc: %d (%s), asked %d, back %d, %d threads for \"%s\", said \"%.300s\"", r, err, mwc_on, mwc_off, threads,
          named, text);
    /* in a child (an export, render or proxy): the software decoders too, with frame threads; never the
       hardware's (by name, as hevc_hwdec, h264_reelhw and h264_vchiq aren't on Linux) */
    re_mwc_children(1);
    mwc_on = mwc_off = mwc_now = 0;
    r = export_said("enc-fail.mlt", out, &es, err, sizeof(err), text, sizeof(text));
    int decoded = re_mwc_decoders();
    AVCodec fake = {.name = "h264_reelhw", .type = AVMEDIA_TYPE_VIDEO, .capabilities = AV_CODEC_CAP_FRAME_THREADS};
    int hw = re_mwc_threads_for(&fake);
    fake.name = "hevc_hwdec";
    hw += re_mwc_threads_for(&fake);
    fake.name = "h264_vchiq";
    hw += re_mwc_threads_for(&fake);
    re_mwc_children(0);
    CHECK(r == 0 && decoded > 0 && mwc_on == decoded + 1 && mwc_off == mwc_on && !mwc_now && !hw
              && strstr(text, "software decoders ran their threads on MWC's cores"),
          "mwc: a child's decoders: %d (%s), %d decoders, asked %d, back %d, hardware %d, said \"%.300s\"", r, err,
          decoded, mwc_on, mwc_off, hw, text);
    /* MLT's slices (mwc.c's re_mwc_slices): MWC$Cores - 1 workers, made with one attribute asking for another core; ended */
    mwc_attrs = 0;
    int made = re_mwc_slices(), again = re_mwc_slices(), slices_then = mlt_slices_count_normal();
    re_mwc_slices_end();
    int prio = -1, was_named = re_mwc_slices_named(&prio), set_then = prio_set;
    CHECK(made == 2 && again == 2 && mwc_attrs == 1 && slices_then == 3 && mlt_slices_count_normal() == 1,
          "mwc: MLT's slices: %d workers (again %d), %d on other cores, %d slices, %d after", made, again, mwc_attrs,
          slices_then, mlt_slices_count_normal());
    /* named for !Cores (glibc names threads too); no priority asked with a range of 0 .. 0 (no MWC level 16) */
    CHECK(was_named == 2 && prio == 0 && set_then == 0, "mwc: the slices named %d, raised %d, asked %d", was_named, prio,
          set_then);
    /* with level 16's range: each worker raised to RE_MWC_SLICE_PRIORITY; not with ReelEdit$MWCPriority 0 */
    prio_max = 15;
    made = re_mwc_slices();
    was_named = re_mwc_slices_named(&prio);
    re_mwc_slices_end();
    int raised_to = prio_value, asked = prio_set;
    setenv("ReelEdit$MWCPriority", "0", 1);
    prio_set = 0;
    re_mwc_slices();
    int off_named = re_mwc_slices_named(&set_then), off_asked = prio_set;
    re_mwc_slices_end();
    unsetenv("ReelEdit$MWCPriority");
    prio_max = 0;
    CHECK(made == 2 && was_named == 2 && prio == 2 && asked == 2 && raised_to == RE_MWC_SLICE_PRIORITY && off_named == 2
              && set_then == 0 && off_asked == 0,
          "mwc: the slices' priority: %d made, %d named, %d raised (asked %d) to %d; with ReelEdit$MWCPriority 0: %d "
          "named, %d raised, %d asked",
          made, was_named, prio, asked, raised_to, off_named, set_then, off_asked);
    /* without MWC$Cores (an older MWC): sysconf, asked with MWC on, as UnixLib counts the workers only then */
    unsetenv("MWC$Cores");
    long host = sysconf(_SC_NPROCESSORS_ONLN);
    mwc_on = mwc_off = mwc_now = 0;
    r = export_said("enc-fail.mlt", out, &es, err, sizeof(err), text, sizeof(text));
    threads = re_mwc_encoder_threads(NULL);
    CHECK(host < 2 || (r == 0 && threads == (host > 8 ? 8 : host) && mwc_on == 2 && mwc_off == 2 && !mwc_now),
          "mwc: without MWC$Cores: %d, %d threads (sysconf %ld), asked %d, back %d", r, threads, host, mwc_on, mwc_off);
    setenv("ReelEdit$MWC", "0", 1);
    mwc_on = mwc_off = 0;
    r = export_said("enc-fail.mlt", out, &es, err, sizeof(err), text, sizeof(text));
    CHECK(r == 0 && !mwc_on && !mwc_off && !re_mwc_encoder_threads(NULL) && !strstr(text, "MWC"),
          "mwc: ReelEdit$MWC 0: %d, asked %d, said \"%.200s\"", r, mwc_on, text);
    unsetenv("ReelEdit$MWC");
    unsetenv("MWC$Level");
    r = export_said("enc-fail.mlt", out, &es, err, sizeof(err), text, sizeof(text));
    CHECK(r == 0 && !mwc_on && !re_mwc_encoder_threads(NULL), "mwc: without MWC: %d, asked %d", r, mwc_on);
    remove("enc-fail.mlt");
}

/* ---- a Matroska file with no index (Cues): far seeks don't read through
   it (patches/mlt 0023; Reel froze minutes seeking such a film on a NAS),
   and give the same pictures as the indexed one, forwards and back ---- */
static long bytes_read_now(void)
{
    FILE *f = fopen("/proc/self/io", "r");
    char k[64];
    long v, r = -1;
    while (f && fscanf(f, "%63s %ld", k, &v) == 2)
        if (!strcmp(k, "rchar:"))
            r = v;
    if (f)
        fclose(f);
    return r;
}
static void mkv_no_cues(const char *nocues, long allowed)
{
    re_engine_io io = {show, NULL, clk, NULL, 48000, 2, NULL};
    re_project *pc = re_project_open("long-cues.mkv", 0), *pn = re_project_open(nocues, 0);
    CHECK(pc && pn, "mkv: the films not opened");
    if (!pc || !pn)
        return;
    re_engine *ec = re_engine_open_producer(re_project_profile(pc), re_project_producer(pc), 1, &io);
    re_engine *en = re_engine_open_producer(re_project_profile(pn), re_project_producer(pn), 1, &io);
    FILE *f = fopen(nocues, "rb");
    long size = 0;
    if (f) {
        fseek(f, 0, SEEK_END);
        size = ftell(f);
        fclose(f);
    }
    int len = re_engine_length(en);
    CHECK(len == re_engine_length(ec) && len > 14000, "mkv: lengths %d and %d", len, re_engine_length(ec));
    static uint8_t want[320 * 180];
    const int pct[] = {56, 90, 30, 75, 97};
    for (int i = 0; i < 5; i++) {
        int frame = len * pct[i] / 100 + 7;
        luma_at(ec, frame);
        int ok_c = shown_pos == frame;
        memcpy(want, shown_luma, sizeof(want));
        long r0 = bytes_read_now();
        luma_at(en, frame);
        long read = bytes_read_now() - r0;
        CHECK(ok_c && shown_pos == frame && !memcmp(want, shown_luma, sizeof(want)),
              "mkv: %s, frame %d (%d%%): shown %d, the same picture %d", nocues, frame, pct[i], shown_pos,
              !memcmp(want, shown_luma, sizeof(want)));
        CHECK(read >= 0 && read < (allowed ? allowed : size / 20), "mkv: %s, the seek to %d%% read %ld of %ld bytes", nocues,
              pct[i], read, size);
    }
    re_engine_close(ec);
    re_engine_close(en);
    re_project_close(pc);
    re_project_close(pn);
}

static void proxies(const char *numbered_rel, const char *big_rel, const char *m2v, const char *pic, const char *out)
{
    char numbered[PATH_MAX], big[PATH_MAX]; /* (as the desktop names them: whole) */
    if (!realpath(numbered_rel, numbered) || !realpath(big_rel, big))
        return;
    re_engine_io io = {show, NULL, clk, NULL, 48000, 2, NULL};
    CHECK(!re_proxy_wanted(numbered) && re_proxy_wanted(big) && !re_proxy_wanted(m2v) && re_proxy_wanted("four3-709.mp4") == 0
              && !re_proxy_wanted(pic)
              && !re_proxy_wanted("tone880.wav") && !re_proxy_wanted("no-such-file.mp4"),
          "proxy: wanted: numbered %d, big %d, m2v %d, a picture %d, sound %d", re_proxy_wanted(numbered),
          re_proxy_wanted(big), re_proxy_wanted(m2v), re_proxy_wanted(pic), re_proxy_wanted("tone880.wav"));
    mkdir("proxy-test", 0777);
    char err[200];
    int scaled0 = fast_scaled;
    CHECK(re_export_proxy(big, "proxy-test/P1", 0, NULL, NULL, NULL, err, sizeof(err)) == 0, "proxy: not made: %s", err);
    /* (scaled as previews are, not by swscale: three planes a frame) */
    int scaled1 = fast_scaled, frames = 0;
    CHECK(sscanf(re_export_report(), "decoder h264, encoder mpeg4, %d frames in", &frames) == 1,
          "proxy: the report \"%s\"", re_export_report());
    CHECK(frames > 0 && scaled1 - scaled0 >= 3 * frames, "proxy: %d frames, %d planes by the previews' scaler", frames,
          scaled1 - scaled0);
    {   /* an export (not a preview) of the same at the same size: swscale's */
        re_export_settings es = {RE_PROXY_HEIGHT, RE_EXPORT_SMALL, 0, "mpeg4"};
        re_project *q = re_project_new();
        re_project_add(q, big, -1);
        re_project_save_copy(q, "proxy-test/E1.mlt");
        re_project_close(q);
        CHECK(re_export("proxy-test/E1.mlt", "proxy-test/E1.mp4", &es, NULL, NULL, NULL, err, sizeof(err)) == 0
                  && fast_scaled == scaled1,
              "proxy: an export of it: %s, %d planes by the previews' scaler", err, fast_scaled - scaled1);
    }
    re_project *made = re_project_open("proxy-test/P1", 0), *orig = re_project_open(big, 0);
    CHECK(made && orig && re_project_profile(made)->height == RE_PROXY_HEIGHT
              && re_project_length(made) == re_project_length(orig),
          "proxy: %d lines, %d frames (%d)", made ? re_project_profile(made)->height : -1,
          made ? re_project_length(made) : -1, orig ? re_project_length(orig) : -1);
    re_project_close(made);
    re_project_close(orig);
    {   /* (as the editor starts it, children.c: !RunImage -proxy @file, a clip whose name has spaces) */
        char cmd[4200];
        snprintf(cmd, sizeof(cmd), "cp %s 'proxy-test/The Big Clip - One.mp4'", big);
        CHECK(system(cmd) == 0, "proxy: no copy of %s", big);
        FILE *f = fopen("proxy-test/args", "w");
        fprintf(f, "-decoders h264_reelhw=0,hevc_hwdec=0\nproxy-test/The Big Clip - One.mp4\nproxy-test/P 2\n0\n");
        fclose(f);
        char a0[] = "!RunImage", a1[] = "-proxy", a2[] = "@proxy-test/args";
        char *argv[] = {a0, a1, a2, NULL};
        int r = re_export_main(3, argv);
        FILE *args_left = fopen("proxy-test/args", "r"), *out = fopen("proxy-test/P 2", "r");
        CHECK(r == 0 && out && !args_left, "proxy: from an arguments' file, a name with spaces: %d (made %d, file left %d)",
              r, out != NULL, args_left != NULL);
        if (out)
            fclose(out);
        if (args_left)
            fclose(args_left);
        mlt_avformat_prefer_limit(NULL); /* (the child's share, set by -decoders: cleared) */
    }

    re_project *p = re_project_new();
    re_item it;
    re_project_add(p, numbered, -1);
    re_project_add(p, big, -1);
    re_project_speed(p, 1, 50); /* (a timewarp: its file swapped too) */
    re_project_fade(p, 0, 0, 10);
    re_project_item(p, 1, &it);
    int s1 = it.start, l1 = it.length;
    uint64_t sig = re_render_signature(p, s1, l1);
    re_engine *e = re_engine_open_producer(re_project_profile(p), re_project_producer(p), 1, &io);
    int live = luma_at(e, 80);
    re_engine_close(e);
    re_project_set_proxy(p, big, "proxy-test/P1");
    CHECK(re_project_proxies(p) == 1 && re_project_apply_proxies(p) == 0, "proxy: swapped while off");
    re_project_use_proxies(p, 1);
    unsigned state = re_project_modified(p);
    CHECK(re_project_apply_proxies(p) == 1 && re_project_item_file(p, 1)
              && !strcmp(re_project_item_file(p, 1), "proxy-test/P1"),
          "proxy: on: the clip's file %s", re_project_item_file(p, 1) ? re_project_item_file(p, 1) : "-");
    re_project_item(p, 1, &it);
    CHECK(!strcmp(it.name, "big.mp4") && it.speed == 50 && re_project_modified(p) == (int) state
              && re_render_signature(p, s1, l1) == sig,
          "proxy: named %s, %d%%; the signature kept %d", it.name, it.speed, re_render_signature(p, s1, l1) == sig);
    e = re_engine_open_producer(re_project_profile(p), re_project_producer(p), 1, &io);
    CHECK(abs(luma_at(e, 80) - live) <= 12, "proxy: the same picture: %d (%d)", luma_at(e, 80), live);
    re_engine_close(e);
    /* saved: the file's name */
    CHECK(!re_project_save(p, out), "proxy: not saved");
    FILE *f = fopen(out, "r");
    char xml[20000] = "";
    size_t n = f ? fread(xml, 1, sizeof(xml) - 1, f) : 0;
    xml[n] = 0;
    if (f)
        fclose(f);
    CHECK(!strstr(xml, "proxy-test/P1") && strstr(xml, "big.mp4"), "proxy: the saved project names the proxy");
    /* edits and undo keep to it */
    re_project_split(p, 50);
    CHECK(re_project_undo(p) && re_project_item_file(p, 1) && !strcmp(re_project_item_file(p, 1), "proxy-test/P1"),
          "proxy: undone: %s", re_project_item_file(p, 1) ? re_project_item_file(p, 1) : "-");
    re_project_undo(p); /* (to before the proxies were on: they stay on) */
    CHECK(re_project_item_file(p, 1) && !strcmp(re_project_item_file(p, 1), "proxy-test/P1"), "proxy: undone again: %s",
          re_project_item_file(p, 1) ? re_project_item_file(p, 1) : "-");
    re_project_redo(p); /* (the split not) */
    /* off: the file again */
    re_project_use_proxies(p, 0);
    CHECK(re_project_apply_proxies(p) == 1 && !strcmp(re_project_item_file(p, 1), big), "proxy: off: %s",
          re_project_item_file(p, 1));
    re_project_close(p);
    /* leftovers wiped */
    f = fopen("proxy-test/Index", "w");
    if (f)
        fclose(f);
    CHECK(re_wipe_dir("proxy-test") == 0 && !fopen("proxy-test/P1", "r") && !opendir("proxy-test")
              && re_wipe_dir("proxy-test") == 0,
          "proxy: leftovers not wiped");
}

/* ---- media: thumbnails and waveforms, made a step at a time ---------------- */

/* Steps until there's nothing to do: how many (or -1, too many) */
static int media_run(re_media *m)
{
    for (int n = 0; n < 200000; n++)
        if (re_media_step(m) < 0)
            return n;
    return -1;
}

/* numbered's frame f is grey 16 + 2f (video range): as RGB, full range */
static int grey_of(int f)
{
    return (2 * f) * 255 / 219;
}

static void media(const char *numbered, const char *snd, const char *pic, const char *a)
{
    re_media *m = re_media_new(25, 64, 36);
    unsigned s1 = 0, s2 = 0, s3 = 0;
    CHECK(!re_media_thumb(m, numbered, 37, &s1) && re_media_pending(m) == 1, "media: a thumbnail made at once");
    int steps = media_run(m);
    const unsigned char *t = re_media_thumb(m, numbered, 37, &s1);
    CHECK(steps > 0 && t && re_media_pending(m) == 0, "media: no thumbnail of 37 (%d steps)", steps);
    if (t)
        CHECK(abs(t[(18 * 64 + 32) * 4] - grey_of(37)) <= 4 && abs(t[(18 * 64 + 32) * 4 + 1] - grey_of(37)) <= 4
                  && t[(18 * 64 + 32) * 4 + 3] == 255 && abs(t[(1 * 64 + 1) * 4] - grey_of(37)) <= 4,
              "media: frame 37's thumbnail %d,%d (not %d), alpha %d", t[(18 * 64 + 32) * 4], t[(18 * 64 + 32) * 4 + 1],
              grey_of(37), t[(18 * 64 + 32) * 4 + 3]);
    re_media_thumb(m, numbered, 0, NULL);
    re_media_thumb(m, numbered, 60, NULL);
    re_media_thumb(m, numbered, 500, NULL); /* (past the end: the last frame) */
    media_run(m);
    const unsigned char *t0 = re_media_thumb(m, numbered, 0, &s2), *t60 = re_media_thumb(m, numbered, 60, &s3);
    const unsigned char *tend = re_media_thumb(m, numbered, 500, NULL);
    CHECK(t0 && t60 && tend && s2 != s1 && s3 != s2, "media: thumbnails 0, 60, past the end not made");
    if (t0 && t60 && tend)
        CHECK(t0[(18 * 64 + 32) * 4] <= 4 && abs(t60[(18 * 64 + 32) * 4] - grey_of(60)) <= 4
                  && abs(tend[(18 * 64 + 32) * 4] - grey_of(74)) <= 4,
              "media: frames 0, 60, the end: %d, %d (%d), %d (%d)", t0[(18 * 64 + 32) * 4], t60[(18 * 64 + 32) * 4],
              grey_of(60), tend[(18 * 64 + 32) * 4], grey_of(74));
    unsigned sn = 0;
    CHECK(re_media_thumb_near(m, numbered, 40, &sn) == t && sn == s1 && !re_media_thumb_near(m, a, 40, NULL),
          "media: the nearest thumbnail to 40 isn't 37's");
    /* a file that isn't one: not made, not tried again */
    re_media_thumb(m, "no-such-file.mp4", 0, NULL);
    media_run(m);
    CHECK(!re_media_thumb(m, "no-such-file.mp4", 0, NULL) && !re_media_thumb(m, "no-such-file.mp4", 5, NULL)
              && re_media_pending(m) == 0,
          "media: a missing file's thumbnail, or asked for again (%d waiting)", re_media_pending(m));
    /* a picture, in a box of another shape: bars */
    re_media *sq = re_media_new(25, 40, 40);
    re_media_thumb(sq, pic, 0, NULL);
    media_run(sq);
    const unsigned char *g = re_media_thumb(sq, pic, 0, NULL);
    CHECK(g && g[(20 * 40 + 20) * 4 + 1] > 100 && g[(20 * 40 + 20) * 4] < 60 && g[(2 * 40 + 20) * 4 + 1] < 10,
          "media: the picture's thumbnail (green, black bars above): %d,%d / %d", g ? g[(20 * 40 + 20) * 4] : -1,
          g ? g[(20 * 40 + 20) * 4 + 1] : -1, g ? g[(2 * 40 + 20) * 4 + 1] : -1);
    re_media_free(sq);

    /* peaks: a second of tone (an eighth of full scale: 32), a second of silence */
    int n = 0, done = 0;
    CHECK(!re_media_peaks(m, "half.wav", &n, &done) && !done, "media: peaks made at once");
    media_run(m);
    const unsigned char *pk = re_media_peaks(m, "half.wav", &n, &done);
    CHECK(pk && done && n >= 49 && n <= 51, "media: half.wav's peaks: %d (done %d)", n, done);
    if (pk && n >= 49)
        CHECK(abs(pk[5] - 32) <= 2 && abs(pk[23] - 32) <= 2 && pk[26] <= 1 && pk[45] <= 1,
              "media: half.wav's peaks %d %d %d %d", pk[5], pk[23], pk[26], pk[45]);
    re_media_peaks(m, snd, &n, &done);
    re_media_peaks(m, numbered, &n, &done);
    media_run(m);
    pk = re_media_peaks(m, snd, &n, &done);
    CHECK(pk && done && n >= 74 && n <= 76 && abs(pk[37] - 32) <= 3, "media: numbered-snd's peaks: %d, %d", n,
          pk && n > 37 ? pk[37] : -1);
    CHECK(!re_media_peaks(m, numbered, &n, &done) && done && n == 0, "media: a silent video's peaks");

    /* thumbnails before peaks: one asked for after is made first */
    re_media_peaks(m, "tone880.wav", &n, &done);
    re_media_thumb(m, numbered, 20, NULL);
    for (int k = 0; k < 400 && !re_media_thumb(m, numbered, 20, NULL); k++)
        re_media_step(m);
    re_media_peaks(m, "tone880.wav", &n, &done);
    CHECK(re_media_thumb(m, numbered, 20, NULL) && !done, "media: the thumbnail wasn't first (peaks done %d)", done);
    media_run(m);

    /* too many: the least recently asked for go */
    re_media_free(m);
    m = re_media_new(25, 64, 36);
    for (int f = 0; f < 110; f++) {
        re_media_thumb(m, numbered, f, NULL);
        media_run(m);
    }
    CHECK(!re_media_thumb(m, numbered, 3, NULL) && re_media_thumb(m, numbered, 109, NULL),
          "media: 110 asked for: the first not let go, or the last not kept");

    /* the project's files */
    re_project *p = re_project_new();
    int k, i;
    re_project_add(p, numbered, -1);
    re_project_add(p, numbered, -1);
    re_project_dissolve(p, 0, 10, 1);
    re_project_audio_add(p, "half.wav", 0, 0, &k, &i);
    CHECK(re_project_item_file(p, 0) && !strcmp(re_project_item_file(p, 0), numbered) && !re_project_item_file(p, 1)
              && re_project_audio_file(p, 0, 0) && !strcmp(re_project_audio_file(p, 0, 0), "half.wav"),
          "media: the project's files: %s, %s, %s", re_project_item_file(p, 0) ? re_project_item_file(p, 0) : "-",
          re_project_item_file(p, 1) ? re_project_item_file(p, 1) : "-",
          re_project_audio_file(p, 0, 0) ? re_project_audio_file(p, 0, 0) : "-");
    char q[300];
    snprintf(q, sizeof(q), "qimage:%s", pic); /* (a picture, as the desktop adds one) */
    int at = re_project_add(p, q, -1);
    CHECK(at >= 0 && re_project_item_file(p, at) && !strcmp(re_project_item_file(p, at), pic),
          "media: a picture's file: %s", at >= 0 && re_project_item_file(p, at) ? re_project_item_file(p, at) : "-");
    re_project_close(p);
    re_media_free(m);
}

/* still.c: a preview's picture at sizes not its own scaled from its yuv420p
   (made once), near what's made from the RGBA at each size, alpha too, odd
   heights as well; a frame that isn't a preview's not given the preview's */
static uint8_t *still_at(mlt_producer pic, int fast, int w, int h, uint8_t **alpha)
{
    mlt_frame f = NULL;
    mlt_service_get_frame(MLT_PRODUCER_SERVICE(pic), &f, 0);
    mlt_properties_set_int(MLT_FRAME_PROPERTIES(f), "consumer.fast_scale", fast);
    mlt_image_format fmt = mlt_image_yuv420p;
    int fw = w, fh = h, size = 0;
    uint8_t *img = NULL, *copy = NULL;
    mlt_frame_get_image(f, &img, &fmt, &fw, &fh, 0);
    uint8_t *a = mlt_frame_get_alpha_size(f, &size);
    *alpha = NULL;
    if (img && fmt == mlt_image_yuv420p && fw == w && fh == h && a && size == w * h) {
        copy = malloc(w * h * 3 / 2);
        memcpy(copy, img, w * h + 2 * (w / 2) * (h / 2));
        *alpha = malloc(w * h);
        memcpy(*alpha, a, w * h);
    } else {
        printf("still: %s at %dx%d: %s %dx%d, alpha %d\n", fast ? "fast" : "made", w, h, mlt_image_format_name(fmt), fw,
               fh, size);
    }
    mlt_frame_close(f);
    return copy;
}

static void still_previews(mlt_profile prof, const char *dir)
{
    /* (a picture with detail: a red and blue checker of single pixels, opaque at the left, see-through at the right) */
    char file[1024];
    snprintf(file, sizeof(file), "%s/checker.png", dir);
    int pw = 320, ph = 180;
    uint8_t *rgba = malloc(pw * ph * 4);
    for (int y = 0; y < ph; y++)
        for (int x = 0; x < pw; x++) {
            uint8_t *q = rgba + 4 * (y * pw + x);
            int odd = (x + y) & 1;
            q[0] = odd ? 220 : 30;
            q[1] = 40;
            q[2] = odd ? 30 : 220;
            q[3] = x < pw / 2 ? 255 : 0;
        }
    CHECK(!re_still_write_png(file, rgba, pw, ph), "still: %s not written", file);
    free(rgba);
    mlt_producer pic = mlt_factory_producer(prof, NULL, file), fresh = mlt_factory_producer(prof, NULL, file);
    static const int sizes[][2] = {{96, 54}, {112, 63}, {168, 94}, {426, 240}}; /* (its shape: down past half, an odd height, near half, up) */
    for (int k = 0; pic && fresh && k < 4; k++) {
        int w = sizes[k][0], h = sizes[k][1], nc = (w / 2) * (h / 2); /* (U: where V starts at an odd height isn't agreed) */
        uint8_t *fa, *ma, *ra;
        uint8_t *fi = still_at(pic, 1, w, h, &fa), *mi = still_at(pic, 0, w, h, &ma), *ri = still_at(fresh, 0, w, h, &ra);
        long dy = 0, dc = 0, da = 0;
        for (int i = 0; fi && mi && i < w * h; i++) {
            dy += abs(fi[i] - mi[i]);
            da += abs(fa[i] - ma[i]);
        }
        for (int i = 0; fi && mi && i < nc; i++)
            dc += abs(fi[w * h + i] - mi[w * h + i]);
        long most = k < 2 ? 1 : 4; /* (well past half: halved first, as close as an area scale; else bilinear) */
        CHECK(fi && mi && dy <= most * w * h && dc <= 4L * nc && da <= 6L * w * h,
              "still: preview at %dx%d not near the RGBA's: luma %.2f, chroma %.2f, alpha %.2f", w, h,
              (double) dy / (w * h), (double) dc / nc, (double) da / (w * h));
        int off = 0, ran = 0; /* (made again: as a fresh one's, within 1; the preview's scaled its own way) */
        for (int i = 0; mi && ri && fi && i < w * h + nc; i++) {
            off |= abs(mi[i] - ri[i]) > 1;
            ran |= fi[i] != mi[i];
        }
        CHECK(mi && ri && !off && !memcmp(ma, ra, w * h) && ran,
              "still: %dx%d not a preview's but given the preview's (or the preview's not its own: %d)", w, h, ran);
        free(fi), free(mi), free(ri), free(fa), free(ma), free(ra);
    }
    CHECK(pic && fresh, "still: %s not opened", file);
    mlt_producer_close(pic);
    mlt_producer_close(fresh);
}

/* yuv420p at an odd height (chroma w/2 x h/2, V after U's (w/2) * (h/2), as
   mlt_image_format_planes lays it out): every way a picture comes, a red
   one's U and V all where they should be */
static int odd_planes(mlt_producer prod, int fast, int w, int h, int *bad_u, int *bad_v)
{
    mlt_frame f = NULL;
    mlt_service_get_frame(MLT_PRODUCER_SERVICE(prod), &f, 0);
    mlt_properties fp = MLT_FRAME_PROPERTIES(f);
    mlt_properties_set_int(fp, "consumer.fast_scale", fast);
    mlt_properties_set_int(fp, "distort", 1); /* (that size, whatever its shape) */
    mlt_image_format fmt = mlt_image_yuv420p;
    int fw = w, fh = h;
    uint8_t *img = NULL;
    mlt_frame_get_image(f, &img, &fmt, &fw, &fh, 0);
    int ok = img && fmt == mlt_image_yuv420p && fw == w && fh == h;
    *bad_u = *bad_v = 0;
    for (int i = 0; ok && i < (w / 2) * (h / 2); i++) {
        int u = img[w * h + i], v = img[w * h + (w / 2) * (h / 2) + i];
        *bad_u += u > 110; /* (red: U well below 128, V well above) */
        *bad_v += v < 200;
    }
    mlt_frame_close(f);
    return ok ? 0 : -1;
}

static void odd_heights(mlt_profile prof, const char *video)
{
    char file[1024];
    snprintf(file, sizeof(file), "./red.png");
    uint8_t *rgba = malloc(64 * 36 * 4);
    for (int i = 0; i < 64 * 36; i++) {
        rgba[4 * i] = 230;
        rgba[4 * i + 1] = rgba[4 * i + 2] = 20;
        rgba[4 * i + 3] = 255;
    }
    re_still_write_png(file, rgba, 64, 36);
    free(rgba);
    mlt_producer v = mlt_factory_producer(prof, NULL, video), pic = mlt_factory_producer(prof, NULL, file);
    mlt_producer odd = mlt_factory_producer(prof, NULL, "./odd.mkv"); /* (red, 64x37: decoded at an odd height) */
    static const int sizes[][2] = {{64, 37}, {66, 35}, {320, 181}, {100, 9}};
    static const char *const what[3] = {"a video", "a picture", "an odd-height video"};
    for (int k = 0; k < 4; k++)
        for (int fast = 0; fast < 2; fast++)
            for (int which = 0; which < 3; which++) {
                int bu, bv, w = sizes[k][0], h = sizes[k][1];
                int r = odd_planes(which == 2 ? odd : which ? pic : v, fast, w, h, &bu, &bv);
                CHECK(!r && !bu && !bv, "odd height: %s at %dx%d%s: %d U and %d V samples misplaced (%d)", what[which],
                      w, h, fast ? " (a preview)" : "", bu, bv, r);
            }
    {   /* (at its own size: the decoder's picture as it is, no scaling) */
        mlt_frame f = NULL;
        mlt_service_get_frame(MLT_PRODUCER_SERVICE(odd), &f, 0);
        mlt_properties_set(MLT_FRAME_PROPERTIES(f), "consumer.rescale", "none");
        mlt_image_format fmt = mlt_image_yuv420p;
        int w = 0, h = 0, bad = 0;
        uint8_t *img = NULL;
        mlt_frame_get_image(f, &img, &fmt, &w, &h, 0);
        for (int i = 0; img && fmt == mlt_image_yuv420p && w == 64 && h == 37 && i < 32 * 18; i++)
            bad += img[64 * 37 + i] > 110 || img[64 * 37 + 32 * 18 + i] < 200;
        CHECK(img && fmt == mlt_image_yuv420p && w == 64 && h == 37 && !bad,
              "odd height: the 64x37 video as it is: %s %dx%d, %d chroma samples misplaced", mlt_image_format_name(fmt),
              w, h, bad);
        mlt_frame_close(f);
        /* (converted by MLT, from its yuv420p: to yuv422, and to full range by the decoder's swscale) */
        for (int c = 0; c < 2; c++) {
            mlt_service_get_frame(MLT_PRODUCER_SERVICE(odd), &f, 0);
            mlt_properties fp = MLT_FRAME_PROPERTIES(f);
            mlt_properties_set(fp, "consumer.rescale", "none");
            if (c)
                mlt_properties_set(fp, "consumer.color_range", "full");
            fmt = c ? mlt_image_yuv420p : mlt_image_yuv422;
            w = h = 0;
            bad = 0;
            img = NULL;
            mlt_frame_get_image(f, &img, &fmt, &w, &h, 0);
            int ok = img && w == 64 && h == 37 && fmt == (c ? mlt_image_yuv420p : mlt_image_yuv422);
            for (int i = 0; ok && !c && i < 32 * 37; i++)
                bad += img[4 * i + 1] > 110 || img[4 * i + 3] < 200;
            for (int i = 0; ok && c && i < 32 * 18; i++)
                bad += img[64 * 37 + i] > 110 || img[64 * 37 + 32 * 18 + i] < 200;
            CHECK(ok && !bad, "odd height: the 64x37 video as %s: %s %dx%d, %d chroma samples misplaced",
                  c ? "full-range yuv420p" : "yuv422", mlt_image_format_name(fmt), w, h, bad);
            mlt_frame_close(f);
        }
    }
    {   /* (MLT's yuv420p at an odd height, converted to yuv422 by MLT's converter: a preview's picture, asked again) */
        mlt_frame f = NULL;
        mlt_service_get_frame(MLT_PRODUCER_SERVICE(pic), &f, 0);
        mlt_properties fp = MLT_FRAME_PROPERTIES(f);
        mlt_properties_set_int(fp, "consumer.fast_scale", 1);
        mlt_properties_set_int(fp, "distort", 1);
        mlt_image_format fmt = mlt_image_yuv420p;
        int w = 66, h = 35, bad = 0;
        uint8_t *img = NULL;
        mlt_frame_get_image(f, &img, &fmt, &w, &h, 0);
        fmt = mlt_image_yuv422;
        int ok = img && !mlt_frame_get_image(f, &img, &fmt, &w, &h, 0) && fmt == mlt_image_yuv422 && w == 66 && h == 35;
        for (int i = 0; ok && i < 33 * 35; i++)
            bad += img[4 * i + 1] > 110 || img[4 * i + 3] < 200;
        CHECK(ok && !bad, "odd height: a 66x35 yuv420p made yuv422: %s, %d chroma samples misplaced",
              mlt_image_format_name(fmt), bad);
        mlt_frame_close(f);
    }
    mlt_producer_close(odd);
    /* composited: red 20x13 at 10,10 over green, by MLT's composite in yuv420p: inside red, below it green, the
       whole of V's first row green (an odd height's last chroma row drawn nowhere it shouldn't be) */
    mlt_profile p64 = mlt_profile_init(NULL);
    p64->width = 64;
    p64->height = 36;
    p64->sample_aspect_num = p64->sample_aspect_den = 1;
    p64->display_aspect_num = 16;
    p64->display_aspect_den = 9;
    p64->progressive = 1;
    mlt_producer green = mlt_factory_producer(p64, "color", "#ff00c000");
    mlt_producer red = mlt_factory_producer(p64, NULL, file);
    mlt_tractor t = mlt_tractor_new();
    mlt_tractor_set_track(t, green, 0);
    mlt_tractor_set_track(t, red, 1);
    mlt_transition c = mlt_factory_transition(p64, "composite", NULL);
    mlt_properties cp = MLT_TRANSITION_PROPERTIES(c);
    mlt_properties_set(cp, "geometry", "10/10:20x13:100");
    mlt_properties_set_int(cp, "distort", 1);
    mlt_properties_set_int(cp, "progressive", 1);
    mlt_field_plant_transition(mlt_tractor_field(t), c, 0, 1);
    mlt_frame f = NULL;
    mlt_service_get_frame(MLT_TRACTOR_SERVICE(t), &f, 0);
    mlt_properties_set_int(MLT_FRAME_PROPERTIES(f), "consumer.progressive", 1);
    mlt_image_format fmt = mlt_image_yuv420p;
    int w = 64, h = 36;
    uint8_t *img = NULL;
    mlt_frame_get_image(f, &img, &fmt, &w, &h, 0);
    int ok = img && fmt == mlt_image_yuv420p && w == 64 && h == 36, in_red = 0, below = 0, vrow = 0;
    const uint8_t *u = ok ? img + 64 * 36 : NULL, *vv = ok ? u + 32 * 18 : NULL;
    for (int y = 5; ok && y < 11; y++) /* (chroma rows wholly inside: luma 10..21) */
        for (int x = 5; x < 15; x++)
            in_red += u[y * 32 + x] > 110 || vv[y * 32 + x] < 200;
    for (int x = 5; ok && x < 15; x++) {
        below += vv[12 * 32 + x] > 120; /* (row 12: luma 24..25, below it: green, V 57; red's 220) */
        vrow += vv[x] > 120;
    }
    for (int x = 5; ok && x < 15; x++) /* (chroma row 11: luma 22, the overlay's last, and 23) */
        in_red += u[11 * 32 + x] > 110 || vv[11 * 32 + x] < 200;
    CHECK(ok && !in_red && !below && !vrow, "odd height: composited red %d wrong inside, %d below, %d in V's first row (%s)",
          in_red, below, vrow, ok ? "yuv420p" : "no picture");
    mlt_frame_close(f);
    mlt_transition_close(c);
    mlt_tractor_close(t);
    mlt_producer_close(green);
    mlt_producer_close(red);
    mlt_profile_close(p64);
    mlt_producer_close(v);
    mlt_producer_close(pic);
}

int main(int argc, char **argv)
{
    if (argc != 18) {
        fprintf(stderr, "usage: project_test a.mp4 b.mp4 numbered.mp4 out.mlt numbered.m2v four3-709.mp4 big.mp4 "
                        "wide-dvd.mp4 numbered-snd.mp4 full.png logo.png pic.jpg ramp.png green.mp4 quiet.wav "
                        "pattern.mp4 pattern2.mp4\n");
        return 2;
    }
    const char *a = argv[1], *b = argv[2], *n = argv[3], *out = argv[4];
    re_project *p = re_project_new();
    CHECK(p && re_project_items(p) == 0 && re_project_length(p) == 0 && !re_project_producer(p), "not empty");
    CHECK(re_project_add(p, "no-such-file.mp4", -1) < 0, "a missing file added");

    CHECK(re_project_add(p, a, -1) == 0, "a not added");
    mlt_profile pr = re_project_profile(p);
    still_previews(pr, ".");
    odd_heights(pr, a);
    CHECK(pr->width == 320 && pr->height == 180 && re_project_fps(p) == 25, "profile %dx%d %g fps", pr->width,
          pr->height, re_project_fps(p));
    CHECK(re_project_add(p, b, -1) == 1, "b not at the end");
    CHECK(!strcmp(layout(p), "c75 c75") && re_project_length(p) == 150, "%s, %d", layout(p), re_project_length(p));
    CHECK(re_project_modified(p), "not modified");

    /* the engine plays it; edits are seen after a refresh */
    re_engine_io io = {show, NULL, clk, NULL, 48000, 2, NULL};
    re_engine *e = re_engine_open_producer(re_project_profile(p), re_project_producer(p), 1, &io);
    CHECK(e && re_engine_length(e) == 150, "engine: length %d", e ? re_engine_length(e) : -1);
    re_engine_seek(e, 10);
    re_engine_poll(e);
    int red_y = shown_y;
    CHECK(red_y > 70 && red_y < 90, "frame 10: luma %d, not red's", red_y);

    /* numbered at frame 10: nearer a's start, so before it */
    unsigned ch = re_project_changes(p);
    CHECK(re_project_add(p, n, 10) == 0, "numbered not first");
    CHECK(re_project_changes(p) > ch, "no change counted");
    CHECK(!strcmp(layout(p), "c75 c75 c75"), "%s", layout(p));
    CHECK(!strcmp(name_of(p, 0), "numbered.mp4") && !strcmp(name_of(p, 1), "a.mp4"), "order %s, %s",
          name_of(p, 0), name_of(p, 1));
    re_engine_refresh(e);
    re_engine_poll(e);
    CHECK(re_engine_length(e) == 225, "engine: length %d after adding", re_engine_length(e));
    CHECK(shown_pos == 10 && abs(shown_y - 36) <= 1, "after the edit frame 10: luma %d, not numbered's 36", shown_y);
    /* at frame 140 (b's 65th... no: a is 75-149; 140 nearer a's end): after a */
    CHECK(re_project_add(p, n, 140) == 2, "numbered at 140 not after a");
    CHECK(!strcmp(layout(p), "c75 c75 c75 c75"), "%s", layout(p));

    /* split: inside an item, not at its ends */
    CHECK(re_project_split(p, 30) == 1, "no split at 30");
    CHECK(!strcmp(layout(p), "c30 c45 c75 c75 c75"), "%s", layout(p));
    re_item it;
    re_project_item(p, 1, &it);
    CHECK(it.in == 30 && it.out == 74 && it.start == 30, "the second half: in %d out %d start %d", it.in, it.out,
          it.start);
    CHECK(re_project_split(p, 75) == 0 && re_project_split(p, 0) == 0, "split at an item's end");
    CHECK(re_project_split(p, 100000) == 0, "split past the end");

    /* remove: ripple, then leaving a gap, then the gap */
    CHECK(re_project_remove(p, 1, 1) == 1, "not removed");
    CHECK(!strcmp(layout(p), "c30 c75 c75 c75"), "ripple: %s", layout(p));
    CHECK(re_project_remove(p, 1, 0) == 1, "not removed (gap)");
    CHECK(!strcmp(layout(p), "c30 g75 c75 c75"), "gap: %s", layout(p));
    CHECK(re_project_item_at(p, 50) == 1, "item at 50: %d", re_project_item_at(p, 50));
    re_engine_refresh(e);
    re_engine_seek(e, 50);
    re_engine_poll(e);
    CHECK(shown_y < 20, "in the gap: luma %d, not black", shown_y);
    CHECK(re_project_remove(p, 1, 0) == 1 && !strcmp(layout(p), "c30 c75 c75"), "the gap: %s", layout(p));
    CHECK(re_project_remove(p, 2, 0) == 1 && !strcmp(layout(p), "c30 c75"), "a gap at the end: %s", layout(p));
    CHECK(re_project_remove(p, 9, 1) == 0, "removed an item that isn't there");

    /* saved and opened again */
    CHECK(re_project_save(p, out) == 0, "not saved");
    CHECK(!re_project_modified(p), "modified after saving");
    char want[256];
    snprintf(want, sizeof(want), "%s", layout(p));
    re_engine_close(e);
    re_project_close(p);
    p = re_project_open(out, 1);
    CHECK(p != NULL, "can't open %s", out);
    if (p) {
        CHECK(!strcmp(layout(p), want), "opened again: %s, not %s", layout(p), want);
        CHECK(!re_project_modified(p), "modified when just opened");
        CHECK(re_project_profile(p)->width == 320 && re_project_fps(p) == 25, "opened: profile");
        re_project_item(p, 0, &it);
        CHECK(it.in == 0 && it.out == 29 && !strcmp(it.name, "numbered.mp4"), "opened: first item %s %d-%d",
              it.name, it.in, it.out);
        /* edited after opening */
        CHECK(re_project_add(p, b, -1) == 2 && re_project_length(p) == 180, "opened, then added: %s",
              layout(p));
        re_project_close(p);
    }

    /* not a project: refused, no harm done (as MLT XML, and by name) */
    {
        FILE *f = fopen("not-a-project", "w");
        if (f) {
            fputs("this isn't XML\n", f);
            fclose(f);
        }
        CHECK(re_project_open("not-a-project", 1) == NULL, "a text file opened as a project");
        CHECK(re_project_open("no-such-file.mlt", 1) == NULL, "a missing file opened as a project");
        CHECK(re_project_open(a, 1) == NULL, "a video opened as MLT XML");
    }

    /* a clip opened as a project */
    p = re_project_open(n, 0);
    CHECK(p && !strcmp(layout(p), "c75") && !re_project_modified(p), "a clip as a project: %s",
          p ? layout(p) : "none");
    re_project_close(p);

    /* ripple trims, cuts, undo and redo */
    p = re_project_new();
    re_project_add(p, a, -1);
    re_project_add(p, b, -1);
    re_project_split(p, 30);
    CHECK(!strcmp(layout(p), "c30 c45 c75"), "undo set-up: %s", layout(p));
    CHECK(re_project_trim(p, 40, 0) == 1 && !strcmp(layout(p), "c30 c35 c75"), "Q at 40: %s", layout(p));
    re_project_item(p, 1, &it);
    CHECK(it.in == 40, "Q: the piece starts at %d in the clip, not 40", it.in);
    CHECK(re_project_trim(p, 100, 1) == 1 && !strcmp(layout(p), "c30 c35 c35"), "W at 100: %s", layout(p));
    CHECK(re_project_trim(p, 30, 0) == 0 && re_project_trim(p, 500, 1) == 0, "a trim at a cut or past the end");
    CHECK(re_project_cut(p, 50, -1) == 30 && re_project_cut(p, 50, 1) == 65 && re_project_cut(p, 65, 1) == 100
              && re_project_cut(p, 0, -1) == -1 && re_project_cut(p, 100, 1) == -1,
          "cuts: %d %d %d", re_project_cut(p, 50, -1), re_project_cut(p, 50, 1), re_project_cut(p, 65, 1));
    CHECK(re_project_save(p, out) == 0 && !re_project_modified(p), "saved");
    CHECK(re_project_undo(p) && !strcmp(layout(p), "c30 c35 c75") && re_project_modified(p), "undo W: %s",
          layout(p));
    CHECK(re_project_redo(p) && !strcmp(layout(p), "c30 c35 c35") && !re_project_modified(p),
          "redo W: %s (modified %d)", layout(p), re_project_modified(p));
    CHECK(re_project_undo(p) && re_project_undo(p) && re_project_undo(p) && !strcmp(layout(p), "c75 c75"),
          "undo three: %s", layout(p));
    e = re_engine_open_producer(re_project_profile(p), re_project_producer(p), 1, &io);
    re_engine_seek(e, 80);
    re_engine_poll(e);
    CHECK(shown_y < 50, "after undoing, frame 80 is b's (blue), luma %d", shown_y);
    re_engine_close(e);
    CHECK(re_project_undo(p) && re_project_undo(p) && re_project_items(p) == 0 && !re_project_producer(p),
          "undone to empty: %s", layout(p));
    CHECK(!re_project_undo(p) && !re_project_can_undo(p) && re_project_can_redo(p), "undo past the start");
    for (int i = 0; i < 5; i++)
        re_project_redo(p);
    CHECK(!strcmp(layout(p), "c30 c35 c35") && !re_project_modified(p) && !re_project_can_redo(p),
          "redone all: %s", layout(p));
    re_project_undo(p);
    re_project_split(p, 10);
    CHECK(!re_project_can_redo(p), "an edit after undo left something to redo");
    re_project_close(p);

    /* ---- a file that doesn't say how long it is (raw MPEG-2): measured */
    const char *m2v = argv[5];
    p = re_project_new();
    CHECK(re_project_add(p, m2v, -1) == RE_ADD_MEASURE && re_project_items(p) == 0,
          "a raw .m2v not sent to be measured (%s)", layout(p));
    re_measure *ms = re_measure_open(m2v);
    CHECK(ms != NULL, "can't measure %s", m2v);
    int r = 0, steps = 0;
    while (ms && (r = re_measure_step(ms, 10)) == 0)
        steps++;
    CHECK(r == 1 && steps >= 5, "measuring: %d after %d steps (of 10 packets)", r, steps);
    int len = ms ? re_project_frames(p, re_measure_seconds(ms)) : 0;
    CHECK(len == 75 && (!ms || re_measure_progress(ms) > 0.99), "measured %d frames (%.3f s), not 75", len,
          ms ? re_measure_seconds(ms) : 0);
    re_measure_close(ms);
    CHECK(re_measure_open("no-such-file.m2v") == NULL, "measured a missing file");
    CHECK(re_project_add_length(p, m2v, -1, len) == 0 && !strcmp(layout(p), "c75") && re_project_length(p) == 75,
          "added measured: %s", layout(p));
    e = re_engine_open_producer(re_project_profile(p), re_project_producer(p), 1, &io);
    CHECK(e && re_engine_length(e) == 75, "engine: length %d", e ? re_engine_length(e) : -1);
    re_engine_seek(e, 74);
    re_engine_poll(e);
    CHECK(shown_pos == 74 && abs(shown_y - (16 + 2 * 74)) <= 3, "the .m2v's last frame: %d, luma %d", shown_pos,
          shown_y);
    re_engine_close(e);
    CHECK(re_project_save(p, out) == 0, "saving with the .m2v");
    re_project_close(p);
    p = re_project_open(out, 1);
    CHECK(p && !strcmp(layout(p), "c75"), "the .m2v's length not kept: %s", p ? layout(p) : "(not opened)");
    re_project_close(p);

    /* ---- drags: trimming an edge in many steps (one undo for all), and
       moving a clip */
    p = re_project_new();
    re_project_add(p, a, -1);
    re_project_add(p, b, -1);
    CHECK(re_project_save(p, out) == 0 && !re_project_modified(p), "drags: not saved");
    re_project_begin(p);
    CHECK(re_project_set_in_out(p, 1, 10, 74) == 1 && !strcmp(layout(p), "c75 c65"), "drags: in 10: %s",
          layout(p));
    CHECK(re_project_set_in_out(p, 1, 20, 74) == 1 && !strcmp(layout(p), "c75 c55"), "drags: in 20: %s",
          layout(p));
    re_project_end(p);
    CHECK(re_project_modified(p), "drags: trimmed, but not modified");
    CHECK(re_project_undo(p) && !strcmp(layout(p), "c75 c75"), "drags: one undo for the drag: %s", layout(p));
    CHECK(!re_project_modified(p), "drags: undone to the saved state, but modified");
    CHECK(re_project_redo(p) && !strcmp(layout(p), "c75 c55"), "drags: redo: %s", layout(p));
    /* back where it was before the end: no undo point, not modified */
    re_project_undo(p);
    int could_undo = re_project_can_undo(p);
    re_project_begin(p);
    re_project_set_in_out(p, 1, 30, 74);
    re_project_set_in_out(p, 1, 0, 74);
    re_project_end(p);
    CHECK(re_project_can_undo(p) == could_undo && !re_project_modified(p),
          "drags: a drag back to where it began left an undo point (%d) or modified (%d)", re_project_can_undo(p),
          re_project_modified(p));
    /* kept to the file, and at least a frame */
    CHECK(re_project_set_in_out(p, 0, 0, 500) == 0 && !strcmp(layout(p), "c75 c75"), "drags: past the file's end: %s",
          layout(p));
    CHECK(re_project_set_in_out(p, 0, 40, 30) == 1 && !strcmp(layout(p), "c1 c75"), "drags: in past out: %s",
          layout(p));
    re_project_undo(p);
    /* moving: a's clip after b's; and back */
    char n0[64], n1[64];
    snprintf(n0, sizeof(n0), "%s", name_of(p, 0));
    snprintf(n1, sizeof(n1), "%s", name_of(p, 1));
    CHECK(re_project_move(p, 0, 1) == -1 && re_project_move(p, 0, 0) == -1, "drags: a move to where it is");
    CHECK(re_project_move(p, 0, 2) == 1 && !strcmp(name_of(p, 0), n1) && !strcmp(name_of(p, 1), n0),
          "drags: moved to the end: %s, %s", name_of(p, 0), name_of(p, 1));
    CHECK(re_project_move(p, 1, 0) == 0 && !strcmp(name_of(p, 0), n0), "drags: moved to the start: %s",
          name_of(p, 0));
    CHECK(re_project_undo(p) && !strcmp(name_of(p, 0), n1), "drags: undoing a move: %s", name_of(p, 0));
    re_project_close(p);

    /* ---- clips of other sizes and shapes: shown as they are, in their own
       colours, up to 1080p (MLT's fitting converted them several times) */
    p = re_project_new();
    re_project_add(p, a, -1);                /* 320x180, BT.601: the profile */
    re_project_add(p, argv[6], -1);          /* 480x360 (4:3), BT.709 */
    re_project_add(p, argv[7], -1);          /* 2560x1440: bigger than the overlay takes */
    re_project_add(p, argv[8], -1);          /* 720x576, anamorphic 16:9 */
    e = re_engine_open_producer(re_project_profile(p), re_project_producer(p), 1, &io);
    re_engine_seek(e, 10);
    re_engine_poll(e);
    CHECK(shown_w == 320 && shown_h == 180 && fabs(shown_dar - 16.0 / 9) < 0.01 && shown_cs == 601,
          "the profile's own clip: %dx%d, shape %.3f, BT.%d", shown_w, shown_h, shown_dar, shown_cs);
    re_engine_seek(e, 80);
    re_engine_poll(e);
    CHECK(shown_w == 480 && shown_h == 360 && fabs(shown_dar - 4.0 / 3) < 0.01,
          "a 4:3 480x360 clip shown at %dx%d, shape %.3f (not as it is)", shown_w, shown_h, shown_dar);
    CHECK(shown_cs == 709, "the BT.709 clip shown as BT.%d (converted)", shown_cs);
    re_engine_seek(e, 75 + 75 + 5);
    re_engine_poll(e);
    CHECK(shown_w == 320 && shown_h == 180, "a 2560x1440 clip shown at %dx%d, not fitted to 320x180", shown_w,
          shown_h);
    re_engine_seek(e, 75 + 75 + 25 + 5);
    re_engine_poll(e);
    CHECK(shown_w == 720 && shown_h == 576 && fabs(shown_dar - 16.0 / 9) < 0.01,
          "an anamorphic 720x576 16:9 clip shown at %dx%d, shape %.3f", shown_w, shown_h, shown_dar);
    re_engine_close(e);
    re_project_close(p);

    dissolves(a, b, argv[6], out);
    fades(a, b, argv[9], out);
    ranges(a, b);
    clip_sound(a, argv[9], out);
    detach(argv[9], argv[13], out);
    stills(argv[10]);
    titles(a, argv[10], out);
    colours(a, b, out);
    sound_fx(argv[9], out);
    motion(a, argv[13], out);
    freezes(n, argv[12], out);
    wipes(a, b, out);
    slices(a, b, argv[7]);
    bands(argv[16], argv[17]);
    extras(a, b, argv[14], argv[15], out);
    keyframes(a, argv[11], out);
    export(a, argv[9], out, "export-test.mp4");
    sound_exports(out);
    other_exports(out, argv[7]);
    frame_grab(a, b);
    markers(a, b, out);
    dragged_overlays(a, argv[10], out);
    titles_moving(a, out);
    volume_keys(argv[9], argv[15], out);
    framing(a, argv[13], out);
    cube_luts(a, argv[13], out);
    subtitles(a);
    shapes(a, argv[13], out);
    ripple_all(a, argv[11], "tone880.wav");
    meters();
    ducking(b, argv[9]);
    moving_transitions(argv[13], b, out);
    colour_keys(argv[13], b, out);
    more_effects(argv[13], b, out);
    audio_tracks(a, argv[9], argv[11], out);
    source_editing(a, b, n, out);
    media(n, argv[9], argv[12], a);
    rolls(n, b);
    slips(n);
    copy_paste(a, argv[9], argv[11]);
    speeds(n, argv[9], argv[12], a, out);
    render_previews(a, b, n, argv[12], out);
    proxies(n, argv[7], argv[5], argv[12], out);
    latin1(a, out);
    encoder_fails(a, out);
    mkv_no_cues("long-nocues.mkv", 0); /* (no Cues, nor a Duration: written to a pipe) */
    mkv_no_cues("long-void.mkv", 0);   /* (no Cues, the Duration kept: as a ripper's) */
    /* (and that with as much again of nothing after it: the guesses for the later seeks land where no cluster
       is found, as past what a share can read, so they're taken as the top of the range: a few 4 MB looks,
       not a read from the start) */
    mkv_no_cues("long-tail.mkv", 14L << 20);
    overlays(a, b, argv[9], out, argv[10], argv[11], argv[12]);
    video_overlays(a, b, argv[9], n, argv[5], out);
    char dir[512];
    snprintf(dir, sizeof(dir), "%s", out);
    char *slash = strrchr(dir, '/');
    if (slash)
        *slash = 0;
    else
        strcpy(dir, ".");
    sprites(dir);

    printf("project_test: %s\n", fails ? "FAILED" : "passed");
    return fails != 0;
}
