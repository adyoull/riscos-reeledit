/* export.c - a project made into a video file (export.h).
 *
 * The project file is opened as the editor opens it (re_project_open: its
 * pictures, titles, fades and dissolves as they play), and played through
 * MLT's avformat consumer, which with MLT_NO_THREADS makes every frame on
 * this thread and returns at the end (mlt_consumer_start). The size is
 * the consumer's (MLT scales); the frame rate the project's.
 *
 * Video: H.264 by the VideoCore (h264_encvchiq: about three times real time
 * at 1080p on a Pi 4) when asked and FFmpeg has it, at a bit rate from the
 * picture's size (bits a pixel: 0.07, 0.10, 0.15, as !FFmpeg's Convert
 * window); else libx264 (veryfast, rate factor 28, 23, 19); else mpeg4. If
 * a codec makes no video (MLT writes the sound alone when the video codec
 * won't open: the VideoCore's without VCHIQ), the next is tried. Sound:
 * AAC, 48 kHz stereo. MP4, its index at the start (faststart).
 *
 * The sound alone (re_export_settings.format): no video made at all (MLT's
 * consumer told vn), 48 kHz stereo, as a WAV (16-bit PCM) or an MP3
 * (LAME: 128, 192 or 320 kbit/s for the three qualities). It's done when
 * the file has a sound stream and every frame's sound went in.
 *
 * With MWC loaded, libx264 (any software video encoder) runs its threads on
 * the other cores (mwc.c); the export says how many. The decoders, MLT and
 * the VideoCore's encoder stay on this core.
 *
 * MKV: the same video and sound as the MP4, in Matroska. GIF: an animated
 * GIF of the pictures alone (FFmpeg's gif encoder, 256 colours each picture
 * by rgb8; no sound), 480 lines at most unless a size is given, looping.
 *
 * Part of riscos-reeledit. GPL version 2 or later.
 */
#include "export.h"
#include "engine.h"
#include "mwc.h"
#include "project.h"
#include "proxy.h"

#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/log.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* (patches/mlt 0020) */
extern void mlt_avformat_prefer_limit(const char *spec);

static const char *const FORMATS[RE_EXPORT_FORMATS] = {"mp4", "wav", "mp3", "mkv", "gif"};

int re_export_is_sound(int format)
{
    return format == RE_EXPORT_WAV || format == RE_EXPORT_MP3;
}

const char *re_export_format_name(int format)
{
    return FORMATS[format > 0 && format < RE_EXPORT_FORMATS ? format : 0];
}

int re_export_format_of(const char *name)
{
    for (int i = 0; i < RE_EXPORT_FORMATS; i++)
        if (!strcmp(name, FORMATS[i]))
            return i;
    return -1;
}

int re_export_bitrate(int width, int height, double fps, int quality)
{
    static const double BPP[3] = {0.07, 0.10, 0.15};
    double b = BPP[quality < 0 ? 0 : quality > 2 ? 2 : quality] * width * height * (fps > 0 ? fps : 25);
    int k = (int) (b / 50000 + 0.5) * 50000;
    return k < 300000 ? 300000 : k > 20000000 ? 20000000 : k;
}

typedef struct
{
    mlt_producer producer;
    int done, total, stopped;
    void (*progress)(void *ctx, int done, int total);
    int (*stop)(void *ctx);
    void *ctx;
} run;

static char report[200];

/* ---- the encoder watched: it failing stops the try at once ----

   The VideoCore's encoder can fail to start ("Input enable: ENOSPC": its
   memory taken by decoders and another program's encoder) or stop part
   way ("No packet from the VideoCore in 5 s"). MLT's avformat consumer
   then said "error with video encode" for every frame and went on to the
   end, decoding the whole project for nothing and writing no video (an
   export of 9979 frames ran for minutes before it was stopped), and a
   proxy came out short but "made". Its messages (re_export_main gives
   them to child_line) are watched: on the first such line the try is
   stopped, and the next codec tried (libx264 on the ARM). The VideoCore's
   encoder stopping part way ("No packet ...") happens in about one export
   in three on a Pi 4, whatever else is running. It isn't tried again: a
   second encoder in the same program stopped after 18 pictures, and after
   such a stop a new task's start has crashed the machine (2026-11-28). The
   export says so (RE_EXPORT_STALLED), and the editor asks for a restart. */
