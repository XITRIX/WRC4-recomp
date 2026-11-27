# Sparse entry supplements

When native execution records an indirect target absent from the function table,
inspect the original instruction stream and record a verified entry in
`config/<module>/entries.txt`. A target can begin inside a previously discovered
body; using the earlier entry would execute a different instruction prefix.

`python3 tools/supplement_game.py --module main --recomp <analysis-tool>` checks
the original input hash and cached manifest, and lifts only missing explicit
entries and new direct callees. Existing table addresses are external control
flow boundaries. Export/TLS/relocation/gap entry seeding is disabled in this
mode, while relocation metadata still supports jump-table recovery. Calls to
cached functions use normal runtime dispatch with the existing flags ABI.

The equivalent host CLI options are `--only-entries --entries <hex-address-file>
--external-entries <cached-hex-address-file>`. Sparse bodies conservatively have
SEH landing pads because an external function can be an existing SEH prolog
helper. The normal full-lift behavior remains unchanged.

Output stays in ignored `generated/supplements/<module>/`. The Python tool emits
a combined sorted function table and refreshes the existing module registry and
source list. It keeps the same mapped image, exports and imports, and does not
rewrite cached bodies, headers or metadata. Reconfigure the native CMake build
after changing its source list. A complete lift incorporates the recorded
entries normally and can replace the supplemental build.

Run `python3 tools/recomp/tests/supplement_smoke.py <recomp>` for a synthetic
actual-lift/compile/run regression covering an overlapping false entry,
external call/tail flags, new direct-callee discovery, unchanged cached files,
and an exception continuation through the production SEH runtime.

Stripped images without relocation records can also recover finite switches
from an adjacent `CMP index, immediate` and unsigned range-check branch.
`JA/JAE` fallthrough and `JB/JBE` taken edges can establish the bound, including
checked loopbacks through an existing dispatch. Unrelated stack, register and
SSE instructions can transfer that proof when their explicit and implicit
operands preserve the index, including all partial-register aliases. The bound,
register, mapped entries and decoded targets are checked; every incoming path
and the CMP-to-branch edge must be proved. Run
`python3 tools/recomp/tests/stripped_switch_smoke.py <recomp>` for executable
case/default/shared-epilogue checks and malformed or bypassed guard tests.

A bounded `MOVZX register, byte[index+map]` can transfer that proof to a
compressed switch. The whole byte map and code-pointer table must be file-backed
and nonwritable; inline readonly executable-section data is supported. The map's
maximum output sets the exact pointer-table bound. Input and destination
registers may differ. `byte_switch_smoke.py` executes every mapping/default and
checks mutable, bypassed, changed-index and truncated-map rejection.

Register-valued bounds support a recent straight-line `MOV register, immediate`
or 32-bit `PUSH immediate`/`POP register`. The complete constant-definition path
must have unique predecessors, no bypass or register clobber, and no call.
A checked negative EBP-relative DWORD stack slot can feed a subsequent dispatch
register load; intervening stores, base writes, arbitrary mutable globals and
calls are rejected. Constant search is bounded to 16 instructions and range
transport to 64 instruction edges. `guard_transport_smoke.py` executes accepted
cases/defaults at `-O0` and optimized TSO/inline-memory settings, and rejects
partial/implicit writes, 16-bit pushes, calls and bypassed/mutable-stack paths.

Packed import stubs are also entry seeds when at least two consecutive exact
six-byte `JMP [known-IAT]` instructions occur in executable sections. Individual
tail jumps are insufficient, and sparse lifts suppress this global seeding.
`python3 tools/recomp/tests/import_thunks_smoke.py <recomp>` checks discovery,
rejection boundaries, guest-IAT dispatch, flags and stack cleanup.

Readonly, non-executable data can also reference isolated code-folding callbacks.
Only 16-aligned exact five-byte `E9 rel32` stubs followed by eleven `INT3` bytes
qualify, and their executable destination must already have an independently
discovered entry. No ordinary numeric pointer or inferred RTTI-vtable extent is
used as proof of an instruction boundary. `thin_callbacks_smoke.py` checks valid
callback execution and malformed byte/reference/target rejection. Sparse lifts
suppress this global entry seeding too.

Decoded 32-bit `MOV register/memory, immediate` and `PUSH immediate` callback
registrations can provide the reference instead. The same exact padded stub and
independently discovered destination are still required; raw executable bytes
that merely resemble an immediate operand are insufficient.
`immediate_callbacks_smoke.py` executes all three registration forms and checks
unknown destinations, malformed/unreachable references and sparse suppression.

