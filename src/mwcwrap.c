/* mwcwrap.c - every avcodec_open2 (MLT's included) goes through here, by
 * the linker's --wrap=avcodec_open2: a software video encoder is opened
 * with its threads on MWC's cores (mwc.c says when). Linked only where
 * --wrap=avcodec_open2 is given: !ReelEdit's RunImage and project_test.
 *
 * Part of riscos-reeledit. GPL version 2 or later.
 */
#include "mwc.h"

#include <libavcodec/avcodec.h>

int __real_avcodec_open2(AVCodecContext *c, const AVCodec *codec, AVDictionary **options);

int __wrap_avcodec_open2(AVCodecContext *c, const AVCodec *codec, AVDictionary **options)
{
    int n = re_mwc_threads_for(codec ? codec : (c ? c->codec : NULL));
    if (n > 0 && pthread_mwc_default_np(1) != 0)
        n = 0; /* (refused: as before, on this core) */
    if (n > 0 && c->thread_count <= 1)
        c->thread_count = n; /* (MLT asks for 1 without threads of its own) */
    int r = __real_avcodec_open2(c, codec, options);
    if (n > 0) {
        pthread_mwc_default_np(0); /* (the threads made after: on this core again) */
        if (r >= 0 && av_codec_is_encoder(c->codec))
            re_mwc_note(c->codec->name, c->thread_count);
        else if (r >= 0)
            re_mwc_note_decoder();
    }
    return r;
}
