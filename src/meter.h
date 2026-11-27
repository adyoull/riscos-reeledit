/* meter.h - sound levels for meters (meter.c).
 *
 * Part of riscos-reeledit. GPL version 2 or later.
 */
#ifndef RE_METER_H
#define RE_METER_H
#include <stdint.h>

#define RE_METER_RING 64
#define RE_METER_FLOOR (-48.0) /* dB: the meters' bottom */
#define RE_METER_FALL 24.0     /* dB a second: how fast a level shown falls */

typedef struct
{
    long long start; /* (sample frames into the stream) */
    int frames;
    int peak[2];
} re_meter_piece;

typedef struct
{
    re_meter_piece ring[RE_METER_RING];
    int head, count;
    long long total;  /* sample frames added */
    double shown[2];  /* dB, as last shown */
} re_meter;

/* Emptied (a seek, a stop) */
void re_meter_clear(re_meter *m);
/* Sound added to the queue (interleaved; mono shown on both) */
void re_meter_add(re_meter *m, const int16_t *samples, int frames, int channels);
/* The levels (dB, RE_METER_FLOOR..0) of the sound at played (sample frames
   into the stream), dt seconds after they were last asked for */
void re_meter_level(re_meter *m, long long played, double dt, double *l, double *r);
double re_meter_db(int peak);

#endif