static struct
{
    run *r;           /* the try being made */
    int failed;
    char why[160];
} W;

int re_export_watch(const char *line)
{
    int bad = strstr(line, "error with video encode") || strstr(line, "error writing video frame")
              || (strstr(line, "encvchiq")
                  && (strstr(line, "ENOSPC") || strstr(line, "ENOMEM") || strstr(line, "No packet from the VideoCore")
                      || strstr(line, "no memory left")));
    if (bad && !W.failed) {
        W.failed = 1;
        const char *b = strrchr(line, ']');
        snprintf(W.why, sizeof(W.why), "%s", b && b[1] ? b + 2 : !strncmp(line, "mlt: ", 5) ? line + 5 : line);
        size_t n = strlen(W.why);
        while (n && (W.why[n - 1] == '\n' || W.why[n - 1] == ' '))
            W.why[--n] = 0;
        if (W.r && W.r->producer)
            mlt_producer_set_speed(W.r->producer, 0); /* (terminate_on_pause: the consumer ends) */
    }
    return W.failed;
}

/* A line of MLT's or FFmpeg's (engine.c's re_engine_messages): said, for
   the editor's log, and watched */
static void child_line(const char *line)
{
    printf("%s\n", line);
    fflush(stdout);
    re_export_watch(line);
}

void re_export_watch_messages(void)
{
    re_engine_messages(child_line);
    re_engine_messages_most(MLT_LOG_WARNING, AV_LOG_WARNING); /* (warnings and errors: the log not filled with chat) */
}

const char *re_export_report(void)
{
    return report;
}

/* Proxies: each frame scaled by the previews' scaler (patches/mlt 0014's,
   halving then bilinear, NEON rows) instead of swscale's general bilinear,
   which at 1080p to 360 lines was half of all a proxy's work on Linux, and
   nearly all of what's left to the ARM when the VideoCore decodes and
   encodes. (Only a yuv420p picture with nothing but its size to change.) */
static mlt_frame fast_process(mlt_filter filter, mlt_frame frame)
{
    (void) filter;
    mlt_properties_set_int(MLT_FRAME_PROPERTIES(frame), "consumer.fast_scale", 1);
    return frame;
}


static void on_show(mlt_properties owner, run *r, mlt_event_data data)
{
    (void) owner;
    (void) data;
    r->done++;
    if (r->progress)
        r->progress(r->ctx, r->done, r->total);
    if (!r->stopped && r->stop && r->stop(r->ctx)) {
        r->stopped = 1;
        mlt_producer_set_speed(r->producer, 0); /* (terminate_on_pause: the consumer ends) */
    }
}

static int has_encoder(const char *name)
{
    return avcodec_find_encoder_by_name(name) != NULL;
}

