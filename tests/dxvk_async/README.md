Tests compile the actual `dxvk_async.h` from the prepared patched DXVK tree.
See [patch documentation](../../third_party/patches/dxvk/README.md) for build,
opt-in behavior, counters and limits. No original game fixture is used.

The native backend must also compile, and an actual cold-stage run must verify
road/terrain/car/shadows and query behavior. A passing policy test or zero pending
count does not establish scene completeness or absence of frame stalls.
