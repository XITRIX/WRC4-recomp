# Native DXVK patches

Baseline: upstream DXVK commit `b1a1c99ab52b687cf950d62c88bc2fa316b41663`
([upstream source](https://github.com/doitsujin/dxvk/tree/b1a1c99ab52b687cf950d62c88bc2fa316b41663)).
`prepare_sources.sh` exports the committed submodule and nested submodules into
ignored `build/src/dxvk`, then applies patches 0001 through 0004 in order. The
submodule and neighboring Dirt2 checkout are not modified. The preparation stamp
includes the upstream revision and the concatenated patch-content hash.

## Experimental first-use worker compilation (0004)

The backend itself defaults to synchronous compilation. The macOS app enables
this mode by default after cold Sweden and Monte Carlo validation, unless the
variable is already set. `DXVK_ASYNC_FIRST_USE=0` opts out. Other platforms have
not enabled an app default. `DXVK_ASYNC_FIRST_USE=1` opts into
queuing eligible first-use graphics pipelines on the existing compiler workers.
A pending lookup returns no pipeline; DXVK's context skips that draw while
retaining its dirty pipeline-state flag. A later application draw retries. This
**does not replay the skipped draw** and never substitutes a mismatched pipeline.
The default async worker budget is two; `dxvk.numCompilerThreads` overrides it.

Eligibility is deliberately conservative:

- Graphics pipeline libraries, storage writes, transform feedback and active GPU
  queries retain synchronous behavior. Compute pipelines are unchanged.
- Every color/depth attachment must have a full clear in the current frame and
  three recent full-clear uses with nonempty direct draws. All required aspects
  must be covered across all three uses. Up to four frame IDs between uses allow
  rotating backbuffers. New, partial-only and stale targets remain synchronous.
- An explicitly skipped eligible draw can maintain established repeat history
  while its pipeline compiles. A clear after a same-frame draw/skip invalidates
  that evidence. Retained view identities prevent recycled pointers inheriting
  history, and the bounded history is pruned after twelve frames.
- A protected draw encountering a pending placeholder synchronously obtains the
  correct pipeline; it cannot accidentally inherit async draw-drop behavior.

The instance table publishes stable placeholders under a short try-lock. Atomic
job claims deduplicate state requests. Driver compilation, shader generation and
pipeline-record writes run outside that table lock. The existing normalized-key
cache deduplicates equivalent compiler jobs; failures publish a terminal status
rather than leaving peers spinning. Queued shutdown jobs are cancelled and their
references/counters completed; an already running driver compilation cannot be
cancelled. Failures are sticky and reported, not endlessly requeued.

`include/native/directx/dxvk_async.h` provides feature macro
`DXVK_NATIVE_ASYNC_PIPELINE_STATS`, `DxvkAsyncPipelineStats`, and
`dxvkGetAsyncPipelineStats(output, sizeof(*output))`. Counters are process-wide
independent atomic loads. `pending==0` is not a fence or proof that a scene is
complete: also inspect failures, skipped-count stability and actual rendering.
Worker completion logs include pending, ready, skipped and eligibility reasons.

This policy identifies repeated targets, not future intent. A target that was
previously repeated can later become persistent; an omitted draw could then
leave incomplete content. Cold-stage captures show car/road/terrain/shadows and a completed Sweden stage
plus same-stage Restart; a fast-confirm Monte Carlo test shows complete countdown
and driving geometry. The user reports no long freezes or missing geometry in
Sweden. This is bounded scene coverage; broader target/query correctness remains
unproven. Brief pop-in remains possible. This prototype does not
claim that all first-use work or driver-global locking can be asynchronous.

## Isolated Apple build

Requires the usual Xcode, Meson, Ninja and built SDL3 dependencies. This skips
MoltenVK/DXMT preparation/build and leaves any existing native app cache alone:

```sh
WRC4_GRAPHICS_BUILD_SUFFIX=-async \
WRC4_DEPS_PREFIX=/absolute/path/to/deps/macos \
WRC4_BUILD_JOBS=2 \
tools/scripts/build_graphics.sh --dxvk-only macos
```

Outputs: `build/src/dxvk` and
`build/dxvk/macos-async/libdxvk_d3d9.a`. To integrate, set both
`WRC4_DXVK_DIR` and `WRC4_DXVK_BUILD_DIR` in a separate native configuration;
setting the environment option alone cannot enable an old backend archive.
The existing Apple build script also supports `iphoneos` and
`iphonesimulator`; this experiment has not been tested on mobile or Switch.

Synthetic checks use the actual patched state/history header:

```sh
cmake -S tests/dxvk_async -B build/dxvk-async-tests -G Ninja
cmake --build build/dxvk-async-tests -j2
ctest --test-dir build/dxvk-async-tests --output-on-failure
```

These check concurrent claims, publication, terminal failure/cancellation,
clear/draw ordering, masks and rotating targets. They do not establish Vulkan
rendering correctness or actual game frame pacing.
