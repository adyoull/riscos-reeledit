/* clipsound.c - a clip's sound on its own (project.h): muted, or faded in or
 * out without its picture. For a picture in the picture whose sound isn't
 * wanted, or a clip's sound brought in under its picture.
 *
 * Its level: a volume filter in dB (Shotcut's Gain/Volume, "shotcut:filter"
 * audioGain, its level), 0 dB none.
 * Muted: a volume filter on the clip's cut, its gain 0, named
 * "shotcut:filter" reeleditMute (Shotcut has no mute of a clip's own: not
 * tried there). A sound fade alone is the volume filter of a clip's fade
 * (fade.c) without its brightness one.
 *
 * A dissolve's two clips' ends are cuts of their own (MLT's mix: a tractor
 * of them); rp_fit_sound mutes each (and sets its level) as its clip is, after every edit and
 * when a project is read, so a muted clip stays silent through its
 * dissolves. V2's videos' (overlay.c) are kept on their cuts too.
 *
 * Volume keyframes: the cut's shotcut:reeledit_vkeys, "F:dB;F:dB", F its
 * file's frames (so a trim or a split keeps them on the same sound). After
 * every edit (rp_fit_volume_keys) the cut's volume filter follows them:
 * its in and out the cut's (MLT gives a cut's filter the file's
 * positions), its level animated ("0=-12;40=0", from the cut's in, the
 * keyframes in it and its ends'). Its flat level is kept in
 * shotcut:reeledit_flat meanwhile, and put back when they're cleared.
 *
 * Part of riscos-reeledit. GPL version 2 or later.
 */
#include "project_internal.h"
#include "still.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MUTE "reeleditMute"
#define GAIN "audioGain" /* (Shotcut's Gain / Volume filter: volume, its level in dB) */
#define VKEYS "shotcut:reeledit_vkeys"
#define FLAT "shotcut:reeledit_flat"

int rp_cut_has_sound(mlt_producer cut)
{
    if (!cut || re_still_is(cut))
        return 0;
    mlt_producer parent = mlt_producer_cut_parent(cut);
    const char *service = mlt_properties_get(MLT_PRODUCER_PROPERTIES(parent ? parent : cut), "mlt_service");
    if (service && (!strcmp(service, "color") || !strcmp(service, "colour"))) /* (a colour clip) */
        return 0;
    const char *a = mlt_properties_get(MLT_PRODUCER_PROPERTIES(parent ? parent : cut), "audio_index");
    return !a || atoi(a) >= 0; /* (avformat's -1: none; not avformat: assumed) */
}

int rp_cut_muted(mlt_producer cut)
{
    return cut && rp_cut_filter(cut, MUTE) != NULL;
}

void rp_cut_mute(re_project *p, mlt_producer cut, int on)
{
    mlt_filter f = rp_cut_filter(cut, MUTE);
    if (!on && f)
        mlt_service_detach(MLT_PRODUCER_SERVICE(cut), f);
    if (!on || f)
        return;
    f = mlt_factory_filter(re_project_profile(p), "volume", NULL);
    if (!f)
        return;
    mlt_properties_set(MLT_FILTER_PROPERTIES(f), "shotcut:filter", MUTE);
    mlt_properties_set(MLT_FILTER_PROPERTIES(f), "gain", "0");
    mlt_service_attach(MLT_PRODUCER_SERVICE(cut), f);
    mlt_filter_close(f);
}

int rp_cut_volume(mlt_producer cut)
{
    mlt_filter f = cut ? rp_cut_filter(cut, GAIN) : NULL;
    if (f && mlt_properties_get(MLT_FILTER_PROPERTIES(f), FLAT)) /* (keyframed: its flat level, kept) */
        return mlt_properties_get_int(MLT_FILTER_PROPERTIES(f), FLAT);
    return f ? mlt_properties_get_int(MLT_FILTER_PROPERTIES(f), "level") : 0;
}

