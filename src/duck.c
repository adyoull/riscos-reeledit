/* duck.c - ducking (project.h): a sound on an audio track (music) brought
 * down while the clips on V1 have sound of their own (speech), and back up
 * between, as volume keyframes (clipsound.c's), so it can be seen on the
 * Timeline and changed by hand afterwards.
 *
 * V1's sound is measured frame by frame through V1 itself (its clips'
 * mutes, levels, fades and dissolves as they play): a frame is "speech" if
 * its loudest sample is over the threshold. Runs of speech closer than
 * HOLD are joined, so the music doesn't bob up between words; around each
 * run the music falls over RAMP before it and rises over RAMP after it.
 * The sound's own keyframes are replaced (one undo). A run of more keys
 * than RE_VKEYS allows: the closest runs joined until they fit.
 *
 * Part of riscos-reeledit. GPL version 2 or later.
 */
#include "project_internal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define HOLD 0.6 /* s: gaps in the speech shorter than this are kept down */
#define RAMP 0.3 /* s: the music's fall and rise */

int re_project_v1_levels(re_project *p, int from, int n, float *db)
{
    if (!p->v1 || n <= 0)
        return -1;
    mlt_producer v1 = MLT_PLAYLIST_PRODUCER(p->v1);
    mlt_position was = mlt_producer_position(v1);
    double fps = mlt_profile_fps(p->profile);
    for (int k = 0; k < n; k++) {
        int f = from + k;
        db[k] = -96;
        mlt_frame fr = NULL;
        mlt_producer_seek(v1, f);
        if (mlt_service_get_frame(MLT_PRODUCER_SERVICE(v1), &fr, 0) || !fr)
            continue;
        mlt_audio_format fmt = mlt_audio_s16;
        int freq = 48000, ch = 2, samples = mlt_audio_calculate_frame_samples(fps, freq, f);
        int16_t *buf = NULL;
        if (!mlt_frame_get_audio(fr, (void **) &buf, &fmt, &freq, &ch, &samples) && buf && fmt == mlt_audio_s16) {
            int peak = 0;
            for (int i = 0; i < samples * ch; i++) {
                int v = abs(buf[i]);
                peak = v > peak ? v : peak;
            }
            db[k] = peak > 0 ? (float) (20 * log10(peak / 32767.0)) : -96;
        }
        mlt_frame_close(fr);
    }
    mlt_producer_seek(v1, was);
    return 0;
}

int re_project_duck(re_project *p, int track, int i, int duck_db, int threshold_db)
{
    re_audio au;
    if (re_project_audio(p, track, i, &au) || au.length <= 0)
        return -1;
    float *db = malloc(sizeof(float) * (size_t) au.length);
    if (!db || re_project_v1_levels(p, au.start, au.length, db)) {
        free(db);
        return -1;
    }
    double fps = re_project_fps(p);
    int hold = (int) lround(HOLD * fps), ramp = (int) lround(RAMP * fps);
    /* the runs of speech, joined across short gaps */
    int (*run)[2] = malloc(sizeof(int[2]) * (size_t) (au.length / 2 + 1)), runs = 0;
    for (int f = 0; run && f < au.length;) {
        if (db[f] < threshold_db) {
            f++;
            continue;
        }
        int a = f;
        while (f < au.length && db[f] >= threshold_db)
            f++;
        if (runs && a - run[runs - 1][1] < hold)
            run[runs - 1][1] = f;
        else
            run[runs][0] = a, run[runs][1] = f, runs++;
    }
    free(db);
    if (!run)
        return -1;
    while (runs * 4 > RE_VKEYS) { /* (too many keys: the closest two joined) */
        int best = 1;
        for (int k = 2; k < runs; k++)
            if (run[k][0] - run[k - 1][1] < run[best][0] - run[best - 1][1])
                best = k;
        run[best - 1][1] = run[best][1];
        memmove(run + best, run + best + 1, sizeof(int[2]) * (size_t) (runs - best - 1));
        runs--;
    }
    int base = au.volume, low = base + duck_db < -60 ? -60 : base + duck_db, outer = p->in_edit;
    if (!outer) /* (one undo; within another's edit, part of it) */
        re_project_begin(p);
    re_project_vkeys_clear(p, RE_SOUND_AUDIO, track, i);
    for (int k = 0; k < runs; k++) {
        int a = run[k][0], b = run[k][1] - 1;
        if (a - ramp > 0 && (k == 0 || a - ramp > run[k - 1][1] - 1 + ramp))
            re_project_vkey_set(p, RE_SOUND_AUDIO, track, i, a - ramp, base);
        re_project_vkey_set(p, RE_SOUND_AUDIO, track, i, a, low);
        re_project_vkey_set(p, RE_SOUND_AUDIO, track, i, b, low);
        if (b + ramp < au.length && (k == runs - 1 || b + ramp < run[k + 1][0] - ramp))
            re_project_vkey_set(p, RE_SOUND_AUDIO, track, i, b + ramp, base);
    }
    if (runs && run[0][0] > 0 && run[0][0] - ramp <= 0) /* (speech from the start: down from the start) */
        re_project_vkey_set(p, RE_SOUND_AUDIO, track, i, 0, low);
    if (!outer)
        re_project_end(p);
    free(run);
    return runs;
}

int re_project_duck_all(re_project *p, int duck_db, int threshold_db)
{
    int done = 0;
    re_project_begin(p);
    for (int t = 0; t < re_project_audio_tracks(p); t++)
        for (int i = 0; i < re_project_audio_count(p, t); i++)
            if (re_project_duck(p, t, i, duck_db, threshold_db) > 0)
                done++;
    re_project_end(p);
    return done;
}