/* One try with a video codec: frames made (or -1) */
static int encode(re_project *p, const char *out, const re_export_settings *s, const char *vcodec, run *r)
{
    mlt_profile profile = re_project_profile(p);
    mlt_producer prod = re_project_producer(p);
    mlt_consumer c = mlt_factory_consumer(profile, "avformat", out);
    if (!c || !prod)
        return -1;
    mlt_properties cp = MLT_CONSUMER_PROPERTIES(c);
    int h = s->height > 0 && s->height < profile->height ? s->height : profile->height;
    if (s->format == RE_EXPORT_GIF && s->height <= 0 && h > RE_EXPORT_GIF_HEIGHT)
        h = RE_EXPORT_GIF_HEIGHT; /* (a GIF the full size of a film: far too big) */
    int w = (int) ((double) profile->width * h / profile->height + 0.5);
    double dar = (double) profile->display_aspect_num / (profile->display_aspect_den ? profile->display_aspect_den : 1);
    if (dar > 0)
        w = (int) (h * dar + 0.5);
    w &= ~1;
    h &= ~1;
    double fps = (double) profile->frame_rate_num / (profile->frame_rate_den ? profile->frame_rate_den : 1);
    char v[32];
    int q = s->quality < 0 ? 0 : s->quality > 2 ? 2 : s->quality;
    if (s->format == RE_EXPORT_WAV || s->format == RE_EXPORT_MP3) { /* (the sound alone: vcodec is its codec) */
        static const char *const AB[3] = {"128k", "192k", "320k"};
        mlt_properties_set(cp, "f", s->format == RE_EXPORT_WAV ? "wav" : "mp3");
        mlt_properties_set_int(cp, "vn", 1);
        mlt_properties_set(cp, "acodec", vcodec);
        if (s->format == RE_EXPORT_MP3)
            mlt_properties_set(cp, "ab", AB[q]);
        goto sound;
    }
    mlt_properties_set_int(cp, "width", w);
    mlt_properties_set_int(cp, "height", h);
    if (s->format == RE_EXPORT_GIF) {
        mlt_properties_set(cp, "f", "gif");
        mlt_properties_set(cp, "vcodec", "gif");
        mlt_properties_set(cp, "pix_fmt", "rgb8");
        mlt_properties_set_int(cp, "loop", 0); /* (for ever) */
        goto settings;
    }
    if (s->format == RE_EXPORT_MKV) {
        mlt_properties_set(cp, "f", "matroska");
    } else {
        mlt_properties_set(cp, "f", "mp4");
        mlt_properties_set(cp, "movflags", "+faststart");
    }
    mlt_properties_set(cp, "vcodec", vcodec);
    mlt_properties_set(cp, "pix_fmt", "yuv420p");
    mlt_properties_set_int(cp, "g", s->gop > 0 ? s->gop : (int) (fps * 2 + 0.5));
    if (!strcmp(vcodec, "libx264")) {
        static const int CRF[3] = {28, 23, 19};
        mlt_properties_set(cp, "vpreset", "veryfast");
        mlt_properties_set_int(cp, "crf", CRF[q]);
    } else {
        snprintf(v, sizeof(v), "%dk", re_export_bitrate(w, h, fps, s->quality) / 1000);
        mlt_properties_set(cp, "vb", v);
        if (!strcmp(vcodec, "h264_encvchiq"))
            mlt_properties_set(cp, "vprofile", s->quality == RE_EXPORT_SMALL ? "77" : "100");
    }
    mlt_properties_set(cp, "acodec", "aac");
    mlt_properties_set(cp, "ab", s->quality == RE_EXPORT_HIGH ? "192k" : "160k");
sound:
    mlt_properties_set_int(cp, "frequency", 48000);
    mlt_properties_set_int(cp, "channels", 2);
settings:
    mlt_properties_set(cp, "rescale", "bilinear");
    mlt_properties_set_int(cp, "progressive", 1);
    mlt_properties_set_int(cp, "terminate_on_pause", 1);
    mlt_properties_set_int(cp, "real_time", -1);
    mlt_producer cut = NULL; /* (frames in to out: a cut of them, played from its start) */
    if (s->range) {
        cut = mlt_producer_cut(prod, s->in, s->out);
        if (!cut) {
            mlt_consumer_close(c);
            return -1;
        }
        prod = cut;
    }
    mlt_filter fast = NULL;
    if (s->fast && (fast = mlt_filter_new())) {
        fast->process = fast_process;
        mlt_service_attach(MLT_PRODUCER_SERVICE(prod), fast);
    }
    mlt_consumer_connect(c, MLT_PRODUCER_SERVICE(prod));
    mlt_producer_seek(prod, 0);
    mlt_producer_set_speed(prod, 1);
    r->producer = prod;
    r->done = 0;
    r->total = mlt_producer_get_length(prod);
    mlt_events_listen(cp, r, "consumer-frame-show", (mlt_listener) on_show); /* (closed with the consumer) */
    mlt_consumer_start(c); /* (no threads: returns at the end) */
    mlt_consumer_stop(c);
    mlt_consumer_close(c);
    mlt_producer_set_speed(prod, 0);
    if (fast) {
        mlt_service_detach(MLT_PRODUCER_SERVICE(prod), fast);
        mlt_filter_close(fast);
    }
    if (cut)
        mlt_producer_close(cut);
    return r->done;
}

/* The file has a stream of that type (MLT leaves out a video codec that
   won't open, and writes the sound alone) */
static int has_stream(const char *file, enum AVMediaType type)
{
    AVFormatContext *fc = NULL;
    int v = 0;
    if (avformat_open_input(&fc, file, NULL, NULL) == 0) {
        if (avformat_find_stream_info(fc, NULL) >= 0)
            for (unsigned i = 0; i < fc->nb_streams; i++)
                v |= fc->streams[i]->codecpar->codec_type == type;
        avformat_close_input(&fc);
    }
    return v;
}

