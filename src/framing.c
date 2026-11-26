/* framing.c - crop and turn (project.h): a clip's picture with its edges
 * cut off (a microphone at the edge, a black border, a closer shot), or
 * turned (a phone's video filmed on its side; a sloping horizon put
 * straight).
 *
 * A filter on the clip's cut, reframe.c's "reeledit_framing", with left,
 * right, top, bottom (%) and rotate (degrees), marked shotcut:filter
 * reeledit_framing. It's put before a pan and zoom (motion.c's affine), so
 * the motion moves over the cropped picture. Shotcut doesn't know it: a
 * project opened there shows the clip as it was filmed.
 *
 * Kept as a clip's colour is (splits, speed, copy and paste); a dissolve's
 * ends given their clips' (rp_fit_framing), so nothing jumps.
 *
 * Part of riscos-reeledit. GPL version 2 or later.
 */
#include "project_internal.h"

#include <string.h>

#define NAME "reeledit_framing"
#define MOTION "affineSizePosition"

int rp_cut_framing(mlt_producer cut, re_framing *f)
{
    memset(f, 0, sizeof(*f));
    mlt_filter m = cut ? rp_cut_filter(cut, NAME) : NULL;
    if (!m)
        return 0;
    mlt_properties fp = MLT_FILTER_PROPERTIES(m);
    f->left = mlt_properties_get_int(fp, "left");
    f->right = mlt_properties_get_int(fp, "right");
    f->top = mlt_properties_get_int(fp, "top");
    f->bottom = mlt_properties_get_int(fp, "bottom");
    f->rotate = mlt_properties_get_int(fp, "rotate");
    re_framing_clamp(f);
    return 1;
}

/* A filter's place in a service's list, or -1 */
static int index_of(mlt_service s, mlt_filter f)
{
    for (int i = 0; f && i < mlt_service_filter_count(s); i++)
        if (mlt_service_filter(s, i) == f)
            return i;
    return -1;
}

void rp_cut_set_framing(re_project *p, mlt_producer cut, const re_framing *want)
{
    re_framing f = *want, now;
    re_framing_clamp(&f);
    mlt_service s = MLT_PRODUCER_SERVICE(cut);
    mlt_filter m = rp_cut_filter(cut, NAME);
    if (re_framing_none(&f)) {
        if (m)
            mlt_service_detach(s, m);
        return;
    }
    if (rp_cut_framing(cut, &now) && !memcmp(&now, &f, sizeof(f)))
        return;
    if (!m) {
        m = mlt_factory_filter(re_project_profile(p), NAME, NULL);
        if (!m)
            return;
        mlt_properties_set(MLT_FILTER_PROPERTIES(m), "shotcut:filter", NAME);
        mlt_service_attach(s, m);
        mlt_filter_close(m);
        int at = index_of(s, m), motion = index_of(s, rp_cut_filter(cut, MOTION));
        if (motion >= 0 && at > motion) /* (before the pan and zoom: it moves over the cropped picture) */
            mlt_service_move_filter(s, at, motion);
    }
    mlt_properties fp = MLT_FILTER_PROPERTIES(m);
    mlt_properties_set_int(fp, "left", f.left);
    mlt_properties_set_int(fp, "right", f.right);
    mlt_properties_set_int(fp, "top", f.top);
    mlt_properties_set_int(fp, "bottom", f.bottom);
    mlt_properties_set_int(fp, "rotate", f.rotate);
}

void rp_fit_framing(re_project *p)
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
            re_framing want;
            rp_cut_framing(rp_is_clip(p, clip) ? mlt_playlist_get_clip(p->v1, clip) : NULL, &want);
            rp_cut_set_framing(p, end, &want);
        }
    }
}

int re_project_framing(re_project *p, int item, re_framing *f)
{
    if (!rp_is_clip(p, item)) {
        memset(f, 0, sizeof(*f));
        return -1;
    }
    rp_cut_framing(mlt_playlist_get_clip(p->v1, item), f);
    return 0;
}

int re_project_set_framing(re_project *p, int item, const re_framing *f)
{
    re_framing want = *f, now;
    re_framing_clamp(&want);
    if (re_project_framing(p, item, &now) || !memcmp(&now, &want, sizeof(now)))
        return 0;
    if (!p->in_edit)
        rp_checkpoint(p);
    rp_cut_set_framing(p, mlt_playlist_get_clip(p->v1, item), &want);
    rp_changed(p);
    return 1;
}
