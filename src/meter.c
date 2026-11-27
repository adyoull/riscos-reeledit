/* meter.c - sound levels for the Viewer's meters (meter.h): the loudest
 * sample of each channel in each piece of sound queued, kept with where it
 * is in the stream, so the level shown is the sound being heard now (the
 * queue is some tenths of a second ahead), held and let fall at 24 dB a
 * second like a desk's meters.
 *
 * Part of riscos-reeledit. GPL version 2 or later.
 */
#include "meter.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

void re_meter_clear(re_meter *m)
{
    memset(m, 0, sizeof(*m));
    m->shown[0] = m->shown[1] = RE_METER_FLOOR;
}

void re_meter_add(re_meter *m, const int16_t *s, int frames, int channels)
{
    int pk[2] = {0, 0};
    for (int i = 0; i < frames; i++)
        for (int c = 0; c < 2; c++) {
            int v = abs(s[i * channels + (channels > 1 ? c : 0)]);
            if (v > pk[c])
                pk[c] = v;
        }
    re_meter_piece *p = &m->ring[m->head];
    m->head = (m->head + 1) % RE_METER_RING;
    if (m->count < RE_METER_RING)
        m->count++;
    p->start = m->total;
    p->frames = frames;
    p->peak[0] = pk[0];
    p->peak[1] = pk[1];
    m->total += frames;
}

double re_meter_db(int peak)
{
    double db = peak > 0 ? 20 * log10(peak / 32767.0) : RE_METER_FLOOR;
    return db < RE_METER_FLOOR ? RE_METER_FLOOR : db;
}

void re_meter_level(re_meter *m, long long played, double dt, double *l, double *r)
{
    int pk[2] = {-1, -1};
    for (int k = 0; k < m->count; k++) {
        const re_meter_piece *p = &m->ring[(m->head - 1 - k + RE_METER_RING) % RE_METER_RING];
        if (played >= p->start && played < p->start + p->frames) {
            pk[0] = p->peak[0];
            pk[1] = p->peak[1];
            break;
        }
    }
    for (int c = 0; c < 2; c++) {
        double now = pk[c] < 0 ? RE_METER_FLOOR : re_meter_db(pk[c]);
        double fallen = m->shown[c] - RE_METER_FALL * (dt > 0 ? dt : 0);
        m->shown[c] = now > fallen ? now : fallen < RE_METER_FLOOR ? RE_METER_FLOOR : fallen;
    }
    *l = m->shown[0];
    *r = m->shown[1];
}
