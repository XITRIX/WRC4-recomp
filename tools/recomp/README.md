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
checked loopbacks through an existing dispatch. Exact NOP/identity-LEA padding
can transfer that proof. The bound, register, mapped entries and decoded targets
are checked; every incoming path and the CMP-to-branch edge must be proved.
Register-valued bounds and index-changing padding remain unsupported. Run
`python3 tools/recomp/tests/stripped_switch_smoke.py <recomp>` for executable
case/default/shared-epilogue checks and malformed or bypassed guard tests.

A bounded `MOVZX register, byte[index+map]` can transfer that proof to a
compressed switch. The whole byte map and code-pointer table must be file-backed
and nonwritable; inline readonly executable-section data is supported. The map's
maximum output sets the exact pointer-table bound. Input and destination
registers may differ. `byte_switch_smoke.py` executes every mapping/default and
checks mutable, bypassed, changed-index and truncated-map rejection.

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

# Selective true-function replacements

`config/<module>/replacements.json` records verified original function extents.
`python3 tools/replace_game_functions.py --module main --recomp <analysis-tool>`
excludes cached interior entries from discovery, regenerates each whole true
function, and grafts its C body into a copied cached chunk. It verifies the PE
identity, existing function entry, decoded instruction extent and chunk hashes.
It refuses unregistered new direct-callee dependencies. Original generated
chunks and headers remain unchanged; the source list substitutes the copied
chunks while preserving all neighboring bodies byte for byte.

Computed branches prefer local basic-block labels, preserving arithmetic flags
and staying within the same native frame. Recovered switches include their case
bodies even when old gap-scanned entries split them into unrelated fragments.
`python3 tools/recomp/tests/replacement_loop_smoke.py <recomp>` executes two
million state/register-loop iterations at `-O0` with no recursive runtime
dispatch, verifies flags/stack, cached hashes and neighboring C, and exercises
automatic full-lift replacement application with superseded sparse metadata.

`tools/lift_game.py` automatically prepares all configured replacements after
a full lift and then publishes one registry. Its fresh base tables supersede
older sparse supplements. A failed replacement removes the combined source
list so incomplete output cannot appear ready to build.

The source-validation CI runs these discovery and replacement regressions
alongside the module, flags and XADD suites. All fixtures are synthetic; none
requires the original installation, extracted DLLs or game-derived output.
