# ReelEdit: design

ReelEdit is a video editor for RISC OS: a Wimp program in C, with the MLT
framework as its engine (patched for RISC OS, see `patches/mlt`) and the
Raspberry Pi's video hardware through riscos-reelhwaccel. This page says
what it borrows from the editors people already know, what it changes to
fit RISC OS, and the rules that keep the rest of the desktop running while
it works.

## What it borrows, and from where

| Idea | From | In ReelEdit |
|---|---|---|
| The project is MLT XML | Shotcut, Kdenlive | Projects open in Shotcut and Kdenlive on other machines, and theirs open here when they use only what ReelEdit supports (core, avformat, xml and normalize services). Unknown services are kept and shown as "not supported here", never dropped. |
| A main storyline that closes up after a delete | Final Cut Pro (the magnetic timeline), Shotcut (ripple) | Track V1 ripples by default: delete or trim a clip and everything after it moves. A Ripple toggle on the toolbar turns it off. Tracks above V1 never ripple. |
| Overlap two clips to cross-fade them | Shotcut | On the same track: drag from the white mark at the bottom of a cut, and the clips overlap by as far as you drag; the overlap becomes a dissolve, which is exactly MLT's playlist mix. (Done from the cut's corner rather than by dragging a clip's start, which trims.) D makes a one-second dissolve at the cut nearest the playhead from the clips' spare frames, as Premiere's and Resolve's at-the-cut dissolves do, so nothing moves. |
| Effects from the clip's context menu, each a box over what it covers | Premiere, Resolve (a transition is a box over the cut), Shotcut (fades) | Menu over a clip on the Timeline: Fade in, Fade out, Dissolve from the clip before, into the clip after. A fade is a box along the top of the clip over the frames it covers, a dissolve a band between the clips; an effect's inner edge or ends drag to change its length. While dragging, the Viewer's picture is made only when the pointer rests, so the Timeline keeps up on the Pi. |
| Mark in and out | Avid, Premiere, DaVinci Resolve | I and O mark a stretch of the Timeline (shown on the ruler); Shift-I/O go to the marks, Return plays in to out; ' Extract and ; Lift (Premiere's keys) take the stretch out, closing up or leaving a gap (0.3). Then insert and overwrite: a source range (marked in a Clips window, 0.4) put at the playhead (three-point editing). |
| Pictures and videos over the video on a track above it | Shotcut, Premiere (V2 and up), Final Cut (connected clips) | V2, above V1: a PNG (with alpha), JPEG or sprite dropped there is an overlay, shown for 5 seconds; a video dropped there is a picture in the picture (bottom right, a third of the size), its sound mixed with V1's by a mix transition, trimmed as a clip is; dragged to move or trim; its menu places it (full frame, centre, corners, lower third), sizes it, sets its opacity, fades it. Saved as MLT composite transitions, the pictures as qimage producers as Shotcut saves them (not tried in Shotcut yet; plain melt reads the pictures through avformat, which here loses their alpha past the first frame). Sprites are saved as PNGs beside their files first. Titles drawn with the Font Manager (to come) will be overlays too. |
| J, K, L to shuttle | every professional editor | J back, K stop, L forward; pressed again they go faster (x2, x4). |
| Split at the playhead | Shotcut (S), Resolve (blade) | S splits the selected clips at the playhead, or all of them when none is selected. |
| Trim by dragging an edge, seeing that frame | Resolve, Shotcut | While an edge is dragged, the Viewer shows the frame at the edge. |
| Proxies for heavy media | Kdenlive, Resolve | A clip the Pi can't decode in real time (not H.264 or HEVC, or over 1080p H.264) gets a 720p H.264 proxy, made in the background. Export always uses the original. |
| Export presets, running beside the editing | Shotcut, !FFmpeg's Convert window | Export is melt in a TaskWindow (pre-emptively multitasked), with a progress bar; editing carries on meanwhile. |

What it leaves out at first: colour grading, keyframed effects other than
volume, multicam, motion tracking, GPU effects. MLT has most of these; they
come later if the Pi can run them.

## How it looks on RISC OS

RISC OS's Style Guide takes precedence over habits from other systems where
they disagree.

- **Icon bar.** Select opens a new project. Dropping video files on the icon
  opens a new project with them on V1, in the order dropped. Menu: Info,
  Choices..., Quit.
- **Windows, one set per project** (closing the Viewer or the Timeline
  closes the project, asking first if it has changes; 0.2 has the Viewer,
  with a toolbar, and the Timeline):
  - **Timeline**: tracks (V2, V1, A1, A2 to start with), a ruler, the
    playhead; a toolbar pane above it (tools, Ripple, snapping, zoom). The
    project's title bar shows its file name and a `*` when it's modified, as
    any RISC OS document does.
  - **Viewer**: the picture, through a hardware overlay; transport controls in
    a pane below it; source/project switch. It can be any size: the overlay
    scales on the GPU.
  - **Clips**: the media in the project, with thumbnails and durations. Files
    dragged from the Filer land here, or straight on a track at the point
    they're dropped (`Message_DataLoad` carries the position).
  - **Inspector**: the selected clip's settings (in/out, speed, volume,
    fades), as a ordinary dialogue box with writable icons.
- **Mouse**: Select selects and drags, Adjust adds to or removes from the
  selection, Menu opens the menu for what's under the pointer. Dragging a
  clip with Adjust held moves it without snapping.
- **Saving** is the RISC OS save box: F3, or the menu's Save, offers a
  draggable file icon. A project has its own filetype (an MLT XML file
  inside; to be allocated).
- **Keys** (when the Timeline or Viewer has the caret):

  | Key | Does | Note |
  |---|---|---|
  | Space | Play / stop | |
  | J, K, L | Shuttle back, stop, forward | |
  | Left, Right | One frame back, forward | ⇑ for one second |
  | Home, End | Start, end of the project | |
  | I, O | Mark in, out | |
  | S | Split at the playhead | |
  | Delete | Delete the selection (ripples on V1) | ⇑Delete: leave a gap |
  | ^C, ^X, ^V | Copy, cut, paste clips | Style Guide shortcuts |
  | ^K | Delete without the clipboard | Style Guide shortcut |
  | ^A | Select all | |
  | ^Z | Clear the selection | **Not undo**: the Style Guide gives ^Z to Clear |
  | F8, F9 | Undo, redo | Style Guide function keys |
  | F3 | Save | |
  | F1 | Help | |
  | Escape | Cancel a drag or an operation | |

  No Alt shortcuts (the Style Guide reserves Alt).

## Working fast: the editing UX

ReelEdit should feel like the editors people already know (Final Cut Pro,
Premiere Pro, DaVinci Resolve, Shotcut), be quick to drive from the
keyboard, and still be a RISC OS program. Where those editors agree, ReelEdit
does the same; where RISC OS's Style Guide says otherwise (^Z, F8/F9,
the save box, Menu for menus), the Style Guide wins.

**Principles**

1. **The playhead is always where the action is.** Split, ripple trims,
   inserts and the Viewer all work at the playhead. Moving it must be easy
   everywhere: click or drag the ruler, grab the playhead line itself, click
   empty track space, Up/Down to the previous/next cut, Left/Right a frame,
   J/K/L.
