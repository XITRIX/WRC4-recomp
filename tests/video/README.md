# Native WMV playback checks

`python3 tests/video/run_directshow.py [FFmpeg-prefix]` builds the production
DirectShow bridge and WMV decoder and reads the user's `MENUBKG.WMV` and
`INTRO.WMV` in place. The default prefix is `build/deps/macos-wmv`; it must supply
static avformat, avcodec, swscale, swresample and avutil with ASF, WMV3, WMAv2
and WMA Pro support. SDL headers come from `WRC4_SDL_PREFIX`, or the neighboring
Dirt2 dependency prefix. That prefix is only read.

The guest-style sink negotiates RGB32 through public DirectShow COM methods,
receives decoded IMediaSample frames and checks byte-identical frame output
after a rewind. Its preferred allocator must be negotiated through GetAllocator,
SetProperties and Commit; every received sample must come from that allocator's
GetBuffer. The allocator deliberately leaves timestamps unset, verifying that
the bridge explicitly sets sample times, lengths, sync/preroll and discontinuity
flags. This catches replacing a renderer's custom allocator with unrelated
samples, which can return successful Receive while its texture handoff stays
empty. The test also checks decoded stereo float PCM, timestamps,
pause/resume, seeking, EOF completion and teardown. Its renderer rejects new
samples after EOF until a paired BeginFlush/EndFlush and NewSegment resets it.
Completion is notified synchronously before EndOfStream returns, exercising an
immediate application restart against an in-flight streaming callback. Every
seek/restart must preserve the allocator, reset stream timestamps and mark the
first sample discontinuous. SDL device output is
replaced by a PCM tap. It verifies data delivery, not physical speakers or the
game's actual texture renderer. Decoded frame previews stay beneath ignored
`build/video-tests`; do not include them in source archives or CI artifacts.

Guest allocation counters verify bounded active frame storage throughout playback
and complete frame-buffer release at teardown. After building, a longer local
allocator lifecycle check reads the original second menu-background clip in place:

```sh
WRC4_VIDEO_STRESS_FRAMES=1000 build/video-tests/directshow_test \
  'WRC 4/MOVIES/MENUBKG2.WMV' build/video-tests/directshow-menu2-stress.bmp
```

It plays 1,000 frames, performs three stop/seek/restart cycles, seeks to EOF,
and restarts from completion, while checking stable live guest bytes and buffer
addresses. The synthetic preferred allocator exercises the production graph's
ownership contract; it does not substitute for auditing the game's own allocator
or D3D9 staging lifetimes.

`python3 tests/video/run_decoder.py` exercises the production decoder through
complete MENUBKG, MENUBKG2, MENUBKG3 and INTRO playback, conversion, PCM flush, seek, move
and error cases. It checks video lag behind prior audio PTS as well as each track: ASF packet
interleaving can otherwise return future audio before older video, creating
hundreds of milliseconds of head-of-line delay in a clock-paced player. The
decoder merges decoded track heads by PTS with bounded lookahead; it preserves
all frames and drains codec/resampler tails at EOF. The graph also checks that
calling Run again while already running preserves the clock's position.

The decoder uses read-only C stdio through custom AVIO callbacks, so native
devoptab paths such as `sdmc:/switch/wrc4/WRC 4/MOVIES/Bigben.WMV` never pass
through FFmpeg's URL protocol selection. The runner also tests short reads,
EOF versus I/O errors, `AVSEEK_SIZE` cursor preservation, all seek origins,
`AVSEEK_FORCE`, offsets beyond 32 bits without allocating large files, and FILE
ownership. A temporary host directory named `sdmc:` contains only a symlink to
the original media: the old FFmpeg URL-open call must reject that pathname,
while the production decoder returns identical video/PCM before and after
seeks. Repeated missing-file and malformed-media failures check descriptor
cleanup. Add `--sanitize` to instrument these callbacks and the decoder with
ASan/UBSan. No media is copied into the test directory or repository.

The renderer check tries top-down RGB32 first, verifies every first-frame row
against the decoder, and runs again with a sink rejecting negative height to
exercise bottom-up fallback. Both checks require local original media and must
not upload or copy it into the repository.

`python3 tests/video/run_decoder_bench.py --frames 600` measures unpaced host
decode/conversion and copies, and reports timestamp-order delay. It does not
measure guest rendering, GPU transfer or physical display smoothness. Enable
`WRC4_VIDEO_PROFILE=1` for graph decode/setup/GetBuffer/copy/Receive and scheduling
statistics during a native run. `late` counts delivery more than one source-frame
duration behind its PTS; `burstGaps` counts consecutive non-discontinuous delivery
gaps shorter than half a source frame. `audioQueueMax` reports queued stereo PCM,
not proof of audible playback. Profile output is opt-in and stays in local logs.

`python3 tests/video/test_present_timing.py` checks actual concurrent telemetry
tokens, CSV records and stream-aware frame-time summaries without a native game.
`tools/frame_times.py` requires `--device`/`--thread` selection when multiple
Present streams remain; incomplete final records from killed runs are ignored.
