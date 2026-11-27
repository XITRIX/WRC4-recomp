// Translates discovered functions to C against runtime/include/recomp/x86.h.
#pragma once

#include <cstddef>
#include <map>
#include <set>
#include <string>

#include "analysis/discovery.h"

namespace recomp {

struct LiftOptions {
    std::string out_dir = "generated";
    std::string module = "main";  // metadata symbol prefix; main preserves the original ABI
    bool include_dead = false;     // lift unreferenced (gap-scanned) functions too
    bool check_esp = false;        // debug: report functions whose ret sees a different esp than entry
    bool force_resumable = false; // sparse lifts may call existing external SEH prolog helpers
    size_t funcs_per_file = 300;
    // Functions the host replaces: the lifted body is emitted as f_XXXXXXXX_orig
    // (declared in its own file only) and the host defines f_XXXXXXXX, which may
    // call it. funcs.h and every caller stay unchanged.
    std::set<uint32_t> hooks;
    // Emit selected bodies from an otherwise complete Discovery. This does not
    // introduce CFG boundaries or change the whole-program SEH analysis.
    std::set<uint32_t> emit_entries;
    // Existing native bodies available to selected output; preserve direct
    // calls without emitting or rediscovering those bodies.
    std::set<uint32_t> link_entries;
    // Verified routines eligible for folding balanced x87 memory operations.
    std::set<uint32_t> x87_memory_fusion;
};

struct LiftStats {
    size_t functions = 0, instructions = 0, files = 0;
    size_t unimplemented = 0;      // instruction sites emitted as recomp_unimpl
    size_t live_in_flags = 0;      // functions reading flags they never set
    size_t resumable = 0;          // functions with SEH landing pads
    std::map<std::string, size_t> unimpl_by_mnemonic;
};

bool lift_program(const PeImage& img, const Disasm& dis, const Discovery& disc, const LiftOptions& opt,
                  LiftStats& stats, std::string& error);

}  // namespace recomp
