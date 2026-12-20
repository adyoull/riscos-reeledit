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

/* The threads to give this codec, opened as an encoder: re_mwc_cores()
   for a software video encoder, 0 for anything else (decoders, sound, and
   the VideoCore's encoder, which must stay on this core) */
int re_mwc_threads_for(const struct AVCodec *codec);

/* The last encoder opened with threads on MWC's cores: its thread count
   (0 if none since re_mwc_forget), and its name */
int re_mwc_encoder_threads(const char **name);
void re_mwc_forget(void);
void re_mwc_note(const char *name, int threads);

/* UnixLib's call that sends the threads made next to MWC's cores (1) or
   not (0): NULL when this UnixLib has none (weak) */
extern int pthread_mwc_default_np(int on) __attribute__((weak));

#endif
