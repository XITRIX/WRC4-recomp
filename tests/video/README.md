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

The separate `wmv_decode_test.cpp` exercises the decoder through full EOF,
conversion, PCM flush, seek, move and error cases. Both checks require the local
original media and must not upload or copy it into the repository.