void rp_cut_set_volume(re_project *p, mlt_producer cut, int db)
{
    mlt_filter f = rp_cut_filter(cut, GAIN);
    if (f && mlt_properties_get(MLT_FILTER_PROPERTIES(f), FLAT)) { /* (keyframed: kept for later) */
        mlt_properties_set_int(MLT_FILTER_PROPERTIES(f), FLAT, db);
        return;
    }
    if (!db) {
        if (f)
            mlt_service_detach(MLT_PRODUCER_SERVICE(cut), f);
        return;
    }
    if (!f) {
        f = mlt_factory_filter(re_project_profile(p), "volume", NULL);
        if (!f)
            return;
        mlt_properties_set(MLT_FILTER_PROPERTIES(f), "shotcut:filter", GAIN);
        mlt_service_attach(MLT_PRODUCER_SERVICE(cut), f);
        mlt_filter_close(f);
    }
    mlt_properties_set_int(MLT_FILTER_PROPERTIES(f), "level", db);
}

void rp_fit_sound(re_project *p)
{
    int n = p->v1 ? mlt_playlist_count(p->v1) : 0;
    for (int i = 0; i < n; i++) {
        mlt_tractor t = rp_mix_of(p, i);
        if (!t)
            continue;
        mlt_multitrack mt = mlt_tractor_multitrack(t);
        for (int k = 0; k < 2 && k < mlt_multitrack_count(mt); k++) {
            int clip = k ? i + 1 : i - 1;
            mlt_producer end = mlt_multitrack_track(mt, k);
            /* (only a cut of its own: never the file's producer, which every
               clip of that file shares) */
            if (end && mlt_producer_is_cut(end)) {
                mlt_producer c = rp_is_clip(p, clip) ? mlt_playlist_get_clip(p->v1, clip) : NULL;
                rp_cut_mute(p, end, c && rp_cut_muted(c));
                rp_cut_copy_vkeys(c, end);
                if (rp_cut_volume(end) != rp_cut_volume(c))
                    rp_cut_set_volume(p, end, rp_cut_volume(c));
            }
        }
    }
}

/* ---- edits ---------------------------------------------------------------------------------- */

int re_project_mute(re_project *p, int item, int on)
{
    if (!rp_is_clip(p, item))
        return 0;
    mlt_producer cut = mlt_playlist_get_clip(p->v1, item);
    if (!rp_cut_has_sound(cut) || rp_cut_muted(cut) == !!on)
        return 0;
    if (!p->in_edit)
        rp_checkpoint(p);
    rp_cut_mute(p, cut, on);
    rp_changed(p);
    return 1;
}

int re_project_sound_fade(re_project *p, int item, int end, int length)
{
    if (!rp_is_clip(p, item) || !rp_cut_has_sound(mlt_playlist_get_clip(p->v1, item)))
        return 0;
    return rp_fade(p, item, RP_SOUND, end, length);
}

int re_project_volume(re_project *p, int item, int db)
{
    if (!rp_is_clip(p, item))
        return 0;
    mlt_producer cut = mlt_playlist_get_clip(p->v1, item);
    db = db < -60 ? -60 : db > 12 ? 12 : db;
    if (!rp_cut_has_sound(cut) || rp_cut_volume(cut) == db)
        return 0;
    if (!p->in_edit)
        rp_checkpoint(p);
    rp_cut_set_volume(p, cut, db);
    rp_changed(p);
    return 1;
}

/* ---- volume keyframes ------------------------------------------------------------------------ */

typedef struct
{
    int frame, db; /* (the file's frame) */
} vkey;

static int read_vkeys(mlt_producer cut, vkey *k, int max)
{
    const char *s = cut ? mlt_properties_get(MLT_PRODUCER_PROPERTIES(cut), VKEYS) : NULL;
    int n = 0;
    while (s && *s && n < max) {
        vkey v;
        int used = 0;
        if (sscanf(s, "%d:%d%n", &v.frame, &v.db, &used) != 2)
            break;
        if (!n || v.frame > k[n - 1].frame)
            k[n++] = v;
        s += used;
        if (*s == ';')
            s++;
    }
    return n;
}

static void write_vkeys(mlt_producer cut, const vkey *k, int n)
{
    char s[RE_VKEYS * 24];
    int at = 0;
    s[0] = 0;
    for (int i = 0; i < n; i++)
        at += snprintf(s + at, sizeof(s) - at, "%s%d:%d", i ? ";" : "", k[i].frame, k[i].db);
    if (n)
        mlt_properties_set(MLT_PRODUCER_PROPERTIES(cut), VKEYS, s);
    else
        mlt_properties_clear(MLT_PRODUCER_PROPERTIES(cut), VKEYS);
}

