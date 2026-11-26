/* marks.c - in and out marks on the Timeline (app.h), as every editor has
 * them: a stretch of the project to play, or to take out.
 *
 *   I, O                 the in or out mark at the playhead (the out mark's
 *                        frame is the last one in the stretch)
 *   Shift-I, Shift-O     the playhead to the mark
 *   Return               play from in to out, stopping on the out mark
 *   ' (Extract)          the stretch taken out, what follows moving up
 *   ; (Lift)             the stretch taken out, a gap left
 *   Play > Clear the marks
 * Also in the Play and Edit menus. The marks aren't part of the project
 * (not saved, not undone); after an edit they're kept within it.
 * The Timeline draws the stretch on its ruler (timeline.c). With a source
 * clip in the Viewer, I and O mark the source instead (viewer.c).
 *
 * Markers (markers.c), named places in the project, saved with it:
 *   M                    a marker at the playhead ("Marker 3"), or the one
 *                        there taken away
 *   [ and ]              the playhead to the marker before or after it
 *   Play > Marker's name the one at the playhead renamed (a writable item)
 * The Timeline draws them on its ruler, with their names, and snaps to
 * them.
 *
 * Part of riscos-reeledit. GPL version 2 or later.
 */
#include "app.h"

#include <stdio.h>

static void changed(void)
{
    tl_edited(); /* (the ruler drawn again) */
}

void mk_set(int out)
{
    if (app_source_mode()) { /* (a source in the Viewer: its marks) */
        app_source_mark(out);
        return;
    }
    if (!A.proj || re_project_length(A.proj) <= 0)
        return;
    int f = app_position();
    if (out) {
        A.mark_out = f;
        if (A.mark_in > f)
            A.mark_in = -1; /* (an in mark after the out: gone) */
    } else {
        A.mark_in = f;
        if (A.mark_out >= 0 && A.mark_out < f)
            A.mark_out = -1;
    }
    app_log("mark %s at %d", out ? "out" : "in", f);
    changed();
}

void mk_go(int out)
{
    int f = out ? A.mark_out : A.mark_in;
    if (A.proj && f >= 0)
        app_seek(f);
}

/* The stretch marked: from the in mark (or the start) to the out mark (or
   the end). 0 if there are no marks. */
static int stretch(int *in, int *out)
{
    if (!A.proj || (A.mark_in < 0 && A.mark_out < 0))
        return 0;
    *in = A.mark_in >= 0 ? A.mark_in : 0;
    *out = A.mark_out >= 0 ? A.mark_out : re_project_length(A.proj) - 1;
    return *out >= *in;
}

void mk_play(void)
{
    int in, out;
    if (!A.e || !stretch(&in, &out))
        return;
    app_seek(in);
    app_set_speed(1);
    re_engine_play_to(A.e, out);
    app_log("playing the marks, %d to %d", in, out);
}

void mk_clear(void)
{
    A.mark_in = A.mark_out = -1;
    changed();
}

void mk_take(int ripple)
{
    int in, out;
    if (!stretch(&in, &out))
        return;
    if (!re_project_remove_range(A.proj, in, out, ripple)) {
        app_report("The marked part can't be taken out: it goes through a dissolve. Delete the dissolve first.");
        return;
    }
    app_log("%s %d to %d", ripple ? "extract" : "lift", in, out);
    A.mark_in = A.mark_out = -1;
    A.sel = -1;
    app_edited();
    app_seek(in);
}

void mk_edited(void)
{
    int n = A.proj ? re_project_length(A.proj) : 0;
    if (A.mark_in >= n)
        A.mark_in = -1;
    if (A.mark_out >= n)
        A.mark_out = n > 0 ? n - 1 : -1;
}

/* ---- markers ---------------------------------------------------------------------------------- */

int mk_marker_here(void)
{
    return A.proj ? re_project_marker_at(A.proj, app_position()) : -1;
}

void mk_marker(void)
{
    if (!A.proj || re_project_length(A.proj) <= 0 || app_source_mode())
        return;
    int f = app_position(), i = re_project_marker_at(A.proj, f);
    if (i >= 0) {
        re_project_marker_remove(A.proj, i);
        app_log("marker at %d removed", f);
    } else {
        char name[32];
        int n = re_project_markers(A.proj) + 1;
        snprintf(name, sizeof(name), "Marker %d", n);
        if (re_project_marker_add(A.proj, f, name) < 0) {
            app_report("No more markers can be added (there are 200).");
            return;
        }
        app_log("marker \"%s\" at %d", name, f);
    }
    app_edited();
}

void mk_marker_go(int dir)
{
    if (!A.proj || app_source_mode())
        return;
    int f = re_project_marker_next(A.proj, app_position(), dir);
    if (f >= 0)
        app_seek(f);
}

void mk_marker_rename(const char *text)
{
    int i = mk_marker_here();
    if (i < 0 || re_project_marker_rename(A.proj, i, text) < 0)
        return;
    app_log("marker %d renamed \"%s\"", i, text);
    app_edited();
}
