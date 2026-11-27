/* subtitles.c - subtitles (project.h): an .srt or .vtt file's lines made
 * into titles on the titles track, each shown for its time.
 *
 * SubRip (.srt): numbered cues, "00:00:01,500 --> 00:00:04,000", then the
 * cue's lines and a blank line. WebVTT (.vtt): the same with '.' before the
 * milliseconds, a "WEBVTT" header, hours optional, cue settings after the
 * times ignored, NOTE and STYLE blocks skipped. Tags (<i>, <b>, <font ...>,
 * {\an8}) are taken out, the common entities (&amp; &lt; &gt; &nbsp;) put
 * back, and UTF-8 is turned into Latin-1 for RISC OS's fonts (a character
 * Latin-1 hasn't got: '?'). A file in Latin-1 already (not valid UTF-8) is
 * taken as it is.
 *
 * Each cue becomes a title (re_project_title_add) from the given look, at
 * its start frame for its length: a cue that would run into the next one is
 * cut short to its start; one past the project's end, or where something is
 * already on the titles track, is left out (counted). All in one undo.
 *
 * Written back (re_project_subtitles_write): every title, V2's and the
 * titles track's, as a SubRip cue at its time, in UTF-8, so a video put on
 * the web can have its subtitles as a file beside it.
 *
 * Part of riscos-reeledit. GPL version 2 or later.
 */
#include "project.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* A time "[h:]mm:ss[,.]mmm" at s: seconds, *end after it; -1 if not one */
static double time_at(const char *s, const char **end)
{
    int part[3], n = 0;
    while (n < 3) {
        if (!isdigit((unsigned char) *s))
            return -1;
        part[n++] = (int) strtol(s, (char **) &s, 10);
        if (*s != ':')
            break;
        s++;
    }
    if (n < 2 || (*s != ',' && *s != '.'))
        return -1;
    s++;
    if (!isdigit((unsigned char) *s))
        return -1;
    int ms = 0, digits = 0;
    while (isdigit((unsigned char) *s)) {
        if (digits < 3)
            ms = ms * 10 + (*s - '0'), digits++;
        s++;
    }
    while (digits < 3)
        ms *= 10, digits++;
    *end = s;
    double h = n == 3 ? part[0] : 0, m = part[n - 2], sec = part[n - 1];
    return h * 3600 + m * 60 + sec + ms / 1000.0;
}

/* Is the whole text valid UTF-8 (with something past ASCII)? */
static int is_utf8(const unsigned char *s, size_t n)
{
    for (size_t i = 0; i < n;) {
        unsigned char c = s[i];
        int more = c < 0x80 ? 0 : (c & 0xE0) == 0xC0 ? 1 : (c & 0xF0) == 0xE0 ? 2 : (c & 0xF8) == 0xF0 ? 3 : -1;
        if (more < 0 || i + more >= n + (more ? 0 : 1))
            return 0;
        for (int k = 1; k <= more; k++)
            if ((s[i + k] & 0xC0) != 0x80)
                return 0;
        i += more + 1;
    }
    return 1;
}