void rp_cut_copy_vkeys(mlt_producer from, mlt_producer to)
{
    const char *s = from ? mlt_properties_get(MLT_PRODUCER_PROPERTIES(from), VKEYS) : NULL;
    const char *t = to ? mlt_properties_get(MLT_PRODUCER_PROPERTIES(to), VKEYS) : NULL;
    if (!to || (!s && !t) || (s && t && !strcmp(s, t)))
        return;
    if (s)
        mlt_properties_set(MLT_PRODUCER_PROPERTIES(to), VKEYS, s);
    else
        mlt_properties_clear(MLT_PRODUCER_PROPERTIES(to), VKEYS);
}

/* The keyframes' level at a file's frame (straight between them) */
static double level_at(const vkey *k, int n, int f)
{
    if (f <= k[0].frame)
        return k[0].db;
    for (int j = 0; j + 1 < n; j++)
        if (f < k[j + 1].frame)
            return k[j].db + (double) (k[j + 1].db - k[j].db) * (f - k[j].frame) / (k[j + 1].frame - k[j].frame);
    return k[n - 1].db;
}

/* A cut's volume filter made to follow its keyframes (or its flat level again) */
static void follow(re_project *p, mlt_producer cut)
{
    vkey k[RE_VKEYS];
    int n = read_vkeys(cut, k, RE_VKEYS);
    mlt_filter f = rp_cut_filter(cut, GAIN);
    if (!n) {
        if (f && mlt_properties_get(MLT_FILTER_PROPERTIES(f), FLAT)) { /* (cleared: the flat level back) */
            int db = mlt_properties_get_int(MLT_FILTER_PROPERTIES(f), FLAT);
            mlt_service_detach(MLT_PRODUCER_SERVICE(cut), f);
            rp_cut_set_volume(p, cut, db);
        }
        return;
    }
    if (!f) {
        f = mlt_factory_filter(re_project_profile(p), "volume", NULL);
        if (!f)
            return;
        mlt_properties_set(MLT_FILTER_PROPERTIES(f), "shotcut:filter", GAIN);
        mlt_properties_set_int(MLT_FILTER_PROPERTIES(f), FLAT, 0);
        mlt_service_attach(MLT_PRODUCER_SERVICE(cut), f);
        mlt_filter_close(f);
    } else if (!mlt_properties_get(MLT_FILTER_PROPERTIES(f), FLAT)) {
        mlt_properties_set_int(MLT_FILTER_PROPERTIES(f), FLAT, mlt_properties_get_int(MLT_FILTER_PROPERTIES(f), "level"));
    }
    int in = mlt_producer_get_in(cut), out = mlt_producer_get_out(cut);
    char s[RE_VKEYS * 32 + 64];
    int at = snprintf(s, sizeof(s), "0=%g", level_at(k, n, in));
    for (int j = 0; j < n; j++)
        if (k[j].frame > in && k[j].frame < out)
            at += snprintf(s + at, sizeof(s) - at, ";%d=%d", k[j].frame - in, k[j].db);
    if (out > in)
        snprintf(s + at, sizeof(s) - at, ";%d=%g", out - in, level_at(k, n, out));
    mlt_filter_set_in_and_out(f, in, out);
    const char *now = mlt_properties_get(MLT_FILTER_PROPERTIES(f), "level");
    if (!now || strcmp(now, s))
        mlt_properties_set(MLT_FILTER_PROPERTIES(f), "level", s);
}

