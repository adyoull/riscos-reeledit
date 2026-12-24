/* mwc.c - FFmpeg's software video encoders and decoders on MWC's cores (mwc.h).
 *
 * ReelEdit's own work stays on the core it starts on (core 0): MLT is built
 * without threads, and the VideoCore's decoders and encoder must be called
 * there (every call enters SVC). An export's slowest part, when the
 * VideoCore's encoder isn't used, is libx264 on the ARM. With MWC loaded,
 * mwcwrap.c opens each software video encoder with its threads sent to the
 * other cores (UnixLib's pthread_mwc_default_np, only around the open, when
 * the encoder makes its threads) and as many threads as there are cores.
 * In the children (exports, render previews, proxies: re_mwc_children) a
 * software video decoder gets the same, as frame threads: it decodes what
 * the hardware refuses (other codecs, a second video at once), and
 * everything after the VideoCore's encoder has stopped. The editor's own
 * decoders (thumbnails) stay as they were.
 *
 * Without MWC, or with ReelEdit$MWC set to 0, nothing changes: one thread,
 * on this core, as before (MWC's rule: a program must still work on one
 * core). MWC isn't needed at start, and nothing here fails without it.
 *
 * Part of riscos-reeledit. GPL version 2 or later.
 */
#include "mwc.h"

#include <framework/mlt_slices.h>
#include <libavcodec/avcodec.h>
#include <sched.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define MOST 8 /* (threads at most: x264 gains little past the cores) */

int re_mwc_cores(void)
{
    const char *level = getenv("MWC$Level"), *own = getenv("ReelEdit$MWC");
    if (!level || !*level || (own && !strcmp(own, "0")) || !pthread_mwc_default_np)
        return 0;
    /* MWC$Cores: the cores, this one included. UnixLib's sysconf counts the workers only once the program
       has asked for MWC (pthread_mwc_default_np or UnixLib$MWC), so it says 1 here: found on the Pi, where
       test86 ran libx264 with one thread. Without MWC$Cores (an older MWC), ask sysconf with MWC asked for. */
    const char *cores = getenv("MWC$Cores");
    long n = cores ? strtol(cores, NULL, 10) : 0;
    if (n < 1 && pthread_mwc_default_np(1) == 0) {
        n = sysconf(_SC_NPROCESSORS_ONLN);
        pthread_mwc_default_np(0);
    }
    if (n < 2)
        return 0;
    return n > MOST ? MOST : (int) n;
}

static int children;

void re_mwc_children(int on)
{
    children = on;
}

int re_mwc_hardware(const AVCodec *codec)
{
    return (codec->capabilities & AV_CODEC_CAP_HARDWARE) || strstr(codec->name, "vchiq")
           || strstr(codec->name, "reelhw") || strstr(codec->name, "hwdec");
}

int re_mwc_threads_for(const AVCodec *codec)
{
    if (!codec || codec->type != AVMEDIA_TYPE_VIDEO || re_mwc_hardware(codec))
        return 0; /* (the hardware's codecs: on this core, every call enters SVC) */
    if (!av_codec_is_encoder(codec)
        && (!children || !(codec->capabilities & (AV_CODEC_CAP_FRAME_THREADS | AV_CODEC_CAP_SLICE_THREADS))))
        return 0;
    return re_mwc_cores();
}

static struct {
    int threads;
    char name[32];
} last;

int re_mwc_encoder_threads(const char **name)
{
    if (name)
        *name = last.name;
    return last.threads;
}

static int decoders;

int re_mwc_decoders(void)
{
    return decoders;
}

void re_mwc_forget(void)
{
    last.threads = 0;
    last.name[0] = 0;
}

void re_mwc_forget_decoders(void)
{
    decoders = 0;
}

void re_mwc_note_decoder(void)
{
    decoders++;
}

void re_mwc_note(const char *name, int threads)
{
    last.threads = threads;
    strncpy(last.name, name ? name : "", sizeof(last.name) - 1);
    last.name[sizeof(last.name) - 1] = 0;
}

/* ---- MLT's slices ---------------------------------------------------- */

static int slice_threads;

static void on_a_worker(void *attr)
{
    pthread_attr_setmwc_np((pthread_attr_t *) attr, 1);
}

static int named, raised;

/* Each worker, just made (patches/mlt 0028): named for !Cores (UnixLib 5.0.3.17 on: 15 characters at most),
   and with MWC's priorities (level 16 on, and only once a worker is made: so here) a step above normal, +4:
   the frame's thread waits for its slices, so they go before the encoder's threads, which run ahead on their
   own. Without them (no MWC, an older one, one core) the range is 0 .. 0 and nothing's asked; a refusal leaves
   the thread as it was. ReelEdit$MWCPriority 0: no priority. */
static void made(void *thread)
{
    pthread_t t = *(pthread_t *) thread;
    if (pthread_setname_np && !pthread_setname_np(t, "MLT slices"))
        named++;
    const char *own = getenv("ReelEdit$MWCPriority");
    if ((own && !strcmp(own, "0")) || sched_get_priority_max(SCHED_OTHER) < RE_MWC_SLICE_PRIORITY)
        return;
    struct sched_param sp = {0};
    sp.sched_priority = RE_MWC_SLICE_PRIORITY;
    if (!pthread_setschedparam(t, SCHED_OTHER, &sp))
        raised++;
}

int re_mwc_slices_made(void)
{
    return slice_threads;
}

int re_mwc_slices_named(int *prioritised)
{
    if (prioritised)
        *prioritised = raised;
    return named;
}

void re_mwc_slices_end(void)
{
    if (slice_threads) {
        mlt_slices_set_workers(0, NULL); /* (joined: no thread of ours outlives the program) */
        slice_threads = 0;
    }
}

int re_mwc_slices(void)
{
    static int at_exit;
    if (slice_threads)
        return slice_threads;
    int n = re_mwc_cores();
    if (n < 2 || !pthread_attr_setmwc_np)
        return 0;
    named = raised = 0;
    mlt_slices_set_worker_made(made);
    mlt_slices_set_workers(n - 1, on_a_worker);
    slice_threads = mlt_slices_count_normal() - 1; /* (made: the caller is the other) */
    if (!at_exit)
        at_exit = !atexit(re_mwc_slices_end);
    return slice_threads;
}
