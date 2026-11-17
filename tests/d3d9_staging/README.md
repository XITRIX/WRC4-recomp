Run `python3 tests/d3d9_staging/run.py` with a C++20 compiler.

The harness compiles the actual staging helpers and surface entry points extracted
verbatim from `shims/d3d9/bridge.cpp`. It supplies deterministic native lock and
guest allocation doubles, so it needs no game files, graphics SDK or GPU. Repeated
failed locks intentionally have no matching unlock; tests check zero allocations
and retained records, genuine HRESULTs, output canaries and guest stack cleanup.
Allocation failures also verify native unlock and transactional persistent-shadow
growth; a successful lock still copies bytes and frees transient staging.
