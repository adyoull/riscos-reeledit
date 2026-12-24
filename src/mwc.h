/* mwc.h - FFmpeg's software video encoders (libx264 above all) on the
 * other cores, when MWC (MultiWorkerCores) is loaded.
 *
 * Part of riscos-reeledit. GPL version 2 or later.
 */
#ifndef RE_MWC_H
#define RE_MWC_H

struct AVCodec;

/* How many threads an encoder may use on MWC's cores: 0 (none: run as
   before, on this core alone) when MWC isn't loaded (MWC$Level unset),
   ReelEdit$MWC is 0, this UnixLib can't place threads, or there's only
   one core. The cores are MWC$Cores (this one included) */
int re_mwc_cores(void);

/* The threads to give this codec: re_mwc_cores() for a software video
   encoder, and in the children (re_mwc_children) a software video decoder
   that can use threads; 0 for anything else (sound, the editor's decoders,
   and the hardware's codecs, which must stay on this core) */
int re_mwc_threads_for(const struct AVCodec *codec);
/* A hardware codec (the VideoCore's, hwvideo's, the HEVC block's) */
int re_mwc_hardware(const struct AVCodec *codec);
/* Set by the children (exports, render previews, proxies) at their start */
void re_mwc_children(int on);
/* Software decoders opened with threads on MWC's cores since re_mwc_forget */
int re_mwc_decoders(void);
void re_mwc_forget_decoders(void);
void re_mwc_note_decoder(void);

/* The last encoder opened with threads on MWC's cores: its thread count
   (0 if none since re_mwc_forget), and its name */
int re_mwc_encoder_threads(const char **name);
void re_mwc_forget(void);
void re_mwc_note(const char *name, int threads);

/* MLT's slices (patches/mlt 0026, 0027: the composite, dissolve, luma wipe,
   preview scaler and more, a band of rows each) on MWC's cores: worker
   threads made there, re_mwc_cores() - 1 of them, this thread taking jobs
   too. Called by re_mlt_start; nothing without MWC, so slices run on this
   thread as before. The threads it made (0 if none) */
int re_mwc_slices(void);
/* Their threads ended (joined); at exit too */
void re_mwc_slices_end(void);
/* Of the threads re_mwc_slices made: how many were named "MLT slices" (for !Cores), and given the priority
   below (MWC level 16 on; none otherwise) */
int re_mwc_slices_named(int *prioritised);
/* The threads re_mwc_slices made and hasn't ended (none made here) */
int re_mwc_slices_made(void);
#define RE_MWC_SLICE_PRIORITY 4

/* UnixLib's calls that send the threads made next (or made with this
   attribute) to MWC's cores (1) or not (0): NULL when this UnixLib has
   none (weak) */
extern int pthread_mwc_default_np(int on) __attribute__((weak));
#include <pthread.h>
extern int pthread_attr_setmwc_np(pthread_attr_t *attr, int on) __attribute__((weak));
/* (UnixLib 5.0.3.17 on, glibc: names a thread) */
extern int pthread_setname_np(pthread_t thread, const char *name) __attribute__((weak));

#endif
