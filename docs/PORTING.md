# MLT on RISC OS: what was changed, and why

MLT 7.42.0 builds for RISC OS with nineteen patches (`patches/mlt/`), one small
compatibility header (`build/riscos-compat.h`) and these build settings
(`build/build-riscos.sh`). Each patch is written so it could go upstream:
the RISC OS behaviour is an option, off by default.

## The patches

| Patch | What | Why |
|---|---|---|
| 0001 `MLT_STATIC` | The framework and the modules (core, avformat, xml; normalize from 0007) as static libraries. Each module's `mlt_register` is renamed after it; the generated `mlt-static-modules` library's `mlt_static_modules_register()` adds them with the new `mlt_repository_add_static()`; `mlt_repository_init` registers those instead of loading modules from a directory. No `dlopen` at all. `mlt++` follows. The `.pc` file's Cflags carry `-DMLT_STATIC_DEFINE`. | RISC OS programs are static: there is no `dlopen` |
| 0002 `MLT_NO_THREADS` (framework) | `mlt_threads_disabled()`: the build's default (`-DMLT_NO_THREADS=ON`), overridden by `MLT_NO_THREADS=0` or `1` in the environment. Slices run on the caller; consumers turn `real_time` off, and `mlt_consumer_rt_frame` renders each frame's sound and picture itself, as the read-ahead thread would have (without it the null consumer rendered nothing: the first Pi test's speeds were meaningless). | UnixLib's threads are switched by a ticker on one CPU, and a Wimp program must give up the CPU itself. Work has to happen when the program asks for it |
| 0003 `MLT_NO_THREADS` (avformat) | No packet-reading thread (`packets_read_inline`); one thread for decoders, encoders and filter graphs that would otherwise use FFmpeg's automatic count; the avformat and null consumers run inside `mlt_consumer_start`; melt reports progress from `consumer-frame-show`. | As above. FFmpeg's automatic thread count started 12 threads for two clips |
| 0004 preferred decoders | The `prefer` property, `MLT_AVFORMAT_PREFER`, or the build's default (`h264=h264_reelhw,hevc=hevc_hwdec` here): decoders tried first, replaced by the default one when they refuse a clip at open or fail part way (ENOSYS, AVERROR_EXTERNAL), with a seek back to where it was. After a jump, `drop_before` (an option of the RISC OS hardware decoders) so the pictures before the one asked for aren't copied out. `meta.media.decoder` names the decoder. A preferred decoder is opened only when the clip's first picture is decoded. `MLT_AVFORMAT_PREFER_MAX` (`h264_reelhw=3,hevc_hwdec=1` here, since riscos23 brought devkit 0.2.18: a number for every decoder, or decoder=number pairs) is how many of each may be open; a clip that needs one while it's taken uses the default decoder, and takes it over once the holder has gone `MLT_AVFORMAT_PREFER_IDLE` (5) pictures unused, the holder's closed first. Any still open at exit are closed. | The Pi's decoders take only some streams (H.264 Baseline/Main/High 4:2:0 8-bit up to 1088 lines; HEVC on a Pi 4), and refuse the rest, sometimes only at the first picture. Opened with every clip, they held VideoCore memory before any was used, and the encoder couldn't start (first Pi test). Only one `h264_reelhw` works at a time with gpu_mem=128; four can wedge the VideoCore, and nothing frees a program's decoders when it stops (riscos-reelhwaccel, 2026-10-20). With devkit 0.2.18's direct output three 1080p `h264_reelhw` work at once (riscos-reelhwaccel, 2026-10-22): `h264_reelhw=3` once riscos-ffmpeg's devkit has it; the HEVC block takes one. Devkit 0.2.21 (riscos-ffmpeg's net4 test build) also starts a decoder with no 2 s wait, makes a new one at each seek (no stale picture), and closes in 3 s at worst. A clip whose first picture is part way in keeps its "initial" state across the decoder change, so the seek finds the stream's first pts (it was a GOP late) |
| 0005 no needless conversions | `avdeinterlace` passes the format asked for through (it asked every frame for yuv422); the producer and the avformat consumer copy planes when nothing is to change; the luma transition dissolves yuv420p; the avformat consumer asks for yuv420p when the encoder takes it; the colour producer works in the profile's colour space. Two build options cut whole-picture copies: `MLT_AVFORMAT_CACHE_DEFAULT=0` (the image cache copied each picture in, and again out) and `MLT_AVFORMAT_CONCEAL_BY_REFERENCE` (the last good picture, kept for error concealment, by reference instead of a deep copy of each). | Profiled on Linux: with the xine module not built, every 1080p frame went yuv420p → yuv422 → yuv420p, which took longer than decoding. A clip: 19.6 → 6.6 ms a picture; a dissolve: 25 → 9 ms. On the Pi (engine test 3) a flat-colour 1080p picture, which decodes in almost no time, still took 20 ms: two of its three 3 MB copies went |
| 0006 `consumer.source_colours` | A frame asked for with `consumer.source_colours` set comes in the clip's own colour space and range (its `colorspace` and `full_range` properties say which) instead of being converted to the profile's. | ReelEdit's display (the overlay, or its own conversion to a sprite) takes the picture in its own colours, so MLT's conversion to the profile's was a needless pass over every picture |
| 0007 the normalize module, static | The normalize module (the `volume` and `audiolevel` filters) built into a static MLT as core, avformat and xml are. | Fades: the sound's gain animated by the `volume` filter, as Shotcut fades sound |
| 0008 yuv420p and yuyv422 without swscale | 8-bit yuv420p to yuyv422 and back at the same size, its colours kept (matrix and range), by a loop in the avformat module's common.c (chroma interpolated between rows; averaged going back): in the avformat producer (progressive video asked for as yuv422) and in avcolour_space's converter. | Overlays: the composite transition works in yuv422, so each frame under an overlay went to yuv422 and back. swscale with MLT's flags (accurate rounding, full chroma) took no unscaled shortcut, cost twice the H.264 decoding and made a context for every slice of every frame |
| 0009 composite in yuv420p | Asked for yuv420p, a plain composite (no luma wipe, operator, titles, crop, alpha overrides, inverting or fields) blends the b picture (with its alpha) over the a picture plane by plane in yuv420p, at the geometry's place made even: luma by each pixel's alpha, chroma by the 2x2 average; see-through pixels skipped. Anything else goes the yuv422 way. | Overlays: no conversion of the frame to yuv422 and back at all. On RISC OS for Linux (tools/bench, 640x360): a full-frame PNG over the video 18 ms a picture without 0008, 9.7 with it, 8.7 with 0009 (6.7 with nothing over it) |
| 0010 swscale contexts kept; quick scaling | Without threads, filter_scale keeps the last four swscale contexts with what each was made for (sizes, format, flags, colours), instead of making one per picture. A frame with consumer.fast_scale set leaves out SWS_ACCURATE_RND and the full-chroma flags; composite passes it on to the b frame (0011). ReelEdit's player sets it; exports don't. | A picture in the picture: making the context was most of the scaling's time on the host (callgrind). On RISC OS for Linux the gain was within the noise |
| 0011 yuv420p brightness; NEON loops | brightness works on yuv420p as it is (luma towards black, chroma towards grey) instead of going to yuv422 and back. New core_neon.c (built with -mfpu=neon on 32-bit ARM only): NEON versions of the dissolve's mix, brightness's scale and composite's yuv420p blends, run only when the application sets MLT_NEON=1 in MLT's environment (ReelEdit does when FFmpeg's av_get_cpu_flags says NEON); 8.8 fixed point, within 2 of the C (tools/neon_check). | Fades: each faded frame went to yuv422 and back. On RISC OS for Linux (tools/bench): a fade 11 ms a picture before, 8.3 with the yuv420p brightness, 7.0 with NEON as well. The overlay and dissolve loops with NEON measured within the run-to-run noise there (about 1.5 ms) |
| 0013 luma: yuv420p wipes | transition_luma.c: a wipe (a luma map) of two opaque progressive yuv420p pictures done plane by plane: each pixel's mix from a table made for the frame (the map in 1024 steps, the yuv422 path's integer smoothstep), a row of weights mixing the rows (core_neon.c's new `mlt_core_neon_mix_w`, the same as the C to the bit) | Wipes converted both pictures to yuv422 and back and worked out a float smoothstep for every pixel: on the testbed 17.2 ms a picture, now 14.1 (a plain dissolve 12.7) |
| 0012 avfilter with FFmpeg before 7.1 | filter_avfilter.c sets the buffer source's colorspace and range options, which FFmpeg 5.1's buffersrc doesn't have; a missing option is now skipped instead of failing the graph. | Every avfilter.* video filter (ReelEdit's colour uses lutyuv) failed to start ("Cannot set src colorspace 5") and passed its pictures through unchanged |
| 0014 avformat: a quick yuv420p scaler | New fast_scale.c (NEON for its rows, built with -mfpu=neon alone, used only when `MLT_NEON` is 1; the same as its C to the bit): with `consumer.fast_scale` set (a preview) and nothing but the size to change (yuv420p, even sizes, the same colorspace and range in and out), filter_swscale scales the three planes itself, halved by 2x2 means while still twice the size wanted or more, then bilinear in 8-bit fixed point. Anything else, and every export, is swscale's as before | A picture in a picture's scaling was a quarter of its time on the desktop, in swscale's general C (`hScale8To15_c`) |
| 0015 resize: yuv420p padded as yuv420p | A picture that fits the frame with room to spare is padded in yuv420p (in the middle, at even offsets, its alpha too) when the sizes are even, and a size one pixel short of the one asked for is made even (a pixel's stretch, not a line of padding); odd sizes as before | A picture in a picture was usually a pixel short (209 for 210, by rounding), so every frame of it was converted to yuv422, padded, and scaled in yuv422 for the composite to have it back in yuv420p. With 0014: on the Linux build, the picture in a picture's instructions a frame down by a quarter; on the testbed, a keyframed one from 13.1-13.8 ms a picture to 11.8-12.3 (a still one's within the testbed's noise, about 10 ms either way) |
| 0016 `MLT_ANIMATION_TIME_FORMAT` read once | mlt_property.c and mlt_animation.c read it the first time it's needed, not every time | Every property got as a string asked the environment, about 430 times a frame in a picture in a picture; UnixLib's getenv looks for a name that isn't there among the OS's variables too |
| 0017 luma: wipes mix only where the pictures meet | 0013's rows: runs of weight 0 left as they are, runs of 256 copied, only the rest mixed | Most of a wipe's picture is one clip or the other (on the testbed, within its noise: 14.2-15.4 ms a picture against 14.9-15.8) |
| 0018 core_neon: blends skip see-through runs | `mlt_core_neon_blend` and `_blend_chroma`: sixteen pixels of alpha 0 left as they are, sixteen of alpha 255 at full strength copied, without the NEON mix (the alphas looked at with byte loads first: a NEON-to-ARM move stalls a Cortex-A8). The same to the bit | A logo's box and a keyed picture are mostly see-through. On the testbed, green screen from 12.3-14.2 ms a picture to 10.6-11.5 |
| 0019 yuv420p at an odd size: one layout | MLT lays yuv420p's chroma out w/2 x h/2 (`mlt_image_format_planes`), FFmpeg (w+1)/2 x (h+1)/2. New common.c `mlt_avformat_yuv420p_av_to_mlt` / `_mlt_to_av` copy one into the other; filter_avcolour_space (in and out), filter_swscale (in) and producer_avformat (a decoded odd-sized picture) use them, so FFmpeg always sees its own layout and MLT its own. The preview scaler (0014) takes odd sizes, plane by plane in MLT's layout. The yuv420p composite (0009) gives an odd-sized picture's last row and column the chroma before them and draws no chroma for an odd-height frame's last row | At an odd height V starts a chroma row later in FFmpeg's layout: an overlay or picture of an odd height (common with keyframed sizes) had its V plane a row out (a line of the wrong colour), and FFmpeg's extra chroma row was written past the end of MLT's buffer |
| 0020 avformat: the application's share of the preferred decoders | `mlt_avformat_prefer_limit(spec)`: a limit over `MLT_AVFORMAT_PREFER_MAX` and the build's, in the same form, where 0 means none may be opened (NULL clears it). `mlt_avformat_prefer_held(name)`: how many of a preferred decoder are open now, in all producers. | 0004 counts only its own program's decoders. ReelEdit's proxies, renders and exports run in a second copy of it (a TaskWindow): with the editor holding three `h264_reelhw` a proxy opened a fourth, and four can stop the VideoCore answering. `src/riscos/children.c` gives each child what's free (it sets that as its limit) and the editor the rest |
| 0021 xml: Latin-1 in memory, UTF-8 in the XML | `mlt_xml_set_latin1(1)` (ReelEdit sets it on RISC OS): the consumer writes bytes over 127 as UTF-8 (to a file and to a string property), the producer makes attribute values and text Latin-1 again (past 255: '?'); a file that isn't well-formed UTF-8 (one written before, its Latin-1 as it was) is read again as Latin-1 (`XML_PARSE_IGNORE_ENC`, `xmlSwitchEncoding` ISO-8859-1). | RISC OS names and text are Latin-1, and its filing systems keep a space in a name as a hard space (&A0). Such a byte, written into the XML as it was, made libxml2 refuse the file ("Input is not proper UTF-8"): the export of a project with "The Simpsons Movie - Trailer" in it failed ("couldn't be loaded"), as would undo and opening the saved project |
| 0022 avformat: the application's idle decoders closed | `mlt_avformat_prefer_release(name)`: every holder of that preferred decoder not decoding now closes it, as an idle one handed over does (it opens the default decoder at its next picture, and may claim a place again); how many. | The VideoCore's memory is shared with the encoder of a proxy or export run by a second copy of ReelEdit: with the editor's two decoders open, a proxy's encoder stalled and an export's couldn't start ("Input enable: ENOSPC"). The editor closes its idle ones when a child starts (`src/riscos/children.c`) |
| 0023 avformat: far seeks in a Matroska file with no index | New mkv_index.c, `mlt_mkv_index_for(ctx, stream, ts)`, called before `av_seek_frame` in seek_video and seek_audio: when the index has nothing within 20 s before the target, a Cluster is found by reading a little of the file where the target should be (the file's average rate; ID 1F43B675, its size, any CRC-32, Void, Position or PrevSize, then its Timecode E7; none recognised within 4 MB: given up, the seek as it was), the guess moved until one is 12 to 42 s before the target, and that cluster added to the index (`av_add_index_entry`). The demuxer then goes straight there and reads a few seconds, indexing the keyframes it reads as before. Only for Matroska; files with Cues are untouched. | A Matroska file written without Cues (by a muxer writing to a pipe, or some rippers) has no index, and FFmpeg 5.1's demuxer seeks by reading every cluster from the start to the target: 79 MB of a 140 MB file for a seek to the middle, minutes from a network share, the editor frozen (Reel froze the same way on a NAS: riscos-ffmpeg's handoff). A byte seek doesn't help: the demuxer ignores it. A 600 s test film, with and without its Duration: about 1 MB read a seek, the same pictures as the indexed copy, forwards and back |
| 0024 avformat: mkv_index refined | The cluster search reads with the demuxer's own AVIOContext (put back where it was) into a buffer of its own each call; the byte guess is interpolated between the nearest known places either side of the target (index entries, then the clusters it finds), not the whole file's average rate; the log line counts the looks. | From riscos-ffmpeg's review of the same fix in Reel: a static buffer would be shared by two producers seeking at once; a second open per far seek is another open on a network share and fails for custom IO; interpolating narrows quickly once the index has places (a sequence of seven seeks, forwards and back, took one look each) |
| 0025 avformat: mkv_index, a guess that finds nothing | A guess where no cluster is found within LOOK bytes is taken as the top of the range, and the next guess is half way back to the last known place (while more than two LOOKs are left), instead of giving up. | Reel had the same fix (riscos-ffmpeg afe3ef1, Ralph's issue #3): a 6.6 GB rip on a share that reads only to 2 GB gave up at the first guess past 2 GB, and the demuxer then read from the start. project_test's long-tail.mkv (long-void.mkv with as much again of zeros after it) shows it: a seek read 20 MB before, under 14 MB with it |
| 0026 framework: slice threads without MLT's other threads | `mlt_slices_set_workers(count, attr)`: with `MLT_NO_THREADS`, slices get `count` worker threads made with an attribute the program sets up, the caller taking jobs as well; 0 runs them on the caller again (a pool made before is ended, its threads joined, as at MLT's clean-up). swscale's own threads stay at 1 while MLT's threads are off. | ReelEdit's `mwc.c` gives MLT's slices MWC's other cores (`pthread_attr_setmwc_np`). Without MWC it doesn't call it, so slices run on the caller: still one core, as 0002 made it |
| 0027 core, avformat: yuv420p paths in slices | `composite_yuv420p`, `dissolve_yuv420p`, `luma_composite_yuv420p` and `mlt_fast_scale_plane`'s bilinear pass run as slices of rows (a job per 16 rows at most, one a thread), each with buffers of its own made before any row changes. | With 0026's workers they use MWC's cores. On one thread there is one job, the whole picture, as before. project_test's `slices()` gets the same pictures to the bit with 3 workers as with none |
| 0028 framework: a call for each slice worker made | `mlt_slices_set_worker_made(made)`: `made` is called with each worker's `pthread_t *` just after `mlt_slices_set_workers`' pool makes it (NULL: nothing). | ReelEdit's `mwc.c` names its workers "MLT slices" for !Cores (`pthread_setname_np`) and, with MWC level 16's priorities, raises them to +4 (`pthread_setschedparam`): an attribute can't do either before UnixLib counts the program as using MWC |

## UnixLib

From 0.3-test92 ReelEdit is built with riscos-crossdev 1.19, whose
toolchain has riscos-unixlib 5.0.3.17 (released: poll and select on worker
cores, sigsuspend, and `pthread_setname_np`, which names the slice workers).
0.3-test91 and 0.3 Beta 4 used crossdev 1.18 with UnixLib 5.0.3.16.
0.3-test89 and test90
used crossdev 1.17 with UnixLib 5.0.3.15, which can lose a thread's
registers when it carries on after a SIGSEGV/SIGILL handler (ReelEdit sets
none, but its threads now run beside core 0's); 0.3-test86 to test88
used crossdev 1.16 and UnixLib 5.0.3.14. They give MWC's thread calls
(`pthread_mwc_default_np` and `pthread_attr_setmwc_np`, used by
`src/mwc.c` and `src/mwcwrap.c`), and the 5.0.3.13
work below (faster small copies, NEON `memchr`/`memcmp`, the HAL's
microsecond monotonic clock). `build/use-unixlib.sh` isn't needed for it;
it stays for trying a newer UnixLib than the toolchain's.

Before that, from 0.3-test55 ReelEdit was linked with riscos-unixlib 5.0.3.12 (5.0.3.11's
thread, memory and socket fixes and faster string functions, with its
data word aligned), in riscos-crossdev 1.14's toolchain (GCC 10.2), whose
own UnixLib is 5.0.3.11 with the same headers. (0.3-test54 had 5.0.3.11
on crossdev 1.13; test55, 5.0.3.12 on 1.13.) `build/fetch-sources.sh`
fetches the library from riscos-unixlib's v5.0.3.12 release.
`build/use-unixlib.sh` puts the release's `libunixlib.a` (and headers) in a
copy of the toolchain, `out/toolchain`.

0.3-test83 was built with riscos-unixlib 5.0.3.13-rc2's library (from its
release folder: it isn't on GitHub yet), to measure it on the Pi: faster
small `memcpy`/`memmove`, NEON `memchr`/`memcmp` on long blocks, and a
monotonic clock read from the HAL's timer (1 us on a Pi 4), which the
"time a picture" log lines now use. `build/SOURCES` and `.riscos-deps` stay
at 5.0.3.12 until 5.0.3.13 is released; then they move to it.

- **Aligned data.** 5.0.3.10 and 5.0.3.11's released `libunixlib.a` had
  four objects whose `.data` had alignment 1 (`_exist.o`, `_riscosify.o`,
  `_profile.o`, `_signal.o`): a word there can land at an odd address, and
  on a Pi UnixLib's start-up then aborts before `main` ("abort on data
  transfer"; Groove and YTDL were hit). 5.0.3.12 fixes it in UnixLib's
  sources (D2, from ReelEdit's report). `build/align-data.py` stays in
  use-unixlib.sh as a guard: it sets any such section's alignment to 4
  (one byte of its header, the contents unchanged) and changes nothing in
  5.0.3.12. crossdev's `check-data-align.py` must then pass on the
  library, crt0 and the programs (`check-all.sh` runs it from 1.13).
- **Nothing else changes for ReelEdit.** It has no `__thread` or
  `thread_local` (from 5.0.3.11 they are one per thread); neither has the
  FFmpeg devkit, and none of it calls `sysconf`.

UnixLib 5.0.3.3 has no `pthread_attr_setscope`, `pthread_attr_setinheritsched`
or `pthread_attr_setschedpolicy`, nor their constants. `build/riscos-compat.h`
gives MLT versions that accept and do nothing (UnixLib's threads have one
scope and no policies). With `MLT_NO_THREADS` they're never reached.

## Build settings

- `-mfpu=vfpv3 -mfloat-abi=hard -fstack-clash-protection` are repeated in
  `CMAKE_C_FLAGS`: setting it replaces the toolchain file's defaults, and
  without them crossdev's stack-probe check found 5 large frames unprobed.
- `-D_FILE_OFFSET_BITS=64`: video files over 2 GB.
- The FFmpeg libraries are added at the end of every link
  (`CMAKE_C_STANDARD_LIBRARIES`), in dependency order, so the static
  libraries resolve.
- libxml2 (for the xml module) is built without threads, network, iconv or
  zlib, and installed into the merged devkit, where CMake's searches look.
- `USE_AVDEVICE=OFF`: riscos-ffmpeg's libavdevice needs EGL.

## Checks

crossdev's `check-all.sh` passes on melt: static, every frame of 4 KB or
more probed, no VFPv4, UnixLib consistent.

`check-unaligned.sh` finds 72 casts in MLT's sources (59 before the plus
module was built in) that raise the alignment a pointer needs. Each was looked at; they are listed in
`build/unaligned-safe.txt`, and a new one fails the build:

- **16-bit image planes** (`uint16_t *` from a plane pointer: `mlt_image.c`,
  most core filters, `transition_luma.c`, `filter_avcolour_space.c`): image
  buffers come from `mlt_pool_alloc` or `av_malloc`, aligned to 16 bytes, and
  the 16-bit formats' strides and plane offsets are even. The plus
  module's (`filter_hslprimaries`, `filter_hslrange`, `filter_lift_gamma_gain`,
  `filter_shape`, `filter_spot_remover`, `filter_strobe`) are the same:
  RGBA64 pictures and 16-bit alpha masks from the frame.
- **Audio** (`filter_audiochannels.c`, `int16_t`/`int32_t`/`float`): audio
  buffers are allocated aligned, and the planar offsets are whole samples;
  plus's `producer_blipflash.c` and `producer_count.c` (`float`) fill the
  frame's own audio buffer.
- **FFmpeg side data** (`producer_avformat.c`: the display matrix, spherical
  mapping, hardware frames context): FFmpeg allocates these with `av_malloc`.

Not yet done: the QEMU layer (MLT and the tests built for ARM Linux and run
with the alignment trap on), as riscos-ffmpeg does for its own code.
