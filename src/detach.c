/* detach.c - a clip's sound taken off its picture (project.h): the same
 * part of the same file put on an audio track at the clip's place, with
 * the clip's level, sound fades and sound clean-up, and the clip muted. The
 * sound can then be moved, trimmed or kept running over the next shot (a
 * "split edit"). One undo. Ripple all tracks keeps it in step with V1's
 * edits before it.
 *
 * Part of riscos-reeledit. GPL version 2 or later.
 */
#include "project_internal.h"

int re_project_detach_sound(re_project *p, int item, int *track, int *i)
{
    re_item it;
    if (re_project_item(p, item, &it) || it.gap || it.mix || !it.sound || it.muted || it.countdown)
        return -1;
    mlt_playlist_clip_info info;
    if (mlt_playlist_get_clip_info(p->v1, &info, item) || !info.producer)
        return -1;
    re_sound_fx fx;
    int have_fx = !re_project_sound_fx(p, item, &fx);
    mlt_properties_inc_ref(MLT_PRODUCER_PROPERTIES(info.producer)); /* (rp_audio_put takes it) */
    int k = -1, at = -1;
    re_project_begin(p);
    if (rp_audio_put(p, info.producer, it.in, it.start, it.length, &k, &at) < 0 || at < 0) {
        re_project_end(p);
        return -1;
    }
    if (it.volume)
        re_project_audio_volume(p, k, at, it.volume);
    if (it.sound_fade_in)
        re_project_audio_fade(p, k, at, 0, it.sound_fade_in);
    if (it.sound_fade_out)
        re_project_audio_fade(p, k, at, 1, it.sound_fade_out);
    if (have_fx)
        re_project_audio_set_sound_fx(p, k, at, &fx);
    re_project_mute(p, item, 1);
    re_project_end(p);
    if (track)
        *track = k;
    if (i)
        *i = at;
    return 0;
}
