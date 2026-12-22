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

/* UnixLib's call that sends the threads made next to MWC's cores (1) or
   not (0): NULL when this UnixLib has none (weak) */
extern int pthread_mwc_default_np(int on) __attribute__((weak));

#endif
