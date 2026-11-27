/* markers.c - markers (project.h): named places on the project's timeline,
 * to find your way about a long project (the start of each scene, a beat
 * to cut on).
 *
 * They're the tractor's properties, as Shotcut keeps its markers:
 * shotcut:markers.N.text, .start and .end (frames: a marker is one frame
 * here, so end is start), .color; N from 0, in the order of their frames.
 * So they're saved with the project, and undone and redone with the rest
 * of it (the undo snapshots keep the tractor's "shotcut:" properties).
 *
 * A marker marks a time, not a clip: edits that move clips don't move it.
 * Each frame has at most one; adding one where there is one renames it.
 *
 * Part of riscos-reeledit. GPL version 2 or later.
 */
#include "project_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define COLOUR "#f0a000"

static mlt_properties props(re_project *p)
{
    return p->tractor ? MLT_PRODUCER_PROPERTIES(MLT_TRACTOR_PRODUCER(p->tractor)) : NULL;
}

/* All of them, read and sorted by frame: how many (*all malloc'd) */
static int read_all(re_project *p, re_marker **all)
{
    mlt_properties pp = props(p);
    char k[64];
    int n = 0;
    *all = NULL;
    for (int i = 0; pp && i < RE_MARKERS_MAX; i++) {
        snprintf(k, sizeof(k), "shotcut:markers.%d.start", i);
        const char *start = mlt_properties_get(pp, k);
        if (!start)
            break;
        re_marker *more = realloc(*all, sizeof(re_marker) * (n + 1));
        if (!more)
            break;
        *all = more;
        snprintf(k, sizeof(k), "shotcut:markers.%d.text", i);
        const char *t = mlt_properties_get(pp, k);
        (*all)[n].frame = atoi(start);
        snprintf((*all)[n].text, sizeof((*all)[n].text), "%s", t ? t : "");
        n++;
    }
    for (int i = 1; i < n; i++) /* (by frame: few, so an insertion sort) */
        for (int j = i; j > 0 && (*all)[j - 1].frame > (*all)[j].frame; j--) {
            re_marker t = (*all)[j];
            (*all)[j] = (*all)[j - 1];
            (*all)[j - 1] = t;
        }
    return n;
}

/* Written back (was: how many there were) */
static void put_all(re_project *p, const re_marker *all, int n, int was)
{
    mlt_properties pp = props(p);
    char k[64], v[16];
    for (int i = 0; i < was; i++) {
        static const char *const FIELDS[4] = {"text", "start", "end", "color"};
        for (int f = 0; f < 4; f++) {
            snprintf(k, sizeof(k), "shotcut:markers.%d.%s", i, FIELDS[f]);
            mlt_properties_clear(pp, k);
        }
    }
    for (int i = 0; i < n; i++) {
        snprintf(v, sizeof(v), "%d", all[i].frame);
        snprintf(k, sizeof(k), "shotcut:markers.%d.text", i);
        mlt_properties_set(pp, k, all[i].text);
        snprintf(k, sizeof(k), "shotcut:markers.%d.start", i);
        mlt_properties_set(pp, k, v);
        snprintf(k, sizeof(k), "shotcut:markers.%d.end", i);
        mlt_properties_set(pp, k, v);
        snprintf(k, sizeof(k), "shotcut:markers.%d.color", i);
        mlt_properties_set(pp, k, COLOUR);
    }
}

/* Written back, an edit: undoable */
static void write_all(re_project *p, const re_marker *all, int n, int was)
{
    rp_checkpoint(p);
    put_all(p, all, n, was);
    p->state = ++p->next_state;
    p->changes++;
}

void rp_markers_write(re_project *p, re_marker *all, int n)
{
    for (int i = 1; i < n; i++)
        for (int j = i; j > 0 && all[j - 1].frame > all[j].frame; j--) {
            re_marker t = all[j];
            all[j] = all[j - 1];
            all[j - 1] = t;
        }
    put_all(p, all, n, n);
}

int re_project_markers(re_project *p)
{
    re_marker *all;
    int n = read_all(p, &all);
    free(all);
    return n;
}

int re_project_marker(re_project *p, int i, re_marker *m)
{
    re_marker *all;
    int n = read_all(p, &all), r = -1;
    if (i >= 0 && i < n) {
        *m = all[i];
        r = 0;
    }
    free(all);
    return r;
}

int re_project_marker_at(re_project *p, int frame)
{
    re_marker *all;
    int n = read_all(p, &all), r = -1;
    for (int i = 0; i < n && r < 0; i++)
        if (all[i].frame == frame)
            r = i;
    free(all);
    return r;
}

int re_project_marker_add(re_project *p, int frame, const char *text)
{
    if (!p->tractor || frame < 0)
        return -1;
    re_marker *all;
    int n = read_all(p, &all), at = -1;
    for (int i = 0; i < n; i++)
        if (all[i].frame == frame)
            at = i;
    if (at < 0) {
        if (n >= RE_MARKERS_MAX) {
            free(all);
            return -1;
        }
        re_marker *more = realloc(all, sizeof(re_marker) * (n + 1));
        if (!more) {
            free(all);
            return -1;
        }
        all = more;
        for (at = n; at > 0 && all[at - 1].frame > frame; at--)
            all[at] = all[at - 1];
        all[at].frame = frame;
        n++;
    }
    snprintf(all[at].text, sizeof(all[at].text), "%s", text ? text : "");
    write_all(p, all, n, n); /* (as many cleared as there now are: all the old ones) */
    free(all);
    return at;
}

int re_project_marker_rename(re_project *p, int i, const char *text)
{
    re_marker *all;
    int n = read_all(p, &all);
    if (i < 0 || i >= n || !strcmp(all[i].text, text ? text : "")) {
        free(all);
        return -1;
    }
    snprintf(all[i].text, sizeof(all[i].text), "%s", text ? text : "");
    write_all(p, all, n, n);
    free(all);
    return 0;
}

int re_project_marker_remove(re_project *p, int i)
{
    re_marker *all;
    int n = read_all(p, &all);
    if (i < 0 || i >= n) {
        free(all);
        return -1;
    }
    memmove(all + i, all + i + 1, sizeof(re_marker) * (n - i - 1));
    write_all(p, all, n - 1, n);
    free(all);
    return 0;
}

int re_project_marker_next(re_project *p, int frame, int dir)
{
    re_marker *all;
    int n = read_all(p, &all), r = -1;
    for (int i = 0; i < n; i++) {
        int f = all[i].frame;
        if (dir > 0 && f > frame && (r < 0 || f < r))
            r = f;
        if (dir < 0 && f < frame && f > r)
            r = f;
    }
    free(all);
    return r;
}
