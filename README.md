# riscos-reeledit

ReelEdit: a non-linear video editor for RISC OS. Its engine is the
[MLT multimedia framework](https://www.mltframework.org) (the engine of
Shotcut and Kdenlive), patched to run on RISC OS without threads, with the
Raspberry Pi's video hardware through
[riscos-reelhwaccel](https://github.com/adyoull/riscos-reelhwaccel) and
FFmpeg from [riscos-ffmpeg](https://github.com/adyoull/riscos-ffmpeg).

**ReelEdit 0.3 Beta 4** is ready for testing on RISC OS 5 (Raspberry Pi 2,
3 and 4). Download it from
[Releases](https://github.com/adyoull/riscos-reeledit/releases). It comes
with an illustrated User Guide (in the zip, and in [docs/guide](docs/guide)
here): press F1 in the editor, or choose User guide from the icon bar menu.

![The editor: a circle wipe and a picture in picture](docs/screenshots/beta2/editor-wipe-pip.png)

## New in Beta 4

Beta 4 brings everything from the test versions after Beta 3 (0.3-test54
to test91). All of it is in the User Guide.

- **H.264 decoded through ReelHWAccel's hwvideo** (`h264_reelhw`), which
  uses the machine's own decoder: the VideoCore on a Pi, the VPU on an
  ARMX6.
- **The Pi 4's other cores (MWC):** with MultiWorkerCores loaded, libx264
  exports, render previews and proxies encode on all four cores, the
  ARM's decoders there use them too, and the picture work of dissolves,
  wipes, overlays, the preview's scaling, blur, colour and LUTs, and from
  0.3-test92 sharpen, vignette, mirror, Sketch, the green-screen key, the
  moving transitions (push, slide, zoom, dips) and motion's scaling, is
  shared between the cores, when editing as well as exporting. The worker
  threads are called "MLT slices" in !Cores and, with MWC 1.17 or later,
  run a step above normal. Without it ReelEdit runs as before
  (`*Set ReelEdit$MWC 0` keeps it on one core).
- **The newest libraries:** riscos-crossdev 1.19 with UnixLib 5.0.3.17,
  riscos-ffmpeg 5.1.10-riscos26 (the release Reel 0.1.33 is in, with
  ReelHWAccel 0.2.57) and riscos-mesa 20.3.5-33.
- **When the VideoCore's encoder stops part way** (it happens now and
  then), the export is finished on the ARM, decoding there too, and
  ReelEdit asks for the Pi to be restarted before the next video work.
- **Export presets** (YouTube, Web, Small file, Archive, Podcast, Sound as
  it is, Animated GIF), **the sound alone** as an MP3 or a WAV file, and
  **MKV** and **animated GIF** exports.
- **Save the frame** at the playhead as a PNG or a sprite (File menu).
- **Markers**: M marks the playhead's place on the ruler, [ and ] jump
  between them, and they can be named. Saved as Shotcut saves its markers.
- **The pointer shows what a drag will do** on the Timeline (trim, move,
  roll), and the Timeline scrolls when a drag reaches its edge.
- **Overlays and titles dragged in the Viewer**: moved anywhere, or sized
  from their corner.
- **Moving titles**: typed a letter at a time, rolled up as end credits, or
  slid in; title presets.
- **Volume keys**: a clip's or a sound's level changing as it plays.
- **Crop and turn** in the Inspector's Motion page (a quarter turn puts a
  phone's sideways video upright).
- **Snapshots** (File > Save a snapshot): a copy of the project kept beside it.
- **Full screen** (F11) and a **Keys and mouse** list in the menu.
- **Detach the sound** (Clip > Sound) to move a clip's sound on its own.
- **Slip and slide**: Ctrl-drag or Shift-drag the middle of a clip.
- **More effects**: blur, sharpen, vignette, mirror and a white border.
- **Colour keys**: a clip's colour changing as it plays.
- **More transitions**: push, slide in, zoom in, dip to black or white.
- **Ducking**: music on the audio tracks brought down under the clips'
  sound, as volume keys you can change.
- **Sound meters** under the Viewer's position bar while playing.
- **Ripple all tracks**: deleting or trimming on V1 moves the overlays,
  titles, sounds and markers after it too (Edit > Ripple all tracks).
- **Project shapes**: vertical (9:16), square, 4:5, 4:3 or 16:9, from
  View > Project shape.
- **Subtitles**: an .srt or .vtt file dragged on to the Timeline becomes
  titles, each at its time; File > Save subtitles as SRT writes them back.
- **Colour LUTs**: a .cube file dragged on to a clip gives it that look,
  as strongly as you like.
- **Fixed:** in a desktop of 256 colours or fewer, the Viewer and the
  Timeline's thumbnails were black.
- **Fixed:** a far jump in a large MKV with no index, on a share that
  can't be read to its end (past 2 GB, say), started reading from the
  beginning.

![Crop and turn, with a LUT](docs/guide/images/crop-turn.png)

## New in Beta 3

- Jumping far into an MKV file that has no index (Cues) no longer reads
  through the file to get there: it finds its place by reading about a
  megabyte. Before, a jump to the middle of a long film on a network
  share could hold the editor for minutes.

## New in Beta 2

| | |
|---|---|
| ![The Inspector: a look](docs/screenshots/beta2/inspector-look-sepia.png) | ![Pan and zoom](docs/screenshots/beta2/inspector-pan-zoom.png) |
| The Inspector: a clip's colour, here the Sepia look | Pan and zoom over a clip |
| ![A wipe](docs/screenshots/beta2/inspector-wipe.png) | ![Keyframes](docs/screenshots/beta2/keyframed-pip.png) |
| Wipes: a circle, softened | A picture in picture growing to full screen (keyframes) |
| ![Sound clean-up](docs/screenshots/beta2/inspector-sound.png) | ![Sketch](docs/screenshots/beta2/effect-sketch.png) |
| Sound clean-up: pan, rumble cut, clearer voices | Special effects: Sketch |
| ![A freeze frame](docs/screenshots/beta2/freeze-frame.png) | ![A countdown](docs/screenshots/beta2/countdown.png) |
| Freeze frames | Countdowns and colour clips |
| ![A title](docs/screenshots/beta2/title.png) | ![Export](docs/screenshots/beta2/export-avi.png) |
| Titles in RISC OS fonts | Export: an MP4 that Reel and the Filer know as a video |

Also: green screen (key out a colour), the whole film's loudness for the
web or TV, smoother playback (NEON in the hot paths; the Pi's decoder
starts with no wait), proxies and exports that share the VideoCore, and
names with spaces or accents. The video in these screenshots is from Big
Buck Bunny, (c) 2008 Blender Foundation, www.bigbuckbunny.org, CC BY 3.0
([details](docs/screenshots/beta2/README.md)).

## What it does

- Cut, trim, move, split and roll clips; marks, extract and lift; copy and
  paste; 100 levels of undo
- Fades and dissolves
- Each clip's sound muted, faded or set louder or quieter, and music and
  sound effects on audio tracks that stack as you add them
- Logos, pictures and picture in picture on an overlay track (V2)
- Titles in RISC OS fonts, on their own track, so a title can go over a
  logo or a picture in picture
- Slow motion, fast motion and reverse
- Wipes (from the left, the top, barn doors, diagonal, circle, box,
  clock), with soft edges
- The Inspector: a clip's colour and looks, pan and zoom, special effects
  (negative, sketch, posterise), sound clean-up, an overlay's place, size,
  opacity and keyframes, green screen
- Freeze frames, colour clips and countdowns
- The whole film's loudness evened out (for the web or TV)
- A Clips window with three-point editing (insert and overwrite)
- Render previews and automatic proxies for smooth playback of busy
  projects and HEVC
- Autosave with crash recovery
- Export to MP4 (H.264 and AAC), with the Pi's VideoCore encoder; the
  file is typed as a video (&FB2), so Reel plays it from a double-click
- Logging (off as standard; on from the icon bar menu) for bug reports

| | |
|---|---|
| ![A title over a logo](docs/guide/images/title-over-logo.png) | ![Picture in picture](docs/guide/images/pip.png) |
| A title on its own track, over a logo on V2 | Picture in picture |
| ![Audio tracks](docs/guide/images/audio-stacked.png) | ![Render previews](docs/guide/images/render-bars.png) |
| Sounds stacking on audio tracks | Render previews: red, rendering, rendered |
| ![The Clips window](docs/guide/images/clips-window.png) | ![Export](docs/guide/images/export-window.png) |
| The Clips window | Exporting to MP4 |

**Needs:** RISC OS 5 on ARMv7 with VFP (Raspberry Pi 2, 3, 4);
SharedUnixLibrary 1.16 or later and ARMEABISupport (PackMan);
SharedSoundBuffer and StreamManager for sound; `gpu_mem=128` in
`config.txt` for 1080p. MultiWorkerCores (MWC) is used when it's loaded,
not needed.

**Reporting a problem:** choose Logging from the icon bar menu, do it
again, and attach `<Wimp$ScrapDir>.ReelEditLog` to an
[issue](https://github.com/adyoull/riscos-reeledit/issues).

## What's here

| Path | What |
|---|---|
| `patches/mlt/` | Patches to MLT 7.42.0 (see [PORTING.md](docs/PORTING.md)): static modules (no dlopen), no threads (bar slices on MWC's cores), the avformat module without threads, preferred (hardware) decoders with a fallback, no needless picture conversions, and faster compositing, scaling and fades (NEON) |
| `build/` | Fetching the sources, the RISC OS build, the Linux build for the tests, the `!MLT` zip |
| `src/engine.c` | ReelEdit's player: a project played from Wimp null events, a picture at a time |
| `src/project.c` | The editing model (MLT's tractor and playlists): add, split, remove, save, open |
| `src/riscos/` | The desktop program, `!ReelEdit`: the Viewer, the Timeline, menus and windows, render previews, proxies, autosave, logging, sound |
| `app/!ReelEdit/` | The application's files (`build/package-reeledit.sh` makes the zip) |
| `app/!MLT/` | The engine test application: `*melt`, `*mltbench` (`tools/bench.c`), and `Test`, which tries MLT on the machine |
| `tests/host/` | Linux tests |
| `docs/` | [guide/](docs/guide): the User Guide; [DESIGN.md](docs/DESIGN.md): the editor; [PORTING.md](docs/PORTING.md): what was changed for RISC OS and why |

## Building

Needs x86-64 Linux with [riscos-crossdev](https://github.com/adyoull/riscos-crossdev)
(v1.19, `make prebuilt`: GCC 10.2 with riscos-unixlib 5.0.3.17), cmake,
pkg-config and python3; for the tests, gcc, libxml2's headers and the
`ffmpeg` command (with libx264).

`build/use-unixlib.sh` makes a copy of the toolchain with a newer UnixLib
than its own, when one is wanted (see [PORTING.md](docs/PORTING.md#unixlib)).

```sh
export RCD_DIR=/path/to/riscos-crossdev
build/fetch-sources.sh        # MLT, libxml2, the riscos-ffmpeg and riscos-mesa devkits, FFmpeg 5.1.10
build/build-riscos.sh         # libxml2 and MLT for RISC OS; melt,ff8, checked
build/build-host.sh           # the same MLT for Linux, for the tests
tests/host/run.sh             # must end "== all passed"
VERSION=7.42.0-riscos1-test1 build/package.sh   # out/MLT-<VERSION>.zip
```

In riscos-crossdev's container image, `RCD_DIR` is `/opt/riscos-crossdev`.

## The tests

`tests/host/run.sh` builds MLT as it is built for RISC OS (static, no
threads, the same preferred decoders) and checks:

- **melt** saves a two-clip crossfade as MLT XML and renders it, with no
  thread started (counted with an `LD_PRELOAD` wrapper), reporting progress;
  with `MLT_NO_THREADS=0` it uses threads again.
- **pull_test** plays the project as ReelEdit does, a frame at a time from
  the program's own loop: the right pictures in any order, the dissolve the
  same in yuv420p as in yuv422, and no threads.
- **render_test**: a started consumer renders every frame's picture and
  sound with no threads (the null consumer rendered nothing before).
- **convert_test** counts swscale calls: none when pictures are asked for in
  their own format and size, through a dissolve, in an export, and for a
  colour in an HD profile (which must be BT.709).
- **engine_test** runs `src/engine.c` against a clock the test controls:
  every frame on a fast machine, keeping to the clock on a slow one with the
  sound unbroken, catching up after a stall, seeks that replace each other,
  stopping at the end, backwards at double speed, half-size preview.
- **project_test**: the editing model: the first clip's profile; adding
  at the end or at a frame; splitting; removing (ripple, gap); saving as
  MLT XML and opening it again; files that aren't projects refused; the
  engine showing each edit.
- **editor_test** runs `!ReelEdit` against a scripted fake Wimp: the icon
  opens the editor; clips dropped on the Timeline (where dropped) and the
  Viewer; playing through the overlay with the sound as the clock; ruler
  clicks, S, selecting and Delete; the menu; saving by a typed name and by
  dragging the file icon (the DataSave protocol); closing with changes
  (Cancel, Discard); a saved project (type XML, no extension) opened
  again; a desktop shutdown (PreQuit, Discard, the shutdown restarted).
- **prefer_test** stands in for the Pi's H.264 decoder: used when it works,
  replaced by the ARM decoder when it refuses a clip at the start or part
  way, given `drop_before` after each jump, never asked for when
  `MLT_AVFORMAT_PREFER` is empty, opened only when the first picture is
  decoded, and limited by `MLT_AVFORMAT_PREFER_MAX`.

Each test was mutation-checked: breaking the code it covers makes it fail.

## Licence

The patches to MLT are under MLT's licences (LGPL 2.1 or later for the
framework and the modules used). ReelEdit's own code is GPL version 2 or
later. Built with riscos-ffmpeg's FFmpeg (GPL with the hardware decoders),
the programs as a whole are GPL version 2.

ReelEdit is free software under the GNU General Public License, version 2
or later ([COPYING](COPYING)). The program as built also contains MLT
(LGPL 2.1 or later), FFmpeg with x264 (GPL 2 or later),
[ReelHWAccel](https://github.com/adyoull/riscos-reelhwaccel) (GPL 2),
libxml2 (MIT), zlib, UnixLib and the GCC runtime, so the built `!RunImage`
is distributed under the GPL version 2. The zip's `!ReelEdit.Licences`
has every part's licence and where its source is
([app/Licences/ReadMe](app/Licences/ReadMe)).