/* One cue's text cleaned (tags out, entities in, UTF-8 to Latin-1), in place */
static void clean(char *t, int utf8)
{
    char *o = t;
    for (const char *s = t; *s;) {
        unsigned char c = (unsigned char) *s;
        if (c == '<') { /* (a tag) */
            const char *e = strchr(s, '>');
            if (e) {
                s = e + 1;
                continue;
            }
        }
        if (c == '{' && s[1] == '\\') { /* (an ASS override, {\an8}) */
            const char *e = strchr(s, '}');
            if (e) {
                s = e + 1;
                continue;
            }
        }
        if (c == '&') {
            static const struct { const char *name; char c; } ENT[] = {
                {"&amp;", '&'}, {"&lt;", '<'}, {"&gt;", '>'}, {"&nbsp;", ' '}, {"&quot;", '"'}, {"&#39;", '\''}};
            int found = 0;
            for (size_t k = 0; k < sizeof(ENT) / sizeof(ENT[0]) && !found; k++)
                if (!strncmp(s, ENT[k].name, strlen(ENT[k].name))) {
                    *o++ = ENT[k].c;
                    s += strlen(ENT[k].name);
                    found = 1;
                }
            if (found)
                continue;
        }
        if (utf8 && c >= 0x80) {
            unsigned cp;
            int more = (c & 0xE0) == 0xC0 ? 1 : (c & 0xF0) == 0xE0 ? 2 : 3;
            cp = c & (more == 1 ? 0x1F : more == 2 ? 0x0F : 0x07);
            for (int k = 1; k <= more && s[k]; k++)
                cp = (cp << 6) | ((unsigned char) s[k] & 0x3F);
            s += more + 1;
            if (cp == 0x2019 || cp == 0x2018)
                *o++ = '\'';
            else if (cp == 0x201C || cp == 0x201D)
                *o++ = '"';
            else if (cp == 0x2013 || cp == 0x2014)
                *o++ = '-';
            else if (cp == 0x2026) {
                *o++ = '.', *o++ = '.', *o++ = '.';
            } else
                *o++ = (char) (cp < 0x100 ? cp : '?');
            continue;
        }
        *o++ = *s++;
    }
    *o = 0;
    /* (no blank lines at the ends) */
    while (o > t && (o[-1] == '\n' || o[-1] == ' '))
        *--o = 0;
}

int re_subtitles_read(const char *file, re_cue **cues)
{
    *cues = NULL;
    FILE *f = fopen(file, "rb");
    if (!f)
        return -1;
    size_t cap = 1 << 16, n = 0;
    char *all = malloc(cap + 1);
    size_t got;
    while (all && (got = fread(all + n, 1, cap - n, f)) > 0) {
        n += got;
        if (n == cap && cap < (8u << 20)) {
            char *more = realloc(all, cap * 2 + 1);
            if (!more)
                break;
            all = more;
            cap *= 2;
        }
    }
    fclose(f);
    if (!all)
        return -1;
    all[n] = 0;
    const char *s = all;
    if (n >= 3 && !memcmp(s, "\xEF\xBB\xBF", 3)) /* (a UTF-8 BOM) */
        s += 3;
    int utf8 = is_utf8((const unsigned char *) s, strlen(s));
    int count = 0, room = 0;
    re_cue *list = NULL;
    while (*s) {
        /* a line */
        const char *e = s;
        while (*e && *e != '\n' && *e != '\r')
            e++;
        const char *arrow = strstr(s, "-->");
        const char *t0 = s;
        double a, b;
        const char *after;
        while (*t0 == ' ' || *t0 == '\t')
            t0++;
        if (arrow && arrow < e && (a = time_at(t0, &after)) >= 0 && after <= arrow) {
            const char *t1 = arrow + 3;
            while (*t1 == ' ' || *t1 == '\t')
                t1++;
            b = time_at(t1, &after);
            s = *e == '\r' && e[1] == '\n' ? e + 2 : *e ? e + 1 : e;
            /* the cue's lines, up to a blank line */
            char text[512];
            size_t tl = 0;
            while (*s) {
                const char *le = s;
                while (*le && *le != '\n' && *le != '\r')
                    le++;
                if (le == s)
                    break;
                size_t len = (size_t) (le - s);
                if (tl && tl + 1 < sizeof(text))
                    text[tl++] = '\n';
                if (tl + len >= sizeof(text))
                    len = sizeof(text) - 1 - tl;
                memcpy(text + tl, s, len);
                tl += len;
                s = *le == '\r' && le[1] == '\n' ? le + 2 : *le ? le + 1 : le;
            }
            text[tl] = 0;
            clean(text, utf8);
            if (b > a && text[0]) {
                if (count == room) {
                    room = room ? room * 2 : 64;
                    re_cue *more = realloc(list, sizeof(re_cue) * (size_t) room);
                    if (!more)
                        break;
                    list = more;
                }
                list[count].start = a;
                list[count].end = b;
                snprintf(list[count].text, sizeof(list[count].text), "%s", text);
                count++;
            }
            continue;
        }
        s = *e == '\r' && e[1] == '\n' ? e + 2 : *e ? e + 1 : e;
    }
    free(all);
    for (int i = 1; i < count; i++) /* (by start: a file needn't be in order) */
        for (int j = i; j > 0 && list[j - 1].start > list[j].start; j--) {
            re_cue t = list[j];
            list[j] = list[j - 1];
            list[j - 1] = t;
        }
    *cues = list;
    return count;
}