static int has_video(const char *file)
{
    return has_stream(file, AVMEDIA_TYPE_VIDEO);
}

static long size_of(const char *file)
{
    FILE *f = fopen(file, "rb");
    if (!f)
        return -1;
    long n = fseek(f, 0, SEEK_END) ? -1 : ftell(f);
    fclose(f);
    return n;
}

static int export_open(re_project *p, const char *file, int as_project, const char *out,
                       const re_export_settings *s, void (*progress)(void *ctx, int done, int total),
                       int (*stop)(void *ctx), void *ctx, char *err, int errsize);

/* Why a project (or a clip, for a proxy) couldn't be exported: which of
   its checks failed, said short (the Export box shows about 100
   characters); more of it printed, for the editor's log. NULL: it can go
   on. */
static const char *unreadable(const char *file, re_project *p, char *err, int errsize)
{
    const char *leaf = strrchr(file, '/');
    leaf = leaf ? leaf + 1 : file;
    long size = size_of(file);
    if (size < 0)
        snprintf(err, errsize, "%s isn't there (or can't be opened)", leaf);
    else if (!p)
        snprintf(err, errsize, "%s (%ld bytes) couldn't be loaded", leaf, size);
    else if (re_project_length(p) <= 0)
        snprintf(err, errsize, "%s has no frames in it", leaf);
    else
        return NULL;
    printf("couldn't read %s: %s\n", file, err); /* (the whole name, for the log) */
    if (size > 0) { /* (how it starts: XML, or not) */
        char head[81] = "";
        FILE *f = fopen(file, "rb");
        size_t n = f ? fread(head, 1, sizeof(head) - 1, f) : 0;
        if (f)
            fclose(f);
        head[n] = 0;
        for (size_t i = 0; i < n; i++)
            if (head[i] < 32 || head[i] > 126)
                head[i] = ' ';
        printf("it starts: %s\n", head);
    }
    fflush(stdout);
    return err;
}

int re_export(const char *project, const char *out, const re_export_settings *s,
              void (*progress)(void *ctx, int done, int total), int (*stop)(void *ctx), void *ctx, char *err,
              int errsize)
{
    snprintf(err, errsize, "%s", "");
    re_mwc_forget_decoders();
    re_project *p = re_project_open(project, 1);
    if (unreadable(project, p, err, errsize)) {
        re_project_close(p);
        return -1;
    }
    return export_open(p, project, 1, out, s, progress, stop, ctx, err, errsize);
}

int re_export_proxy(const char *file, const char *out, int hardware, void (*progress)(void *ctx, int done, int total),
                    int (*stop)(void *ctx), void *ctx, char *err, int errsize)
{
    re_export_settings s = {RE_PROXY_HEIGHT, RE_EXPORT_SMALL, hardware, NULL, 0, 0, 0, 5, 1};
    snprintf(err, errsize, "%s", "");
    re_mwc_forget_decoders();
    re_project *p = re_project_open(file, 0); /* (the clip as a project of it: its own size and rate) */
    if (unreadable(file, p, err, errsize)) {
        re_project_close(p);
        return -1;
    }
    if (re_project_profile(p)->height <= RE_PROXY_HEIGHT)
        s.height = 0; /* (as it is: small already, but not H.264) */
    return export_open(p, file, 0, out, &s, progress, stop, ctx, err, errsize);
}