void rp_fit_volume_keys(re_project *p)
{
    int n = p->v1 ? mlt_playlist_count(p->v1) : 0;
    for (int i = 0; i < n; i++) {
        mlt_producer c = mlt_playlist_get_clip(p->v1, i);
        if (c && rp_is_clip(p, i))
            follow(p, c);
        mlt_tractor t = rp_mix_of(p, i); /* (a dissolve's ends: their clips' keyframes) */
        mlt_multitrack mt = t ? mlt_tractor_multitrack(t) : NULL;
        for (int e = 0; mt && e < 2 && e < mlt_multitrack_count(mt); e++) {
            mlt_producer end = mlt_multitrack_track(mt, e);
            if (end && mlt_producer_is_cut(end))
                follow(p, end);
        }
    }
    for (int i = 0; i < re_project_overlays(p); i++) {
        mlt_producer c = rp_sound_cut(p, RE_SOUND_OVERLAY, 0, i);
        if (c)
            follow(p, c);
    }
    for (int k = 0; k < re_project_audio_tracks(p); k++)
        for (int i = 0; i < re_project_audio_count(p, k); i++) {
            mlt_producer c = rp_sound_cut(p, RE_SOUND_AUDIO, k, i);
            if (c)
                follow(p, c);
        }
}

/* ---- the API ---- */

static mlt_producer target(re_project *p, int kind, int track, int i)
{
    mlt_producer cut = rp_sound_cut(p, kind, track, i);
    return cut && (kind == RE_SOUND_AUDIO || rp_cut_has_sound(cut)) ? cut : NULL;
}

int re_project_vkeys(re_project *p, int kind, int track, int i, re_vkey *out, int max)
{
    mlt_producer cut = target(p, kind, track, i);
    vkey k[RE_VKEYS];
    int n = cut ? read_vkeys(cut, k, RE_VKEYS) : 0, in = cut ? mlt_producer_get_in(cut) : 0, m = 0;
    for (int j = 0; j < n && m < max; j++) {
        out[m].frame = k[j].frame - in;
        out[m++].db = k[j].db;
    }
    return m;
}

static int put(re_project *p, mlt_producer cut, const vkey *k, int n)
{
    if (!p->in_edit)
        rp_checkpoint(p);
    write_vkeys(cut, k, n);
    rp_changed(p);
    return 1;
}

int re_project_vkey_set(re_project *p, int kind, int track, int i, int frame, int db)
{
    mlt_producer cut = target(p, kind, track, i);
    vkey k[RE_VKEYS + 1];
    if (!cut)
        return 0;
    int n = read_vkeys(cut, k, RE_VKEYS), len = mlt_producer_get_out(cut) - mlt_producer_get_in(cut) + 1;
    frame = frame < 0 ? 0 : frame > len - 1 ? len - 1 : frame;
    vkey v = {mlt_producer_get_in(cut) + frame, db < -60 ? -60 : db > 12 ? 12 : db};
    int j = 0;
    while (j < n && k[j].frame < v.frame)
        j++;
    if (j < n && k[j].frame == v.frame) {
        if (k[j].db == v.db)
            return 0;
        k[j] = v;
    } else {
        if (n >= RE_VKEYS)
            return 0;
        memmove(k + j + 1, k + j, (n - j) * sizeof(vkey));
        k[j] = v;
        n++;
    }
    return put(p, cut, k, n);
}

int re_project_vkey_remove(re_project *p, int kind, int track, int i, int frame)
{
    mlt_producer cut = target(p, kind, track, i);
    vkey k[RE_VKEYS];
    int n = cut ? read_vkeys(cut, k, RE_VKEYS) : 0, f = cut ? mlt_producer_get_in(cut) + frame : 0;
    for (int j = 0; j < n; j++)
        if (k[j].frame == f) {
            memmove(k + j, k + j + 1, (n - j - 1) * sizeof(vkey));
            return put(p, cut, k, n - 1);
        }
    return 0;
}

int re_project_vkeys_clear(re_project *p, int kind, int track, int i)
{
    mlt_producer cut = target(p, kind, track, i);
    vkey k[RE_VKEYS];
    if (!cut || !read_vkeys(cut, k, RE_VKEYS))
        return 0;
    return put(p, cut, k, 0);
}

int re_project_vkey_level(re_project *p, int kind, int track, int i, int frame)
{
    mlt_producer cut = target(p, kind, track, i);
    vkey k[RE_VKEYS];
    int n = cut ? read_vkeys(cut, k, RE_VKEYS) : 0;
    if (!n)
        return cut ? rp_cut_volume(cut) : 0;
    double v = level_at(k, n, mlt_producer_get_in(cut) + frame);
    return (int) (v < 0 ? v - 0.5 : v + 0.5);
}