int re_project_subtitles_add(re_project *p, const char *file, const re_title *look, int *added, int *skipped)
{
    re_cue *cues;
    int n = re_subtitles_read(file, &cues), ok = 0, left = 0;
    if (added)
        *added = 0;
    if (skipped)
        *skipped = 0;
    if (n <= 0) {
        free(cues);
        return n < 0 ? -1 : 0;
    }
    double fps = re_project_fps(p);
    re_project_begin(p);
    for (int i = 0; i < n; i++) {
        int f0 = (int) lround(cues[i].start * fps), f1 = (int) lround(cues[i].end * fps);
        if (i + 1 < n) {
            int next = (int) lround(cues[i + 1].start * fps);
            f1 = f1 > next ? next : f1;
        }
        re_title t = *look;
        snprintf(t.text, sizeof(t.text), "%s", cues[i].text);
        if (f1 > f0 && re_project_title_add(p, &t, f0, f1 - f0) >= 0)
            ok++;
        else
            left++;
    }
    re_project_end(p);
    free(cues);
    if (added)
        *added = ok;
    if (skipped)
        *skipped = left;
    return ok;
}

/* A time as SubRip writes it */
static void srt_time(FILE *f, double t)
{
    long ms = lround(t * 1000);
    fprintf(f, "%02ld:%02ld:%02ld,%03ld", ms / 3600000, ms / 60000 % 60, ms / 1000 % 60, ms % 1000);
}

int re_project_subtitles_write(re_project *p, const char *file)
{
    int n = re_project_overlays(p), count = 0;
    int *order = n > 0 ? malloc(sizeof(int) * (size_t) n) : NULL;
    for (int i = 0; i < n && order; i++) {
        re_overlay o;
        if (!re_project_overlay(p, i, &o) && o.title)
            order[count++] = i;
    }
    if (!count) {
        free(order);
        return 0;
    }
    FILE *f = fopen(file, "wb");
    if (!f) {
        free(order);
        return -1;
    }
    /* by start (V2's titles and V3's each come in order; together, not) */
    for (int i = 1; i < count; i++)
        for (int j = i; j > 0; j--) {
            re_overlay a, b;
            re_project_overlay(p, order[j - 1], &a);
            re_project_overlay(p, order[j], &b);
            if (a.start <= b.start)
                break;
            int t = order[j];
            order[j] = order[j - 1];
            order[j - 1] = t;
        }
    double fps = re_project_fps(p);
    for (int k = 0; k < count; k++) {
        re_overlay o;
        re_title t;
        re_project_overlay(p, order[k], &o);
        if (re_project_title(p, order[k], &t))
            continue;
        fprintf(f, "%d\r\n", k + 1);
        srt_time(f, o.start / fps);
        fputs(" --> ", f);
        srt_time(f, (o.start + o.length) / fps);
        fputs("\r\n", f);
        /* (Latin-1 to UTF-8; a line on its own line) */
        for (const unsigned char *s = (const unsigned char *) t.text; *s; s++) {
            if (*s == '\n')
                fputs("\r\n", f);
            else if (*s < 0x80)
                fputc(*s, f);
            else
                fputc(0xC0 | (*s >> 6), f), fputc(0x80 | (*s & 0x3F), f);
        }
        fputs("\r\n\r\n", f);
    }
    free(order);
    return fclose(f) ? -1 : count;
}