/* A project opened (or NULL) from file (as_project: as a project, else a clip), exported, closed */
static int export_open(re_project *p, const char *file, int as_project, const char *out,
                       const re_export_settings *s, void (*progress)(void *ctx, int done, int total),
                       int (*stop)(void *ctx), void *ctx, char *err, int errsize)
{
    if (!p || re_project_length(p) <= 0) {
        snprintf(err, errsize, "the project couldn't be read");
        if (p)
            re_project_close(p);
        return -1;
    }
    run r = {NULL, 0, 0, 0, progress, stop, ctx};
    const char *codecs[3];
    int n = 0, sound = re_export_is_sound(s->format);
    if (sound) {
        codecs[n++] = s->format == RE_EXPORT_WAV ? "pcm_s16le" : "libmp3lame";
        if (!has_encoder(codecs[0])) {
            snprintf(err, errsize, "this FFmpeg has no %s encoder", codecs[0]);
            re_project_close(p);
            return -1;
        }
    } else if (s->vcodec) { /* (one, or up to 3 to try in turn, separated by commas) */
        static char list[96];
        snprintf(list, sizeof(list), "%s", s->vcodec);
        for (char *c = strtok(list, ","); c && n < 3; c = strtok(NULL, ","))
            codecs[n++] = c;
        if (!n)
            codecs[n++] = "mpeg4";
    } else if (s->format == RE_EXPORT_GIF) {
        codecs[n++] = "gif";
    } else {
        if (s->hardware && has_encoder("h264_encvchiq"))
            codecs[n++] = "h264_encvchiq";
        if (has_encoder("libx264"))
            codecs[n++] = "libx264";
        codecs[n++] = "mpeg4";
    }
    int len = re_project_length(p);
    if (s->range && (s->in < 0 || s->out < s->in || s->out >= len)) {
        snprintf(err, errsize, "frames %d to %d aren't in the project", s->in, s->out);
        re_project_close(p);
        return -1;
    }
    int made = -1, total = s->range ? s->out - s->in + 1 : len;
    const char *used = codecs[0];
    clock_t t0 = clock();
    int failed = 0, stalled = 0;
    for (int i = 0; i < n && !r.stopped; i++) {
        used = codecs[i];
        remove(out);
        W.r = &r;
        W.failed = 0;
        re_mwc_forget();
        made = encode(p, out, s, used, &r);
        W.r = NULL;
        failed = W.failed;
        const char *threaded;
        int threads = re_mwc_encoder_threads(&threaded);
        if (threads > 0)
            printf("the encoder %s ran %d threads on MWC's cores\n", threaded, threads);
        if (re_mwc_decoders() > 0)
            printf("%d software decoders ran their threads on MWC's cores\n", re_mwc_decoders());
        int raised = 0, slices = re_mwc_slices_made();
        re_mwc_slices_named(&raised);
        if (slices > 0)
            printf("MLT's slices ran on %d of MWC's cores, %s\n", slices,
                   raised ? "a step above normal" : "at normal priority");
        if (failed && !stalled && strstr(W.why, "No packet from the VideoCore")) {
            /* (not tried again: the next encoder stops too, until the Pi is restarted; nor the VideoCore's
               decoders, which go quiet with it: the next try decodes on the ARM, from the project opened again) */
            printf("%s: restart the Pi before the next export\n", RE_EXPORT_STALLED);
            stalled = 1;
            if (i + 1 < n) {
                re_project_close(p);
                mlt_avformat_prefer_limit("h264_reelhw=0,hevc_hwdec=0");
                printf("the VideoCore's decoders aren't used again: decoding on the ARM\n");
                p = re_project_open(file, as_project);
                if (!p || re_project_length(p) <= 0) {
                    snprintf(err, errsize, "the project couldn't be read again");
                    if (p)
                        re_project_close(p);
                    remove(out);
                    return -1;
                }
            }
        }
        if (failed) { /* (stopped at its first error: the next codec, from the start) */
            printf("the encoder %s failed (%s)%s%s\n", used, W.why, i + 1 < n ? ": trying " : "",
                   i + 1 < n ? codecs[i + 1] : "");
            fflush(stdout);
            continue;
        }
        if (r.stopped || (made > 0 && size_of(out) > 0 && (sound ? has_stream(out, AVMEDIA_TYPE_AUDIO) : has_video(out))))
            break; /* (made: done, or stopped) */
    }
    double secs = (double) (clock() - t0) / CLOCKS_PER_SEC;
    const char *dec = re_project_decoder(p, s->range ? s->in : 0);
    snprintf(report, sizeof(report), "decoder %s, encoder %s, %d frames in %.1f s", dec ? dec : "?", used,
             made < 0 ? 0 : made, secs);
    re_project_close(p);
    if (r.stopped) {
        remove(out);
        return 1;
    }
    if (failed) {
        snprintf(err, errsize, "the video encoder %s failed: %.100s", used, W.why);
        remove(out);
        return -1;
    }
    if (made < total || size_of(out) <= 0 || !(sound ? has_stream(out, AVMEDIA_TYPE_AUDIO) : has_video(out))) {
        snprintf(err, errsize, "the %s couldn't be made (%s: %d of %d frames)", sound ? "sound" : "video", used,
                 made < 0 ? 0 : made, total);
        remove(out);
        return -1;
    }
    return 0;
}

/* ---- the program -------------------------------------------------------------------------- */

