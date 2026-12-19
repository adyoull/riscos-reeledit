/* export.h - a project made into a video file (export.c): MP4, H.264 and
 * AAC, at the project's size or smaller, by MLT's avformat consumer; or
 * into a sound file alone (WAV or MP3).
 *
 * ReelEdit runs it in a program of its own (its !RunImage with -export,
 * in a TaskWindow: pre-emptively multitasked, so editing carries on), from
 * the project saved to a file; the progress comes back as lines of text
 * (re_export_main).
 *
 * Part of riscos-reeledit. GPL version 2 or later.
 */
#ifndef RE_EXPORT_H
#define RE_EXPORT_H

enum { RE_EXPORT_SMALL, RE_EXPORT_NORMAL, RE_EXPORT_HIGH };
/* What's made: a video (MP4), or the sound alone (16-bit WAV; MP3 by LAME),
   or the video in Matroska (MKV), or an animated GIF (no sound; at most
   RE_EXPORT_GIF_HEIGHT lines unless a height's given) */
enum { RE_EXPORT_MP4, RE_EXPORT_WAV, RE_EXPORT_MP3, RE_EXPORT_MKV, RE_EXPORT_GIF, RE_EXPORT_FORMATS };
#define RE_EXPORT_GIF_HEIGHT 480
/* 1: the sound alone (WAV, MP3) */
int re_export_is_sound(int format);
/* Each format's name as -format takes it ("mp4", "wav", "mp3"), and the
   end of its file's name ("/mp4"...: RISC OS's '.' for other systems) */
const char *re_export_format_name(int format);
/* The format named, or -1 */
int re_export_format_of(const char *name);

typedef struct
{
    int height;          /* lines (0: the project's); the width keeps its shape (even) */
    int quality;         /* RE_EXPORT_: the bit rate (and libx264's rate factor) */
    int hardware;        /* 1: the VideoCore's H.264 encoder (h264_encvchiq), if FFmpeg has it */
    const char *vcodec;  /* (NULL: the VideoCore's when hardware, else libx264, else mpeg4) */
    int range, in, out;  /* range: only the project's frames in to out (render previews: render.h) */
    int gop;             /* a keyframe every this many frames (0: two seconds') */
    int fast;            /* 1: scaled as previews are (patches/mlt 0014's scaler, not swscale): proxies */
    int format;          /* RE_EXPORT_MP4 (0), _WAV, _MP3, _MKV or _GIF: for the sound alone, height and hardware
                            don't count, and quality is the MP3's bit rate (128, 192 or 320 kbit/s); for a GIF,
                            quality and hardware don't count */
} re_export_settings;

/* What the last export or proxy used and how fast it went ("decoder
   h264_reelhw, encoder h264_encvchiq, 250 frames in 9.5 s"), for the log */
const char *re_export_report(void);

/* MLT's and FFmpeg's messages printed (for the editor's log) and watched
   by the export or proxy being made: an encoder failing stops the try,
   and the next codec is tried (re_export_main sets this) */
void re_export_watch_messages(void);
/* One such line looked at: 1 once the encoder has failed */
int re_export_watch(const char *line);

/* The start of the line an export prints when the VideoCore's encoder
   stopped part way (the export goes on with libx264): the editor then asks
   for the Pi to be restarted, since after such a stop the next encoder
   stops too, and a new task's start has crashed the machine (2026-11-28) */
#define RE_EXPORT_STALLED "the VideoCore's encoder stopped part way"

/* The project file exported to out. progress (if given) is told each
   picture made of how many; stop (if given) is asked each picture, and
   non-zero stops it (the file is deleted). 0 done, 1 stopped, -1 failed
   (err says why). */
int re_export(const char *project, const char *out, const re_export_settings *s,
              void (*progress)(void *ctx, int done, int total), int (*stop)(void *ctx), void *ctx, char *err,
              int errsize);

/* A clip's file made into its proxy (proxy.h): RE_PROXY_HEIGHT lines, a
   keyframe every 5 frames, its own frame rate and sound; as re_export */
int re_export_proxy(const char *file, const char *out, int hardware, void (*progress)(void *ctx, int done, int total),
                    int (*stop)(void *ctx), void *ctx, char *err, int errsize);

/* The video bit rate (bits a second) for a size, frame rate and quality */
int re_export_bitrate(int width, int height, double fps, int quality);

/* !RunImage -export project out height quality hardware [in out]: re_export, the
   progress written as "progress DONE TOTAL" lines (at most four a second),
   then "done" or "failed: why" (stopped: killed by its TaskWindow; the
   caller deletes what was written). The exit status: 0, or 2.
   A first argument "-format wav" (or mp3): the sound alone, in that format.
   !RunImage -proxy file out hardware: re_export_proxy, the same way. */
int re_export_main(int argc, char **argv);

/* The arguments after -export or -proxy in a file instead (one a line: a
   name may hold spaces, which a command line would split): !RunImage
   -export @file. re_export_args reads them (the file then deleted): how
   many (*args malloc'd, each too; re_export_args_free), or -1. */
int re_export_args(const char *file, char ***args);
void re_export_args_free(char **args, int n);

#endif
