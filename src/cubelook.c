/* cubelook.c - a clip's colour LUT (project.h): a .cube file's colours on
 * its picture.
 *
 * As Shotcut's "LUT (3D)": MLT's "avfilter.lut3d" on the clip's cut, av.file
 * the file, shotcut:filter "lut3d", so either opens the other's; ours also
 * has reeledit_strength (%, 100 if not there). The filter is cube.c's.
 *
 * Kept as a clip's colour is (splits, speed, copy and paste); a dissolve's
 * ends given their clips' (rp_fit_lut).
 *
 * Part of riscos-reeledit. GPL version 2 or later.
 */
#include "project_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NAME "lut3d"

int rp_cut_lut(mlt_producer cut, char *file, int size, int *strength)
{
    if (size > 0)
        file[0] = 0;
    *strength = 100;
    mlt_filter f = cut ? rp_cut_filter(cut, NAME) : NULL;
    const char *av = f ? mlt_properties_get(MLT_FILTER_PROPERTIES(f), "av.file") : NULL;
    if (!av || !*av)
        return 0;
    snprintf(file, (size_t) size, "%s", av);
    const char *st = mlt_properties_get(MLT_FILTER_PROPERTIES(f), "reeledit_strength");
    if (st) {
        int s = atoi(st);
        *strength = s < 0 ? 0 : s > 100 ? 100 : s;
    }
    return 1;
}

void rp_cut_set_lut(re_project *p, mlt_producer cut, const char *file, int strength)
{
    mlt_service s = MLT_PRODUCER_SERVICE(cut);
    mlt_filter f = rp_cut_filter(cut, NAME);
    if (!file || !*file) {
        if (f)
            mlt_service_detach(s, f);
        return;
    }
    char now[1024];
    int st;
    strength = strength < 0 ? 0 : strength > 100 ? 100 : strength;
    if (rp_cut_lut(cut, now, sizeof(now), &st) && !strcmp(now, file) && st == strength)
        return;
    if (!f) {
        f = mlt_factory_filter(re_project_profile(p), "avfilter.lut3d", NULL);
        if (!f)
            return;
        mlt_properties_set(MLT_FILTER_PROPERTIES(f), "shotcut:filter", NAME);
        mlt_properties_set(MLT_FILTER_PROPERTIES(f), "av.interp", "tetrahedral"); /* (Shotcut's; ours is trilinear) */
        mlt_service_attach(s, f);
        mlt_filter_close(f);
    }
    mlt_properties fp = MLT_FILTER_PROPERTIES(f);
    mlt_properties_set(fp, "av.file", file);
    mlt_properties_set_int(fp, "reeledit_strength", strength);
}

void rp_fit_lut(re_project *p)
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
            if (!end || !mlt_producer_is_cut(end))
                continue;
            char file[1024];
            int st;
            rp_cut_lut(rp_is_clip(p, clip) ? mlt_playlist_get_clip(p->v1, clip) : NULL, file, sizeof(file), &st);
            rp_cut_set_lut(p, end, file, st);
        }
    }
}

int re_project_lut(re_project *p, int item, char *file, int size, int *strength)
{
    if (!rp_is_clip(p, item)) {
        if (size > 0)
            file[0] = 0;
        *strength = 100;
        return -1;
    }
    rp_cut_lut(mlt_playlist_get_clip(p->v1, item), file, size, strength);
    return 0;
}

int re_project_set_lut(re_project *p, int item, const char *file, int strength)
{
    char now[1024];
    int st;
    strength = strength < 0 ? 0 : strength > 100 ? 100 : strength;
    if (re_project_lut(p, item, now, sizeof(now), &st))
        return 0;
    if (!strcmp(now, file ? file : "") && (!*now || st == strength))
        return 0;
    if (!p->in_edit)
        rp_checkpoint(p);
    rp_cut_set_lut(p, mlt_playlist_get_clip(p->v1, item), file, strength);
    rp_changed(p);
    return 1;
}