static void say_progress(void *ctx, int done, int total)
{
    clock_t *last = ctx, now = clock();
    if (done == total || now - *last >= CLOCKS_PER_SEC / 4) {
        *last = now;
        printf("progress %d %d\n", done, total);
        fflush(stdout);
    }
}

int re_export_args(const char *file, char ***args)
{
    FILE *f = fopen(file, "r");
    char line[2048];
    int n = 0;
    *args = NULL;
    if (!f)
        return -1;
    while (n < 16 && fgets(line, sizeof(line), f)) {
        size_t len = strlen(line);
        while (len && (line[len - 1] == '\n' || line[len - 1] == '\r'))
            line[--len] = 0;
        char **more = realloc(*args, sizeof(char *) * (n + 1));
        if (!more)
            break;
        *args = more;
        (*args)[n++] = strdup(line);
    }
    fclose(f);
    remove(file);
    return n;
}

void re_export_args_free(char **args, int n)
{
    for (int i = 0; i < n; i++)
        free(args[i]);
    free(args);
}

int re_export_main(int argc, char **argv)
{
    re_mwc_children(1); /* (a child: its software decoders may use MWC's cores too) */
    if (argc == 3 && argv[2][0] == '@') { /* (the arguments in a file: names with spaces) */
        char **a;
        int n = re_export_args(argv[2] + 1, &a);
        if (n < 0) {
            printf("failed: the arguments' file %s couldn't be read\n", argv[2] + 1);
            return 2;
        }
        char **all = malloc(sizeof(char *) * (n + 3));
        if (!all)
            return 2;
        all[0] = argv[0];
        all[1] = argv[1];
        for (int i = 0; i < n; i++)
            all[2 + i] = a[i];
        all[2 + n] = NULL;
        int r = re_export_main(n + 2, all);
        free(all);
        re_export_args_free(a, n);
        return r;
    }
    if (argc > 2 && !strncmp(argv[2], "-decoders ", 10)) { /* (the editor's share of the VideoCore: children.c) */
        mlt_avformat_prefer_limit(argv[2] + 10);
        printf("decoders %s\n", argv[2] + 10);
        argv[2] = argv[1];
        argv[1] = argv[0];
        return re_export_main(argc - 1, argv + 1);
    }
    int format = RE_EXPORT_MP4;
    if (argc > 2 && !strncmp(argv[2], "-format ", 8)) { /* (not an MP4: exportbox.c) */
        format = re_export_format_of(argv[2] + 8);
        if (format < 0) {
            printf("failed: no such format as %s\n", argv[2] + 8);
            return 2;
        }
        argv[2] = argv[1];
        argv[1] = argv[0];
        argv++;
        argc--;
    }
    int proxy = argc > 1 && !strcmp(argv[1], "-proxy");
    if (argc < 4) {
        printf("failed: usage: [-format wav|mp3|mkv|gif] -export project out [height [quality [hardware [in out]]]], -proxy file out [hardware]\n"
               "  (-export ... in out 1: scaled as previews are; a first argument \"-decoders SPEC\": the hardware decoders this may open)\n");
        return 2;
    }
    re_export_settings s = {argc > 4 ? atoi(argv[4]) : 0, argc > 5 ? atoi(argv[5]) : RE_EXPORT_NORMAL,
                            argc > 6 ? atoi(argv[6]) : 0, NULL, argc > 8, argc > 8 ? atoi(argv[7]) : 0,
                            argc > 8 ? atoi(argv[8]) : 0, 0, argc > 9 && atoi(argv[9]), format};
    if (re_mlt_start() < 0) {
        printf("failed: MLT couldn't start\n");
        return 2;
    }
    re_export_watch_messages();
    char err[200];
    clock_t last = 0;
    printf("progress 0 0\n");
    fflush(stdout);
    int r = proxy ? re_export_proxy(argv[2], argv[3], argc > 4 && atoi(argv[4]), say_progress, NULL, &last, err,
                                    sizeof(err))
                  : re_export(argv[2], argv[3], &s, say_progress, NULL, &last, err, sizeof(err));
    if (re_export_report()[0])
        printf("used %s\n", re_export_report()); /* (the editor logs it) */
    printf(r == 0 ? "done\n" : r == 1 ? "stopped\n" : "failed: %s\n", err);
    fflush(stdout);
    return r < 0 ? 2 : r;
}