2. **Every action three ways**: a key (shown in the menu beside it), the
   menu, and for the common ones a toolbar button. Interactive help
   (`Message_HelpRequest`, shown by !Help) on every button and window part,
   which is RISC OS's tooltip.
3. **Direct manipulation on the Timeline**: drag clips to move them (an
   insertion line shows where they'll land), drag a clip's edge to trim it
   (the Viewer shows the frame at the edge), drop files where they should go.
   The pointer shape says what a drag will do (move, trim, scrub).
4. **Snapping** (N, toolbar toggle, Adjust-drag to override): the playhead,
   clip edges and drops snap to cuts and to the playhead.
5. **Magnetic V1** (Final Cut): deleting or trimming on V1 closes the gap;
   Shift-Delete lifts and leaves one.
6. **Undo everything** (F8, redo F9; many levels), so trying things is safe.
7. **Clear selection display**: a selected clip keeps its colour with a bright
   outline (filling it orange hid its name and its neighbours, Pi test).
8. **Readable time**: the ruler's marks never overlap; the playhead's
   timecode shown on the ruler beside it; clips show name and thumbnails (at
   their start, then along them when there's room), audio its waveform.
9. **Zoom that keeps your place**: + and - zoom about the playhead,
   Shift-Z (and `\`) fits the project, Ctrl with the scroll wheel zooms about the
   pointer, the wheel alone scrolls.
10. **Never lose work**: autosave to Choices every few minutes while changed;
   after a crash, offered back at the next start.

**Keys** (beyond the table above; the same in the Viewer and the Timeline)

| Key | Does | Like |
|---|---|---|
| Up, Down | Previous / next cut (edit point) | Premiere, Final Cut, Resolve, Shotcut |
| Shift-Left, Shift-Right | One second back / forward | |
| Q, W | Ripple trim the clip's start / end to the playhead | Premiere |
| N | Snapping on / off | Final Cut, Resolve |
| Shift-Z, `\` | Zoom the Timeline to the whole project | Final Cut, Premiere |
| +, - | Zoom the Timeline in / out about the playhead | |
| I, O; Shift-I, Shift-O | Mark in / out; go to them | everywhere |
| Return | Play from the in mark to the out mark | |

**Order of work** (each a test build): undo/redo, Up/Down, Q/W, playhead
grab, selection outline, snapping, interactive help, wheel zoom (0.2, done
in 0.2 test 2); trimming by dragging edges with the Viewer showing the edge
frame, moving clips by dragging (0.3 test 1), dissolves by overlap, fades, I/O marks (0.3); thumbnails and waveforms, the
Clips window, autosave (0.4); then audio tracks, V2 and overlays, titles,
export.

## Keeping the desktop running

RISC OS multitasks co-operatively: while ReelEdit holds the CPU, nothing
else on the desktop moves. These rules keep that time short.

1. **No threads of MLT's own.** MLT is built with `MLT_NO_THREADS`: it
   renders a frame when ReelEdit asks for one, on ReelEdit's own time.
   (Tested on Linux: no `pthread_create` at all while playing a project.)
   The one exception is with MWC loaded: a frame's slices (bands of rows)
   then go to worker threads on MWC's other cores while ReelEdit's thread
   takes its share and waits for them. See "Other cores (MWC)".
2. **At most one picture per poll.** Each null event renders at most one
   frame. While playing, ReelEdit asks for its next null event at the next
   frame's time (`Wimp_PollIdle`), not sooner.
3. **Nothing when nothing happens.** Stopped, with every thumbnail made, ReelEdit
    masks out null events: no CPU at all.
4. **Behind? Drop pictures, not sound.** When rendering falls behind the clock,
   the pictures in between are skipped (their sound is still taken, so it
   doesn't stutter); a hardware decoder is told with `drop_before` so it
   doesn't copy them out.
5. **Scrubbing renders only the newest position.** Positions asked for while a
   frame is being made replace each other; only the latest is drawn.
   **Shuttling faster shows fewer frames, not more:** at x2 and x4 every
   second or fourth frame, so no more pictures a second are made than at x1
   (Viewer test 2: at x4 every frame was made and each waited for the
   overlay's vsync, the desktop asleep 1% of the time). **Backwards**, a
   frame on its own is decoded from its keyframe (a long-GOP AVI on the Pi:
   one picture every 1-1.5 s, the desktop held each time), so runs of up to
   32 frames (48 MB) before the one due are decoded forwards, one a poll,
   kept and shown going back.
6. **Preview at the project's size; the overlay scales it.** Rendering at a
   smaller size costs a software scale per clip, which on Linux made a half-size
   preview slower than full size (21 against 13 ms a 1080p picture). The
   hardware overlay scales for nothing. Half size stays an option, to be
   measured on the Pi, for projects whose effects cost more than the scaling.
7. **Long jobs in a TaskWindow.** Export, proxies and audio waveforms for long
   clips run as melt in a TaskWindow, which RISC OS switches pre-emptively.
   ReelEdit reads their progress from `TaskWindow_Output`, as !FFmpeg's
   Convert window does.
8. **Background work in slices.** Thumbnails and short waveforms are made one
   item per null event, only while stopped.
9. **Sound is the clock** while playing, through SharedSoundBuffer, as in Reel.
   The engine takes the sound 0.4 s ahead of the picture (a few frames'
   a poll, without decoding their pictures), and steers the picture clock
   to what StreamManager says has been heard: a quarter of the way each
   time its reading moves (a block, 46 ms), the whole way when more than
   0.1 s out (as reelcore). Pictures left out cost nothing for the sound.
10. **Nothing copied or converted that needn't be.** MLT copies each picture
    once, into its own buffer; its image cache (two more copies) is off, so
    ReelEdit's player keeps the few pictures it has just shown, for stepping
    back a frame without decoding again. That one copy matters: reading a 1080p
    picture out of the VideoCore's (cacheable) buffers takes 1.4 ms alone but
    about 9-10 ms while the VideoCore is decoding the next one
    (riscos-reelhwaccel's VCDecTest 0.3; engine test 4 found 9.7 ms, against
    2.3 ms from the ARM decoder's pictures). Reel copies once, from the
    VideoCore's buffer straight into the overlay; through MLT it's into MLT's
    buffer, then the overlay (about 2 ms more, from ordinary memory). Worth
    doing in the Viewer: when a frame is a single clip with no effects, copy
    from the decoder's frame (kept by reference, patch 0005) straight into
    the overlay. Otherwise MLT costs about 2-3 ms a picture more than
    FFmpeg alone.
    **Nothing converted either.** Decoded video is yuv420p, and so is
    what the overlay and the VideoCore's encoder take: MLT is patched (0005) so
    pictures stay yuv420p from the decoder to the screen or the encoder,
    including through a dissolve. Each conversion of a 1080p picture costs more
    on the ARM than the VideoCore takes to decode it.
11. **Hardware decoders.** H.264 is decoded by `h264_reelhw`, FFmpeg's
    decoder over riscos-reelhwaccel's hwvideo, which uses the machine's own:
    the VideoCore (vcdec) on a Pi, the i.MX6's VPU (coda) on an ARMX6. It
    takes the same options as `h264_vchiq` did (`drop_before` built in) and
    refuses at open (ENOSYS) where there is none, so the ARM decodes. HEVC
    goes to `hevc_hwdec` (hevcdec, the Pi 4's HEVC block): this FFmpeg has
    no hwvideo HEVC decoder yet. Exports use `h264_encvchiq` (vcenc).
12. **One VideoCore decoder, handed from clip to clip.** On a Pi 4 with
    `gpu_mem=128` a second `h264_reelhw` decoder opens but never gives a picture,
    and four or more can stop the VideoCore answering (riscos-reelhwaccel's
    measurements, 2026-10-20). MLT (patch 0004) opens a clip's decoder only
    when its first picture is needed, keeps one open, and hands it to another
    clip once the holder has gone 5 pictures unused, closing the old one
    first. In a crossfade the incoming clip is decoded on the ARM until the
    outgoing one finishes. Decoders still open at exit are closed: nothing
    else would free them before a restart. ReelEdit can do better than this
    rule, since it knows the timeline: give the decoder to the clip that will
    play longest, and hand it over at a cut rather than after one.

Targets, measured on a Pi 4 (gpu_mem=128) by the engine test, `!MLT.Test`
(test 5, 2026-10-21): a busy 1080p H.264 clip (random noise, 8 Mbit/s)
usually takes 10.1 ms a picture through MLT on the VideoCore (FFmpeg
alone: 12.4 ms average) and 43 ms on the ARM (FFmpeg alone 50.7 ms); the
crossfade project 11.3 ms (VideoCore) and 10.5 ms (ARM, flat colour); an
export of 450 frames 20 s, two of them the VideoCore decoder's 2 s start
(riscos-reelhwaccel is looking at that). The polling and idle targets
need the Wimp front end.

| Case | Target |
|---|---|
| 1080p25 H.264, one track, preview | 25 fps, VideoCore decoding |
| 1080p25 dissolve between two H.264 clips | 25 fps, full size |
| Longest time between two polls while playing | under one frame time (40 ms at 25 fps) |
| CPU used while stopped | none |

## Other cores (MWC)

With MultiWorkerCores (MWC) loaded, a Pi 4's other three cores can run a
program's threads. ReelEdit uses them for the one job that is all
arithmetic and runs on the ARM for a long time: a software video encoder
in an export, render or proxy (libx264 above all: 42–60 s for a minute of
360p on core 0 alone).

- **What moves:** only the encoder's own threads. `mwcwrap.c` stands in for
  `avcodec_open2` (the linker's `--wrap`, so MLT's calls go through it too):
  opening a software video encoder, it sets UnixLib's
  `pthread_mwc_default_np(1)`, gives the encoder as many threads as there
  are cores (`sysconf(_SC_NPROCESSORS_ONLN)`, at most 8; MLT asks for 1
  without threads of its own), opens it (x264 and FFmpeg make their threads
  then), and sets it back to 0. The child says "the encoder libx264 ran 4
  threads on MWC's cores".
- **What stays on core 0:** everything else. MLT has no threads
  (`MLT_NO_THREADS`), the editor is a Wimp task (MWC refuses `Wimp_Poll`
  from other cores), and the VideoCore's decoders and encoder enter SVC on
  every call, which MWC would forward to core 0 anyway (ReelHWAccel's rule:
  keep them there). `h264_encvchiq` and any encoder marked as hardware
  are never given threads.
- **Without MWC nothing changes** (MWC's rule: a program must still work on
  one core). `MWC$Level` unset, `ReelEdit$MWC` set to 0, a UnixLib without
  `pthread_mwc_default_np` (weak), or one core: the encoder opens as before,
  with one thread on core 0. !Run doesn't ask for MWC.
- **Software decoders in the children.** An export, render preview or proxy
  (`re_export_main` sets `re_mwc_children(1)`) gives a software video
  decoder that can use threads (frame or slice threads) the same cores: it
  decodes what the hardware refuses (other codecs, a second video at once)
  and everything after the VideoCore's encoder has stopped. The editor's
  own decoders (thumbnails, waveforms, playback) are left as they were. The
  child says "N software decoders ran their threads on MWC's cores".
- **The hardware's codecs are known by name too** (`re_mwc_hardware`):
  `h264_vchiq`, `h264_reelhw`, `hevc_hwdec` and `h264_encvchiq` don't all
  set `AV_CODEC_CAP_HARDWARE`.
- **The cores** come from `MWC$Cores` (this core included). UnixLib's
  `sysconf` counts MWC's workers only once the program has asked for MWC,
  so it says 1 before the open: test87 ran libx264 with one thread because
  of it. Without `MWC$Cores` (an older MWC) `sysconf` is asked with MWC
  asked for.
- **MLT's slices** (patches 0026, 0027; `re_mwc_slices`, called by
  `re_mlt_start`): MLT gets `MWC$Cores - 1` worker threads, made with
  `pthread_attr_setmwc_np(1)`, for its slices of a frame: the yuv420p
  composite (picture-in-picture, titles, logos), dissolve, luma wipe, the
  preview scaler, brightness and the producer's colour conversion.
  ReelEdit's own blur, colour and LUT filters cut their work into the same
  bands (`slices.c`: rows, or columns for the blur's vertical passes), and
  from 0.3-test92 sharpen, vignette and mirror (`fx.c`), Sketch
  (`looks.c`'s charcoal), the yuv420p green-screen key (`chroma.c`), the
  moving transitions (`moves.c`: each luma row with the chroma rows of the
  even ones) and `re_scale_plane` (`scale.c`: motion, reframing, stills;
  each band with a mixed row of its own).
  ReelEdit's thread takes a band too and waits on a condition variable for
  the rest. Only arithmetic on the band's own rows runs there: no SWIs, no
  Wimp, no decoders. The threads are joined at exit (`re_mwc_slices_end`).
  - **Single core:** without MWC (or with `ReelEdit$MWC 0`) nothing is made
    and every slice runs on ReelEdit's thread as one band, exactly as
    before: the same code path, the same pictures.
  - **Measured** (Pi 4, MWC 1.18): a 59 s project of the test clip with a
    blur, colour, a soft circle wipe and 20 s of picture-in-picture exported
    with libx264 in 20.4 and 20.1 s, against 21.9 and 22.0 s for test89
    (encoder threads only) and 41.2 s with `ReelEdit$MWC 0`. The two MP4s
    (test89, test90) are the same to the byte.
  - **Tested** (project_test `slices()`): 18 pictures (a dissolve, a soft
    circle wipe, picture-in-picture, the blur, colour and a LUT, a 1440p
    clip scaled for a preview) are the same to the bit with 3 workers as
    with none, ReelEdit's bands were shared out, and `re_mwc_slices` makes
    2 workers for `MWC$Cores` 3 and ends them.
- **Names and priority** (patch 0028, `mwc.c`'s `made`): each slice worker
  is named "MLT slices" (shown in !Cores; UnixLib 5.0.3.17 on, 15
  characters at most) and, when `sched_get_priority_max(SCHED_OTHER)` says
  MWC's priorities are there (MWC 1.17, level 16, once the program has a
  worker), set to +4 (`RE_MWC_SLICE_PRIORITY`): the frame's thread waits
  for its slices, while the encoder's threads run ahead on their own.
  `ReelEdit$MWCPriority 0` leaves them at 0. Without MWC, or with an older
  one, the range is 0 .. 0 and nothing is asked. The export's log says
  which ("MLT's slices ran on 3 of MWC's cores, a step above normal").
  libx264's and FFmpeg's own threads are made inside `avcodec_open2`, and
  ReelEdit never gets their handles, so they keep no name and priority 0.
- **Measured** (Pi 4, MWC 1.18, 0.3-test92; a 55 s project of the test clip
  in four quarters, sharpened, vignetted, sketched and mirrored, with a
  push, a zoom and a dip to black between them):
  - Playing (bench, 800 pictures at 640x360): 3.4 ms a picture (usually
    2.5) both times, against 3.9 (usually 3.0) for test90's code and 4.4
    (usually 3.9) with `ReelEdit$MWC 0`.
  - Exporting with libx264: 19.1 and 19.0 s, against 20.2 and 19.4 s for
    Beta 4, and 42.5 s (Beta 4: 42.9 s) with `ReelEdit$MWC 0`; the encoder
    is most of the time. The slices at normal priority
    (`ReelEdit$MWCPriority 0`): 19.1 and 19.6 s, so the +4 made no
    difference that shows. The MP4s are the same to the byte with and
    without the priority and with Beta 4 (and, with `ReelEdit$MWC 0`, test92
    and Beta 4 the same as each other).
- **Tested** (project_test `bands()`): sharpen, vignette, mirror, border,
  the blur and two scalings of a noise picture are the same as Beta 4's
  code made them (fixed hashes), alone and with 3 workers; the six moves,
  Sketch and the key (on two testsrc clips) are the same in bands as alone,
  each shared out once. The `mwc` tests check the names, the priority with
  a level-16 range, and none with 0 .. 0 or `ReelEdit$MWCPriority 0`.
- **Tested** (project_test): the calls made around the encoder's open only,
  the thread count, the line said, the children's decoders (and never the
  hardware's), and nothing with `ReelEdit$MWC 0` or without `MWC$Level`.
- **Measured** (Pi 4, MWC 1.18, test89): the 60 s 360p test clip exported
  with libx264 in 38.6 and 37.6 s with MWC (4 encoder threads), against
  59.6 and 59.5 s with `ReelEdit$MWC 0` and 58.3 s for test85; decoded on
  the ARM, 38.3 s against 61.8 s. MLT opens software decoders to probe
  even when the hardware decodes, so the child's count of decoders is
  never 0.

## The parts

| Part | Where | What |
|---|---|---|
| MLT, patched | `patches/mlt`, built by `build/build-riscos.sh` | Engine: timeline model, decoding, mixing, effects, MLT XML, export |
| Engine wrapper | `src/engine.c` | Plays a project from Wimp null events: pacing, skipping, seeking, sound. No RISC OS calls: the display, sound and clock are callbacks, so it's tested on Linux |
| Display | `src/riscos/display.c` | Pictures to VideoOverlay as YV12 while playing with nothing over them; otherwise a 32bpp sprite in the window, converted by swscale (Reel's code). In a mode of 256 colours or fewer the sprite (and previews.c's thumbnails) are plotted with a ColourTrans_GenerateTable table (`re_display_table`, made once a mode): without it they weren't drawn at all |
| Sound | `src/riscos/sound.c` | SharedSoundBuffer and StreamManager (reelcore's code) |
| Project | `src/project.c`, `src/project.h` | The editing model: MLT's tractor with V1 a playlist (Shotcut's layout); add, split, trim, move, remove (ripple or gap), undo (XML snapshots), save and open MLT XML. No RISC OS calls |
| Dissolves | `src/dissolve.c` (shares `src/project_internal.h` with project.c) | Dissolves between clips on V1: MLT playlist mixes made (from spare frames or by overlapping), resized, removed back to the cut they came from; MLT's in-memory links between a mix and its clips made again after every edit and every load (undo restores from XML, which doesn't keep them) |
| Fades | `src/fade.c` (shares `src/project_internal.h`) | Fades from and to black at a clip's ends (picture and sound together, or the sound alone: clipsound.c): MLT brightness and volume filters on the clip's cut (Shotcut's fadeIn/OutBrightness and Volume), kept to the clip's ends after every edit; a split gives the fade out to the second part; none at an end in a dissolve |
| Clip sound | `src/clipsound.c` (shares `src/project_internal.h`) | A clip's (or a V2 video's) sound on its own: its level (Shotcut's audioGain volume filter, level in dB, +12 to -36 from the menu), muted (a volume filter, gain 0, reeleditMute), or faded without the picture (the fade's volume filter alone); a dissolve's clip ends muted as their clips are, after every edit and load; a split keeps the mute on both parts. Menu: Sound (Mute, Fade in, Fade out, Volume, and on a clip's, Detach the sound: `src/detach.c` puts the same cut of the same producer on an audio track with its level, fades and clean-up, and mutes the clip, one undo) on the clip's and the overlay's context menus; drawn as a red line (muted) or green wedges along the clip's bottom |
| Audio tracks | `src/audio.c`, `src/track.c`, `src/riscos/audiotracks.c` | A1, A2... below V1: playlists marked "shotcut:audio" (Shotcut's audio tracks), their pictures hidden ("hide" 1), each mixed with V1 by a core mix transition (made again after every edit; not if the project mixes it already). A sound dropped where one plays goes on the next track with room for all of it (a new one if none), so effects stack. Sounds move, trim, mute, fade and take a level as overlays and clips' sound do; an empty last track goes. track.c is the shared code of V2's and the audio tracks' separate items (slots, room, move/trim). The Timeline grows a row per track, and one more to drop on; Menu over a sound: Mute, Fade in, Fade out, Volume, Delete |
| Layout | `src/riscos/viewer.c` | The editor is one workspace: the Timeline most of the screen's width (90%), the Viewer centred above it at a share of the screen's width (View > Viewer size: Small 35%, Medium 50%, Large 65%), so the picture costs what it must while the tracks have room |
| Autosave | `src/riscos/autosave.c` | After an edit, a project with changes not saved is copied (MLT XML) to <Choices$Write>.ReelEdit.Autosave, at most every half minute, with its file's name in AutosaveFor. Saving, closing (kept or discarded) and quitting take the copy away; one left means ReelEdit stopped. Opening the editor then asks: Recover (the project as it was, still to be saved, its name kept) or Discard |
| Clips and three-point editing | `src/source.c`, `src/riscos/clips.c` | The Clips window (View > Clips..., Ctrl-B): the project's clips list (every clip put on the Timeline, and files dropped on it), saved as the tractor's `shotcut:reeledit_bin`. Double-click (or Return) shows a clip in the Viewer as a source: I and O mark it, `,` inserts and `.` overwrites its marked frames on V1 at the project's playhead, which then moves after them; Escape goes back to the project. A row dragged to the Timeline is put there as a dropped file (on an audio row, its sound). Delete takes a clip off the list. Neither edit goes into a dissolve |
| Thumbnails and waveforms | `src/media.c`, `src/riscos/previews.c` | V1 clips show their first frame, and their last when there's room (Premiere's head and tail); their sound's waveform runs along their bottom, a sound's along it on an audio track, drawn in dB (48 dB to full scale) at the clip's level and through its fades (none when muted). Made with FFmpeg's software decoders (not the VideoCore's, kept for playing), on null events while nothing plays or is dragged, at most 4 cs at a time, what was last asked for (in view) first; thumbnails before peaks. Until a thumbnail is made, the nearest made of its file stands in. Thumbnails are kept (96, least recently asked for go), peaks (a byte a frame) for every file; a file that can't be read isn't tried again; the decoders are closed when there's nothing to make. Plotted from one grid sprite of a megabyte or more (the Pi's small-sprite replot problem). V1 is 160 OS units tall for them |
| Copy and paste; rolls | `src/clipboard.c`, `src/riscos/copypaste.c`, `re_project_roll` (project.c) | Ctrl-C, Ctrl-X, Ctrl-V (Edit menu): the selection (a V1 clip, an overlay, a sound) copied with its fades, mute, level and place; a copy holds its producer (a reference of its own: the original can go) and is pasted at the playhead as one edit: a clip inserted, an overlay where there's room, a sound stacked; a title is made afresh (two titles mustn't share a producer). Pasted, it's selected and the playhead goes to its end. A roll moves a cut, the clips (or a gap) either side trimmed together, the length kept: E rolls the cut nearest the playhead to it (Premiere's extend edit), Ctrl-drag on a clip's edge rolls the cut there. Slip and slide (`src/slip.c`): Ctrl-drag a clip's middle slips it (in and out moved together, kept to the file), Shift-drag slides it (the item before longer at its end, the one after shorter at its start, by the same; either may be a gap); neither next to a dissolve. Within re_project_begin/end, rp_checkpoint and rp_no_edit do nothing (the edit's undo point is begin's) |
| Speed | `src/speed.c`, effects.c's Speed submenu | A clip at another speed is a cut of MLT's timewarp producer ("2:file", "-1:file", as Shotcut makes), made through the loader ("timewarp:2:file") so it has the normalisers (its sound resampled to 48 kHz; made directly, it played silent). Its sound changes pitch with it (pitch keeping needs Rubber Band, not built). Changing a speed keeps the part of the file shown and the clip's start; what follows ripples; fades, mute and level are kept (begin/end: one undo). Not pictures, nor clips in a dissolve. `re_item.speed` (%), `re_item_file_frame` maps its frames to the file's (thumbnails, waveforms) |
| Render previews | `src/render.c`, `src/riscos/renders.c`, `re_engine_set_producer` | Costly stretches (V2 overlays, dissolves, picture fades, clips at another speed; joined within 2 s) are made into MP4 files by the export program (`-export proj file height 2 hw in out`: a cut of the project) one at a time in TaskWindows (txt &52455056), at the engine's preview height. Each stretch has a signature (FNV-1a of everything in it, placed from its start, its sounds too): a preview is found by signature and length, so a V1 stretch moved along by a ripple keeps it, a changed one loses it. While playing, the engine plays a playlist of the project with the rendered stretches from their files (switched back when stopped or edited). The bar under the ruler: red to render, green rendered, amber rendering. Files in <Wimp$ScrapDir>.ReelEdPrv, deleted when the editor closes (at most 64, least recently used go). Rendered with previews' scaling (patches/mlt 0014's scaler: `-export … in out 1`), as the viewer shows them |
| Proxies | `src/proxy.c`, `src/riscos/proxies.c`, `re_export_proxy` | Videos taller than 540 lines or not H.264 (with a known length) get a proxy: 360 lines, a keyframe every 5 frames, H.264 (VideoCore encoder when there is one), the same frames and sound, made one at a time in TaskWindows (`-proxy file out hw`, txt &52455058). The project is made again from its XML with each file's name swapped for its proxy's (a whole property value, or after a timewarp's "2:"; full and current-directory-relative forms), when nothing plays or is dragged; undo and redo restore with the same swap; saves (and so exports, renders, autosaves) swap back, and clips, overlays, sounds and render signatures use the file's name (`re_project_original`). View > Use proxies. Files in <Wimp$ScrapDir>.ReelEdPxy with an Index (proxy, file): deleted on closing the editor and quitting; on opening the editor, a recovered project gets them back (Index), otherwise they are deleted (and render previews' ReelEdPrv too) The Timeline's title gives the one being made's progress. A proxy is scaled as previews are (patches/mlt 0014's scaler, not swscale: half a 1080p proxy's work on Linux), and logs what decoded and encoded it and how fast (`re_export_report`: "proxy: used decoder h264_reelhw, encoder h264_encvchiq, …") |
| Titles over V2 | `src/overlay.c` (the titles' track), `src/riscos/timeline.c` (its row) | Titles made here go on their own track above V2 (V3, marked `shotcut:reeledit_titles`, made with the first title; found by that mark when a project is read, and skipped when looking for V2), so a title can be over a logo or a picture in the picture. Overlays are numbered across both tracks: V2's first, then the titles' (`re_overlay.track` 2 or 3; `rp_overlay_entry`); their composites are planted in that order, so titles are composited last, on top. The Timeline shows the titles' row over V2 only while there are titles there. Older titles on V2 stay there |
| User guide | `src/riscos/guide.c`, `docs/guide/` | The illustrated guide (one HTML page and its pictures, packaged as !ReelEdit.Guide) opened from the icon bar menu, the main menu or F1: `Filer_Run` on its canonical name, so whatever opens HTML here opens it. With no HTML handler, or a text editor as it (Edit, StrongED, Zap), a report says to run a browser once instead |
| Colour | `src/colour.c` | A clip's colour (brightness, contrast, saturation, warmth, midtones; looks are named sets of them) is one `avfilter.lutyuv` filter on its cut (`shotcut:filter` reeleditColour, settings in `shotcut:reeledit_*`), its Y, U and V tables' expressions made from the settings, so it works in yuv420p for a table look-up a pixel. Kept by splits, speed changes, copy and paste; a dissolve's ends are given their clips' colour (`rp_fit_colour`). MLT patch 0012 makes avfilter work with FFmpeg 5.1 The filter is ReelEdit's own (`src/lut.c`, registered over the avformat module's "avfilter.lutyuv"): colour.c's expressions read back and their three 256-entry tables made in C, the same as FFmpeg's to the bit, and the picture looked up where it is; FFmpeg 5.1's lutyuv worked out 65536 values a table each time its graph was made (about 400 ms on the testbed, at the cut into a coloured clip and at each step of a slider) and copied every picture into an AVFrame and back. Any other expression (Shotcut's) is done by MLT's own filter |
| Sound clean-up | `src/soundfx.c` | Pan (core `panner`), rumble (`avfilter.highpass` 100 Hz), voices (`avfilter.equalizer` +5 dB about 3 kHz) and background (`avfilter.agate`) as filters on an item's cut (`shotcut:filter` reeleditPan, reeleditRumble, reeleditVoice, reeleditGate), for clips, video overlays and audio-track sounds; a dissolve's ends get their clips' (`rp_fit_sound_fx`). Only sample-exact avfilters work through MLT's avfilter frame by frame (afftdn, anlmdn, dynaudnorm and the like fail with "Unexpected return format"). `re_normal_level`: the 95th percentile of a stretch of the waveform's peaks to -3 dB |
| Plus module's | `src/effect.c`, `src/key.c`, `src/loudness.c`, `freeze.c`'s countdown | MLT's plus module built in (C++: links -lstdc++). A clip's effect: invert, charcoal or threshold on its cut (`shotcut:reeledit_effect`), kept as colour is. An overlay's key: `chroma` (key, variance; chroma.c's, over plus's: yuv420p, a chroma sample keying its 2x2). The effects' filters are looks.c's (over plus's: yuv420p; charcoal by a table of each q's value, no square root a pixel), and fx.c's own for Blur, Sharpen, Vignette, Mirror and Border (`reeledit_blur` etc., yuv420p, the same at any size; Shotcut leaves them out). The project's loudness: `dynamic_loudness` on the tractor (`discontinuity_reset` on; it starts at its first measurement, then 3 dB a second). A countdown: the `count` producer, its digits drawn by our qtext (title.c, the Font Manager). affine.c registers over plus's affine (MLT logs "Duplicate filter registration") |
| Keyframes | `src/overlay.c` | An overlay's keyframes on its cut (`shotcut:reeledit_keys` "frame:place:size:opacity;..." from its start); `rp_fit_overlays` gives the composite a geometry point at each keyframe and at the fades' ends (boxes interpolated between keyframes, the fade multiplied in), the composite moving straight between points. The Inspector's Place, Size and Opacity set the keyframe at the playhead when there are any |
| Wipes | `src/wipe.c` | A dissolve's luma transition given `resource` "%lumaNN.pgm" (MLT makes the map from the name when there's no file), `softness` and `invert`; none, a plain dissolve. The Inspector's page for a selected dissolve |
| NEON and scaling | `src/neon.c`, `src/scale.c` | ReelEdit's own NEON loops (`neon.h`: built with -mfpu=neon alone, used when the CPU has NEON, each the same as its C to the bit): scale.c's bilinear rows (pan and zoom), chroma.c's key (green screen), looks.c's charcoal sums and Negative. MLT's own (patches 0011, 0013, 0014: mixes, blends, wipes, preview scaling) are used the same way, when ReelEdit sets `MLT_NEON`. `tools/neon_check` tests them all against the C on the machine |
| Pan and zoom | `src/motion.c`, `src/affine.c` | A clip's motion (a kind and how far) is MLT's `affine` filter on its cut, `transition.rect` animated "0=...;-1=..." (rewritten after every edit: MLT writes back the frame numbers it worked out), the filter's in and out the cut's (`rp_fit_motion`), marked as Shotcut's `affineSizePosition`. Dissolve ends hold their clip's last or first rect. `affine.c` is this build's affine, over plus's: in yuv420p the picture asked for at one size for the whole motion (the biggest the rect gets, no bigger than the picture: a still made once and kept) and the part in the frame scaled into it by scale.c; other forms: asked for at the rect's size, the part copied out |
| Crop and turn | `src/framing.c`, `src/reframe.c` | A clip's crop (each edge, % of the picture, up to 45) and turn (degrees clockwise) are our own `reeledit_framing` filter on its cut (left, right, top, bottom, rotate; `shotcut:filter` reeledit_framing: Shotcut drops it), moved before the motion's affine when put on, so the motion moves over the cropped picture. Kept as colour is (split, speed, copy and paste); dissolve ends get their clip's (`rp_fit_framing`). `reframe.c`: the picture below asked for in yuv420p (whatever form is asked for: MLT converts it after), bigger by as much as the crop takes off (no bigger than it is), what's left turned and made as big as fits in the frame, each output pixel looked up bilinearly a row at a time in 16.16 fixed point, black outside |
| Colour LUTs | `src/cubelook.c`, `src/cube.c` | A clip's LUT is MLT's `avfilter.lut3d` on its cut (`av.file` the .cube file, `shotcut:filter` lut3d: Shotcut's LUT (3D)), with our `reeledit_strength` (%). Kept as colour is (split, speed, copy and paste); dissolve ends get their clip's (`rp_fit_lut`). Dropped as a file named `.cube` (`/cube` on RISC OS) on the Inspector or a clip on V1 (`lut_drop` in viewer.c); checked first (`re_cube_check`: 3D or 1D, DOMAIN_MIN/MAX, the right number of lines). `cube.c` registers over the avformat module's lut3d: when the file is first read it makes a 33x33x33 YUV-to-YUV table (points 8 apart, each through RGB by the profile's BT.601 or BT.709, video range, the file's table trilinearly); each pixel's luma is looked up trilinearly, each 2x2's chroma at its mean luma, on a copy of the picture (yuv420p asked for below: MLT converts for other forms) |
| Freeze frames, colour clips | `src/freeze.c`, `src/hold.c` | A freeze frame is a still (`reeleditFreeze`: the file and the frame's time; hold.c opens the file and takes that frame once, at its own size) put in at the playhead through the loader; a colour clip is MLT's `color` producer ("#ffRRGGBB"; the XML reader puts the project's directory before it, so it's read after the last '/'). Both are `picture`s: no speed, no sound |
| Sound out | `src/riscos/sound.c` | SharedSoundBuffer/StreamManager, as reelcore. RISC OS's 16-bit stereo has the right sample in each word's low halfword, so the engine's left, right pairs are swapped as they're queued |
| Inspector | `src/riscos/inspector.c` | A window beside the Viewer (in the workspace: the Viewer and it centred over the Timeline) showing the selection's settings as drawn rows: sliders (a click sets; a drag is followed on null events inside `re_project_begin/end`), buttons with menus (Look, Place), toggles (Mute), tabs (Colour, Sound and Motion for a clip; Overlay and Sound). Ctrl-I, View > Inspector. Edit > Normalise all the sound |
| Logging | `src/riscos/logging.c` | `app_log` writes to <Wimp$ScrapDir>.ReelEditLog only while logging is on: off as standard, turned on and off by the icon bar menu's Logging (kept in <Choices$Write>.ReelEdit.Logging), or set at start-up by ReelEdit$Log (a file, or "off"). On: MLT's and FFmpeg's messages go to it (`re_engine_messages`); off: dropped, and both set to errors only. Again in the same run: added to. With logging off, an old run's log is deleted at start-up (it looked like this run's); a log that can't be opened (another program has it open) is said once, and Logging stays unticked (`lg_said`). Turning it on says where it goes ("Logging to …": ReelEdit$Log can send it elsewhere) |
| Export | `src/export.c`, `src/riscos/exportbox.c` | The project made into an MP4 (H.264 and AAC), an MKV (the same in Matroska), an animated GIF (`gif`, rgb8, no sound, RE_EXPORT_GIF_HEIGHT 480 lines at most unless a size is chosen; filetype &695), or its sound alone (WAV 16-bit, or MP3 by LAME at 128/192/320 kbit/s: `re_export_settings.format`, the child's first argument `-format wav|mp3`, MLT's consumer with `vn`; the child is given no VideoCore decoders): File > Export... (Ctrl-E). Preset sets format, size and quality at once ("Custom" when they match none); the name's ending and the filetype follow the format (&FB1 WAV, &1AD MP3). The video's filetype is AVI's (&FB2), which players know as a video, and its name keeps "/mp4". The project is saved to a scrap copy and !RunImage run again with -export in a TaskWindow (pre-emptive, so editing goes on); its "progress"/"done"/"failed" lines come back as TaskWindow_Output, its end as Morio; Stop sends Morite and deletes the part made. MLT's avformat consumer (no threads: on the calling thread) at the project's size or fewer lines; the VideoCore's h264_encvchiq when VCHIQ is there (bit rate from size and quality), else libx264 (veryfast, CRF), else mpeg4; a file without video tries the next codec. The file icon drags as the Save as box's (savebox.c's sb_drag_file) Exports, renders and proxies are started by `src/riscos/children.c`: their arguments in a scrap file, one a line (`!RunImage -export @file`, read by `re_export_args`), as a name may hold spaces. A render or proxy that says nothing for 90 s (it says its progress four times a second) is stopped (`px_tick`, `rr_tick`; the editor polls every 2 s while one runs). Only one child runs at a time: a proxy or render waits for any other (`app_child_others`), and an export pauses a proxy being made (`px_pause`: made again after) or stops rendering, and starts once it has ended (`ex_tick`). When one starts the editor's idle hardware decoders are closed (patches/mlt 0022), and while it runs all the programs have at most two `h264_reelhw` between them (its encoder needs the room): it's given up to one for a proxy, two for a render or an export (a first argument `-decoders h264_reelhw=N,hevc_hwdec=M`, its limit: 0020), the editor the rest. A child watches MLT's and FFmpeg's messages (`re_export_watch`): on an encoder's error it stops the try at once and tries the next codec (libx264 on the ARM); the VideoCore encoder stopping part way ("No packet from the VideoCore", about one export in three on a Pi 4, with or without other VideoCore users) isn't tried again (a second encoder in the same program stopped after 18 pictures, and after such a stop a new task's start crashed the machine twice): the child says so (`RE_EXPORT_STALLED`) and goes on with libx264, and the editor (`app_child_said`, for exports, renders and proxies) asks once a run for the Pi to be restarted before the next export or other video work; the Export window's status says "Exported (by the ARM)". The VideoCore's decoders went quiet with its encoder, so the try after a stall opens the project again with them out of use (`mlt_avformat_prefer_limit("h264_reelhw=0,hevc_hwdec=0")`): it decodes on the ARM. With MWC loaded, a software video encoder (libx264, mpeg4, gif) runs its threads on MWC's cores (`src/mwc.c`, `src/mwcwrap.c`: see "Other cores (MWC)"). A project or clip it can't read says which check failed: the file isn't there, it couldn't be loaded (its size, and how it starts, printed for the log), or it has no frames; the project's copy, <Wimp$ScrapDir>.ReelEdExp, is kept until the next export |
| Colour keys | `src/colour.c` (keys), `src/lut.c` (per frame) | A clip's colour keys on its colour filter, `shotcut:reeledit_ckeys` "F:b,c,s,w,m;..." (F the file's frame, so splits and trims keep them on the same pictures); the flat settings (av.y etc.) the first key's. lut.c's get_image, keyed: the colour at the frame's position (the parent's, on a cut) by `re_ckeys_at` (straight between keys), its tables made (`re_colour_tables`) only when it changes. Split and dissolve ends get the keys (`rp_cut_copy_ckeys`). The Inspector: Colour keys, Next, Delete; with keys, a slider sets a key at the playhead |
| Moving transitions | `src/moves.c` | MLT's luma transition registered over (luma_init wraps transition_luma_init and its process): unless "reeledit_move" is set (push, slide, zoom, black, white), MLT's luma does the dissolve or wipe; when it is, both clips' pictures are got in yuv420p at the size asked for and the result made per plane at the transition's progress. "invert" sends a push or slide from the left. re_wipes 8..12 (RE_WIPE_PUSH); wipe.c reads and writes the property. Shotcut shows a dissolve |
| Ducking | `src/duck.c`; the Inspector's Sound page, Edit > Duck the music under speech | V1's sound measured frame by frame through V1's own playlist (its mutes, levels, fades and dissolves: `re_project_v1_levels`, the loudest s16 sample of each frame). Over -35 dB is speech; runs closer than 0.6 s joined; the music's volume keys replaced by base, base-12 dB at each run's ends, ramps of 0.3 s (runs joined while they'd make more than RE_VKEYS, now 256). Inside begin/end unless already in an edit |
| Meters | `src/meter.c`, `meters_show` in viewer.c | Each piece of sound given to the queue: its peak per channel and where it is in the stream (`re_meter_add`, a ring of 64). Shown with the controls: the piece being heard (the stream added less what's queued), in dB from -48 to 0, held and falling at 24 dB a second; two icons under the position bar resized (green, orange from -6 dB, red at 0) |
| Ripple all tracks | `src/ripple.c`, Edit > Ripple all tracks | Every edit, whatever it was: V1's items noted at each checkpoint (`rp_ripple_mark`: parent, cut, in, length; forgotten on restore) and compared after it in rp_changed (`rp_ripple`, before the overlays and sounds are fitted): the unchanged items at the start and at the end kept, the point where the end's unchanged items began, and the change in length. V2's, the titles' and each audio track's items at or after the point move by it (made shorter: no further than the gap before them, so the track stays in order), and markers (`rp_markers_write`, no undo point of its own). On in the app (`A.no_ripple`, synced in app_edited), off in the library unless set |
| Project shape | `src/shape.c`, View > Project shape in viewer.c | `re_shapes` (16:9 1920x1080 and 1280x720, 9:16 1080x1920 and 720x1280, 1:1, 4:5, 4:3). Chosen while empty: `p->shape_w/h`, put on the profile by `rp_apply_shape` after `mlt_profile_from_producer` in rp_open_clip (the clip's rate, the shape's size). Chosen later: the profile's width, height and display aspect changed in place (square pixels, rate kept), the engine reopened, the Viewer reshaped (its picture at most 45% of the screen's height: `picture_h`). Not undone; saved as the profile |
| Subtitles | `src/subtitles.c`, `subtitles_drop` in viewer.c | An .srt or .vtt file dropped on the Timeline or the Viewer: each cue a title (re_project_title_add, the default look) at its start frame, cut short to the next cue's start, all between re_project_begin and end. The reader takes SRT and WebVTT (no hours, cue settings, NOTE blocks, CRLF, a BOM), takes out tags and {\an} overrides, puts back the common entities, and turns UTF-8 into Latin-1 ('?' for what Latin-1 hasn't; curly quotes, dashes and the ellipsis made plain); a file that isn't valid UTF-8 is taken as Latin-1. Cues are sorted by start. File > Save subtitles as SRT (savebox.c's SB_SUBTITLES, filetype Text) writes every title back; File > Save a snapshot (sb_snapshot) saves a copy (re_project_save_copy) as "<path>-N", the first N free (re_project_subtitles_write: by start, Latin-1 to UTF-8, CRLF) |
| Titles | `src/title.c`, `src/riscos/titles.c`, `src/riscos/fonts.c` | Text over the video: a picture made from the text (each line by the Font Manager into a 32bpp sprite, its brightness the coverage; blocks on Linux), coloured over a shadow, an outline or a box; an MLT producer registered as "qtext" (Shotcut's text producer's name and properties), a still made again when its properties change (still.c's re_still_made). Put on V2 as an overlay at its own size (overlay.c's title_box), lower third by default. The Title window: two lines, Font, Size, Colour, Style, Lines, Place; Edit > New title... (T), the overlay menu's Edit title... |
| Overlays | `src/overlay.c` (shares `src/project_internal.h`) | V2, the playlist above V1: pictures and videos over the video (a video's sound mixed in by one core mix transition, unless the project has its own). Each picture's place, size, opacity and fades are kept on its playlist entry (shotcut:reeledit_*); a core composite transition per picture is made again from them after every edit and every load. V2's edits rebuild its playlist from its pictures' cuts, keeping them apart and within the project |
| Still pictures | `src/still.c`, `src/still.h` | MLT's "qimage" producer in this build (the name Shotcut saves pictures under, and MLT's loader tries first): a PNG or JPEG known by its first bytes, decoded once by FFmpeg, the last size and form asked for kept (avformat decoded and converted every frame: 26 ms a frame on a PC at 1080p, about 5 here). Writes PNGs For a preview (`consumer.fast_scale`) at a size not its own, the picture is made in yuv420p once at its own size and each size scaled from that (scale.c's `re_scale_fit`: halved by 2x2 means while twice the size or more, then bilinear), so a logo whose size is keyframed isn't scaled and converted from RGBA every frame; a frame that isn't a preview's never gets the preview's scaling |
| Sprites | `src/sprites.c`, `src/sprites.h` | RISC OS sprite files read as bytes (no RISC OS calls): old and new formats, RISC OS 5's mode words, 1 to 32 bits, palettes (or the Wimp's), masks and alpha, pixels made square. Written too (`re_sprite_write_rgba`: one 32bpp sprite, 90 dpi) |
| Save frame | `src/riscos/savebox.c` (`sb_open_frame`), `re_engine_grab` (engine.c) | File > Save frame as PNG / as sprite: the Save as box for the frame under the playhead (playing stops). The engine makes that frame as RGBA at the project's size (its shape on the screen), bilinear, progressive, not the preview's quick scaling; what it plays next is fetched afresh. Written by still.c's PNG writer or sprites.c's |
| Pointer shapes, autoscroll | `src/riscos/pointers.c`, timeline.c (`tl_pointer`, `tl_pointer_tick`, `autoscroll`) | Over the Timeline the pointer shows what a drag would do: four arrows over a middle (move), two at an end (trim, a dissolve's or fade's length), ][ at a clip's end with Ctrl (roll) and over its middle with Ctrl or Shift (slip, slide), the Wimp's elsewhere. The shapes are drawn in code (2 bits a pixel, OS_Word 21 0) as shape 2 and chosen with OS_Byte 106 (the Wimp's is 1). Pointer_Entering/Leaving_Window tell the Timeline; while the pointer's over it, null events come every 10 cs. Dragging within 32 OS units of the window's left or right edge scrolls the Timeline that way, faster nearer the edge |
| Overlays dragged in the Viewer | `src/riscos/viewdrag.c`, overlay.c (`re_project_overlay_move`, `_box`, RE_PLACE_FREE) | An overlay or title at the playhead (a title over V2's) is dragged in the picture: moved, or from its bottom right corner sized (not a title). The drag is Wimp_DragBox 7 (the pointer kept in the picture), followed on null events (`vd_drag_tick`), the overlay moved or sized as it goes, between re_project_begin and end (one undo). The Wimp's own boxes (5, 6) were tried first: on RISC OS 5 in ROL a rubber box's corners didn't follow the pointer. Its place becomes "free" (`shotcut:reeledit_place` free, `_x`, `_y`: its top left in tenths of a % of the frame), kept within the frame; with keyframes, a keyframe at the playhead instead (the keys' text gains `:x:y` for a free place; older ones read as before). A click selects it. The Viewer's work area is click/drag (button type 10); app_picture_box gives the picture's box on the screen. The pointer: four arrows over an overlay, a diagonal at its corner |
| Moving titles, title presets | `src/title.c` (`anim`, `re_title_render_part`, `re_title_typed`), still.c's `at`, overlay.c (`moved_geometry`), `src/riscos/titles.c` | A title's Moves (`shotcut:reeledit_anim`: type, roll, slide). Typed: RE_TITLE_CPS (15) letters a second; still.c tells the maker each frame's position (`at`), which sets `_reeledit_shown`, part of the key, so the picture is made again as each letter shows; it's the whole text's size, each line where it'd be, the letters not shown yet cleared (the prefix drawn to find its width). Rolled (end credits): the composite's geometry from just below the frame to just above over its length; not shrunk to fit the frame's height. Slid in: from just off the left to its place in RE_TITLE_SLIDE_S (1 s, a third of its length at most), then still. Fades multiply as an overlay's. Keyframes, if it has any, win. The Title window: Moves, Preset (Name caption, Big title, End credits, Typed caption, Slid-in caption: font, size, colour, style, lines, place and moves; "Custom" when none matches), and a | in the text starts a new line (48 lines at most) |
| Volume keyframes | `src/clipsound.c` (`re_project_vkey_*`, `rp_fit_volume_keys`), inspector.c, timeline.c (`draw_vkeys`) | A clip's, a video overlay's or a sound's level changing over its length: the cut's `shotcut:reeledit_vkeys` ("F:dB;...", F the file's frames, so trims and splits keep them on the same sound; a split's second part and a dissolve's ends get a copy). After every edit its volume filter (Shotcut's audioGain) follows them: its in and out the cut's, its `level` animated from the cut's in ("0=-12;40=0", the keys within it and its ends' interpolated). Its flat level is kept in `shotcut:reeledit_flat` meanwhile (a flat volume set then is kept for later) and put back when they're cleared. The Inspector's Sound page: Volume keys on (keys at its start and the playhead at the level now) or off, the Volume slider shows and sets the level at the playhead, Next and Delete. The Timeline draws them over the waveform (VKEY_COLOUR, -36 to +12 dB) |
| Markers | `src/markers.c`, `src/riscos/marks.c`, timeline.c | Named places on the timeline: the tractor's `shotcut:markers.N.text/start/end/color` (frames), so saved, and undone with the rest (the undo snapshots keep "shotcut:" properties); read in frame order (Shotcut's may not be). One a frame; they mark times, not clips. M adds ("Marker N") or takes away the one at the playhead, [ and ] go to them, Play > Marker's name (a writable menu item) renames it. Drawn on the ruler (MARKER_COLOUR, a flag and the name); the playhead snaps to them as to cuts |
| Wimp front end | `src/riscos/viewer.c`, `timeline.c`, `effects.c` (fades and dissolves from the menus; the Timeline's context menu), `marks.c` (I/O marks: play them, Extract, Lift), `overlays.c` (pictures dropped on V2, the sprite menu, the overlay's menu), `menu.h`, `savebox.c`, `info.c`, `fullscreen.c` | The icon bar icon; the editor: the Viewer (picture, transport, toolbar) with the Timeline under it (ruler, playhead, V2, V1), the menus and keys, the Save as box (0.2); trimming, moving and dissolves by dragging (0.3). Fades, overlays (0.3). Clips and Inspector windows, more tracks and export are to come. info.c's window also lists the keys (the menu's Keys and mouse...). fullscreen.c: F11 or View > Full screen opens a borderless black window the size of the screen and places the display's picture in it (re_display_place; fitted as in the Viewer); its keys go to app_key; Escape, F11 or a click closes it and places the picture back in the Viewer (app_viewer_display) |
| Export | `src/export.c` (to come) | melt in a TaskWindow, presets, progress |
