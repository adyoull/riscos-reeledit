/* slip.c - slip and slide edits on V1 (project.h).
 *
 * A slip keeps a clip where it is and as long as it is, and changes which
 * part of its file it shows: in and out move together, as far as the file
 * goes. A slide keeps the clip's frames and length and moves it along V1:
 * the item before it gets longer (or shorter) at its end, and the one after
 * it shorter (or longer) at its start, by the same, so nothing else moves.
 * Either neighbour can be a gap. Neither is done next to a dissolve, which
 * uses the frames either side of its cut.
 *
 * Part of riscos-reeledit. GPL version 2 or later.
 */
#include "project_internal.h"

int re_project_slip(re_project *p, int item, int delta)
{
    re_item it;
    if (re_project_item(p, item, &it) || it.gap || it.mix || rp_mix_of(p, item - 1) || rp_mix_of(p, item + 1))
        return 0;
    int lo = -it.in, hi = it.source_length > 0 ? it.source_length - 1 - it.out : 0;
    int d = delta < lo ? lo : delta > hi ? hi : delta;
    if (d == 0)
        return 0;
    if (!p->in_edit)
        rp_checkpoint(p);
    if (mlt_playlist_resize_clip(p->v1, item, it.in + d, it.out + d)) {
        if (!p->in_edit)
            rp_no_edit(p);
        return 0;
    }
    rp_changed(p);
    return 1;
}

int re_project_slide(re_project *p, int item, int delta)
{
    re_item a, it, c;
    if (re_project_item(p, item, &it) || it.gap || it.mix || re_project_item(p, item - 1, &a)
        || re_project_item(p, item + 1, &c) || a.mix || c.mix)
        return 0;
    /* (each neighbour keeps a frame at least, and a clip its file's frames) */
    int lo = -(a.length - 1), hi = c.length - 1;
    if (!a.gap && a.source_length > 0 && a.source_length - 1 - a.out < hi)
        hi = a.source_length - 1 - a.out;
    if (!c.gap && -c.in > lo)
        lo = -c.in;
    int d = delta < lo ? lo : delta > hi ? hi : delta;
    if (d == 0)
        return 0;
    if (!p->in_edit)
        rp_checkpoint(p);
    if (a.gap)
        mlt_playlist_resize_clip(p->v1, item - 1, 0, a.length - 1 + d);
    else
        mlt_playlist_resize_clip(p->v1, item - 1, a.in, a.out + d);
    if (c.gap)
        mlt_playlist_resize_clip(p->v1, item + 1, 0, c.length - 1 - d);
    else
        mlt_playlist_resize_clip(p->v1, item + 1, c.in + d, c.out);
    rp_changed(p);
    return 1;
}