Explicit configuration, image-entry, export/TLS and structurally verified stub
seeds outrank inferred table-data coverage. Executable bytes can also be consumed
as an index map; this must not erase an authoritative callable entry.
`entry_precedence_smoke.py` exercises each entry source over synthetic dual-use
code/map bytes. Address files support complete lines and inline comments, and
malformed or unreadable files fail explicitly rather than inserting zero entries
from a split long comment.

# Selective true-function replacements

`config/<module>/replacements.json` records verified original function extents.
`python3 tools/replace_game_functions.py --module main --recomp <analysis-tool>`
excludes cached interior entries from discovery, regenerates each whole true
function, and grafts its C body into a copied cached chunk. It verifies the PE
identity, existing function entry, decoded instruction extent and chunk hashes.
It refuses unregistered new direct-callee dependencies. Original generated
chunks and headers remain unchanged; the source list substitutes the copied
chunks while preserving all neighboring bodies byte for byte.

The optional `full_discovery_entries` key names a hexadecimal-address file
relative to that configuration. Those bodies are emitted from a complete fresh
image analysis and merged with the verified-region replacements before any
source mapping is published. They introduce no extra CFG boundaries and suppress
no address ranges: a function may have sparse blocks or share original code with
another entry. Existing dispatch-table entries remain available. This mode
requires every external direct callee to be present in the existing base or
supplement table; missing dependencies fail before copied chunks are written.

The equivalent host command is `recomp lift <pe> --include-dead --entries
<normal-config-entries> --emit-only <selected-bodies> --link-entries
<existing-native-entries>`. `--emit-only` filters C emission after full discovery,
including whole-program SEH-helper detection. `--link-entries` retains native
direct calls to existing bodies and does not seed or truncate discovery.
`selection.json` records discovered-function count and external direct callees.
These options cannot be combined with the bounded `--only-entries` mode.

Normal reports include `switches.csv` with each proven dispatch, table, case
count and function owner. To plan a broad graft from a fresh full analysis:

```
recomp analyze <pe> --entries config/main/entries.txt --out build/fresh-analysis
python3 tools/census_guarded_switches.py --cached generated/main \
  --report build/fresh-analysis --replacements config/main/replacements.json \
  --out build/switch-census.json --entries-out build/switch-bodies.txt
```

The census compares cached indexed unresolved JMP sites against fresh proven
tables. It excludes existing manual regions, reports absent base owners and
unresolved sites, and records exactly which cached bodies/chunks need rebuilding.
It never treats a sparse function's minimum/maximum block addresses as an extent
or seeds raw RTTI/vtable pointers. Review the metadata before recording the
emission list in configuration. `switch_census_smoke.py` checks the read-only
census and deterministic emission file using synthetic metadata.

Computed branches prefer local basic-block labels, preserving arithmetic flags
and staying within the same native frame. Recovered switches include their case
bodies even when old gap-scanned entries split them into unrelated fragments.
`python3 tools/recomp/tests/replacement_loop_smoke.py <recomp>` executes two
million state/register-loop iterations at `-O0` with no recursive runtime
dispatch, verifies flags/stack, cached hashes and neighboring C, and exercises
automatic full-lift replacement application with superseded sparse metadata.
`full_graft_smoke.py` merges both replacement modes in one cached chunk, checks
whole-program SEH helper detection and direct-call linkage, rejects missing
dependencies, and executes four million local-loop iterations at `-O0` and
`-O2` with TSO and inline guest memory enabled.

`tools/lift_game.py` automatically prepares all configured replacements after
a full lift and then publishes one registry. Its fresh base tables supersede
older sparse supplements. A failed replacement removes the combined source
list so incomplete output cannot appear ready to build.

Selected replacements can opt in to x87 memory fusion with
`x87_memory_fusion` in the replacement configuration. For these routines,
the lifter emits a single double-precision operation for adjacent
memory `fld`, `fadd` or `fmul`, and memory `fstp` in one basic block. The
result and physical x87 slot state agree with the ordinary emitter.
The graft verifies each triple against the cached instruction comments and
preserves the surrounding cached body. Write-watch builds select the cached
sequence for precise diagnostic state.
`tests/d3dx9/run_preshader.py` compares both emissions of the local D3DX
evaluator on synthetic programs with varied instruction and lane counts.

The source-validation CI runs these discovery and replacement regressions
alongside the module, flags and XADD suites. All fixtures are synthetic; none
requires the original installation, extracted DLLs or game-derived output.
