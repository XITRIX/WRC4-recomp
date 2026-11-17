#include "analysis/discovery.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <functional>
#include <unordered_map>

namespace recomp {

namespace {

enum : uint8_t { kUnknown = 0, kCode = 1, kTable = 2, kPadding = 3 };

struct Node {
    uint8_t len = 0;
    bool term = false;
    BlockEnd kind = BlockEnd::Fallthrough;
    std::vector<uint32_t> succ;
};

bool is_ja_like(ZydisMnemonic m) { return m == ZYDIS_MNEMONIC_JNBE || m == ZYDIS_MNEMONIC_JNB; }

bool writes_register(const Insn& in, ZydisRegister reg) {
    // Include hidden operands (PUSH/POP/MUL/string instructions) and partial
    // aliases: writing AL/AH/AX invalidates an EAX range/constant.
    for (int i = 0; i < in.ins.operand_count; ++i) {
        const auto& op = in.op(i);
        if (op.type == ZYDIS_OPERAND_TYPE_REGISTER && (op.actions & ZYDIS_OPERAND_ACTION_MASK_WRITE) &&
            ZydisRegisterGetLargestEnclosing(ZYDIS_MACHINE_MODE_LEGACY_32, op.reg.value) == reg) return true;
    }
    return false;
}

bool writes_memory(const Insn& in) {
    for (int i = 0; i < in.ins.operand_count; ++i)
        if (in.op(i).type == ZYDIS_OPERAND_TYPE_MEMORY && (in.op(i).actions & ZYDIS_OPERAND_ACTION_MASK_WRITE)) return true;
    return false;
}

bool stack_local(const ZydisDecodedOperand& op) {
    return op.type == ZYDIS_OPERAND_TYPE_MEMORY && op.size == 32 && op.mem.base == ZYDIS_REGISTER_EBP &&
        op.mem.index == ZYDIS_REGISTER_NONE && op.mem.disp.value < 0 && op.mem.disp.value >= -4096 &&
        op.mem.segment != ZYDIS_REGISTER_FS && op.mem.segment != ZYDIS_REGISTER_GS;
}

std::optional<uint32_t> thin_callback(const PeImage& image, const Disasm& dis, uint32_t address) {
    if ((address & 15) || !image.is_code(address) || !image.in_image(address, 16) ||
        image.bytes_left(address) < 16 || image.read8(address) != 0xE9) return {};
    for (uint32_t i = 5; i < 16; ++i) if (image.read8(address + i) != 0xCC) return {};
    Insn instruction, destination;
    if (!dis.decode(address, instruction) || instruction.ins.length != 5 || instruction.mnem() != ZYDIS_MNEMONIC_JMP) return {};
    const auto target = instruction.branch_target();
    if (!target || !image.is_code(*target) || !dis.decode(*target, destination)) return {};
    return target;
}

}  // namespace

Discovery::Discovery(const PeImage& img, const Disasm& dis, DiscoveryConfig cfg)
    : img_(img), dis_(dis), cfg_(std::move(cfg)) {
    text_lo_ = 0xFFFFFFFF;
    for (const Section& s : img_.sections())
        if (s.executable()) {
            text_lo_ = std::min(text_lo_, s.va);
            text_hi_ = std::max(text_hi_, s.va + s.vsize);
        }
    if (text_lo_ > text_hi_) text_lo_ = text_hi_ = 0;
    cover_.assign(text_hi_ - text_lo_, kUnknown);
}

bool Discovery::call_is_noreturn(const Insn& in) const {
    if (auto t = in.branch_target()) return noreturn_funcs_.count(*t) != 0;
    if (auto m = in.abs_mem(0))
        if (const Import* imp = img_.import_at(*m)) return cfg_.noreturn_imports.count(imp->name) != 0;
    return false;
}

bool Discovery::resolve_jump_table(const Insn& in, JumpTable& jt) const {
    if (in.nops() < 1) return false;
    const ZydisDecodedOperand& o = in.op(0);
    if (o.type != ZYDIS_OPERAND_TYPE_MEMORY || o.mem.base != ZYDIS_REGISTER_NONE ||
        o.mem.index == ZYDIS_REGISTER_NONE || o.mem.scale != 4)
        return false;
    const uint32_t disp = uint32_t(o.mem.disp.value);
    auto entry = [&](int64_t k) -> bool {
        const uint32_t slot = uint32_t(disp + k * 4);
        return img_.in_image(slot, 4) && img_.has_reloc(slot) && img_.is_code(img_.read32(slot));
    };
    // Hand-written CRT code indexes some tables with a displaced base (index
    // 1..3, or negative), so find the run of relocated code pointers nearest
    // to the displacement.
    int64_t k0 = 0;
    bool found = entry(0);
    for (int64_t d = 1; !found && d <= 8; ++d) {
        if (entry(d)) { k0 = d; found = true; }
        else if (entry(-d)) { k0 = -d; found = true; }
    }
    if (!found) return false;
    int64_t lo = k0, hi = k0;
    while (lo > k0 - 4096 && entry(lo - 1)) --lo;
    while (hi < k0 + 4096 && entry(hi + 1)) ++hi;
    jt.jump_addr = in.addr;
    jt.table = uint32_t(disp + lo * 4);
    jt.displaced = lo != 0;
    for (int64_t k = lo; k <= hi; ++k) jt.targets.push_back(img_.read32(uint32_t(disp + k * 4)));
    return true;
}

bool Discovery::resolve_guarded_table(const Insn& in, ZydisRegister index, uint32_t bound, JumpTable& jt) const {
    if (!bound || bound > 4096 || in.nops() != 1) return false;
    const auto& operand = in.op(0);
    if (operand.type != ZYDIS_OPERAND_TYPE_MEMORY || operand.mem.base != ZYDIS_REGISTER_NONE ||
        operand.mem.index != index || operand.mem.scale != 4 || operand.size != 32) return false;
    const uint32_t table = uint32_t(operand.mem.disp.value);
    const uint64_t end = uint64_t(table) + uint64_t(bound) * 4;
    if (end > UINT32_MAX || !img_.in_image(table, bound * 4)) return false;
    const auto* section = img_.section_at(table);
    if (!section || section->writable() || end > uint64_t(section->va) + std::min(section->raw_size, section->vsize)) return false;
    jt = {}; jt.jump_addr = in.addr; jt.table = table;
    for (uint32_t i = 0; i < bound; ++i) {
        const uint32_t target = img_.read32(table + 4 * i);
        Insn first;
        if ((target >= table && target < end) || !img_.is_code(target) || !dis_.decode(target, first)) return false;
        jt.targets.push_back(target);
    }
    return true;
}

Function Discovery::build(uint32_t start) {
    Function f;
    f.start = start;
    f.dead = gap_phase_;
    if (auto it = funcs_.find(start); it != funcs_.end()) f.dead = it->second.dead;
    std::unordered_map<uint32_t, Node> nodes;
    std::set<uint32_t> leaders{start};
    std::deque<uint32_t> work{start};
    std::set<uint32_t> forced;  // jump-table targets: decode here even if also an entry point
    struct Guard { ZydisRegister index; uint32_t bound; int32_t stack_slot = 0; };
    auto same_guard = [](const Guard& a, const Guard& b) {
        return a.index == b.index && a.bound == b.bound && a.stack_slot == b.stack_slot;
    };
    struct GuardTransfer { Guard input, output; uint32_t table = 0, bytes = 0; };
    std::map<uint32_t, Guard> guards;
    using Edge = std::pair<uint32_t, uint32_t>;
    // Adjacent CMP, optionally preceded by a straight-line constant definition.
    std::map<Edge, std::vector<uint32_t>> guard_edges;
    std::map<Edge, GuardTransfer> guard_transfers;
    std::set<uint32_t> guarded_tables;
    auto add_guard = [&](uint32_t target, Guard guard) {
        auto [it, inserted] = guards.emplace(target, guard);
        if (!inserted && !same_guard(it->second, guard)) it->second.bound = 0;
    };

    while (!work.empty()) {
        uint32_t a = work.front();
        work.pop_front();
        // Recent instructions in this linear run, for jump-table bounds.
        constexpr int history_size = 16;
        Insn hist[history_size];
        int nhist = 0;
        for (;;) {
            if (nodes.count(a)) {
                leaders.insert(a);
                break;
            }
            Node n;
            if (a != start && known_starts_.count(a) && !forced.count(a)) {
                // Fell through into another function: model as a tail call.
                leaders.insert(a);
                break;
            }
            Insn in;
            if (!img_.is_code(a) || !dis_.decode(a, in)) {
                n.len = 1;
                n.term = true;
                n.kind = BlockEnd::Invalid;
                f.has_invalid = true;
                nodes[a] = n;
                break;
            }
            n.len = in.ins.length;
            ++f.insn_count;
            const uint32_t next = in.next();
            switch (classify(in)) {
                case Flow::Normal: {
                    if (!cfg_.only_entries) {
                        const ZydisDecodedOperand* immediate = nullptr;
                        if (in.mnem() == ZYDIS_MNEMONIC_MOV && in.nops() == 2 && in.op(0).size == 32 &&
                            in.op(1).type == ZYDIS_OPERAND_TYPE_IMMEDIATE) immediate = &in.op(1);
                        if (in.mnem() == ZYDIS_MNEMONIC_PUSH && in.ins.operand_width == 32 && in.nops() == 1 &&
                            in.op(0).type == ZYDIS_OPERAND_TYPE_IMMEDIATE) immediate = &in.op(0);
                        if (immediate && immediate->imm.value.u <= UINT32_MAX) {
                            const uint32_t address = uint32_t(immediate->imm.value.u);
                            if (!immediate_thin_callbacks_.count(address))
                                if (auto target = thin_callback(img_, dis_, address)) immediate_thin_callbacks_.emplace(address, *target);
                        }
                    }
                    bool transferred = false;
                    // A private EBP-relative slot may be checked before loading
                    // the dispatch register. Do not extend this to mutable
                    // globals, arbitrary pointers, calls or intervening stores.
                    if (in.mnem() == ZYDIS_MNEMONIC_MOV && in.nops() == 2 &&
                        in.op(0).type == ZYDIS_OPERAND_TYPE_REGISTER && in.op(0).size == 32 && stack_local(in.op(1))) {
                        if (auto guard = guards.find(a); guard != guards.end() && guard->second.bound &&
                            guard->second.stack_slot == in.op(1).mem.disp.value) {
                            const Guard output{in.op(0).reg.value, guard->second.bound};
                            add_guard(next, output);
                            guard_transfers.emplace(Edge{a, next}, GuardTransfer{guard->second, output});
                            transferred = true;
                        }
                    }
                    // Compressed switch: a proved small index selects a byte
                    // remapping table before indexing the code-pointer table.
                    // The complete byte map must be immutable/file-backed.
                    if (in.mnem() == ZYDIS_MNEMONIC_MOVZX && in.nops() == 2 &&
                        in.op(0).type == ZYDIS_OPERAND_TYPE_REGISTER && in.op(0).size == 32 &&
                        in.op(1).type == ZYDIS_OPERAND_TYPE_MEMORY && in.op(1).size == 8) {
                        if (auto guard = guards.find(a); guard != guards.end() && guard->second.bound && !guard->second.stack_slot) {
                            const auto input = guard->second;
                            const auto& memory = in.op(1).mem;
                            const bool indexed = (memory.base == input.index && memory.index == ZYDIS_REGISTER_NONE) ||
                                (memory.base == ZYDIS_REGISTER_NONE && memory.index == input.index && memory.scale == 1);
                            const uint32_t table = uint32_t(memory.disp.value);
                            const auto* section = img_.section_at(table);
                            const uint64_t end = uint64_t(table) + input.bound;
                            if (indexed && memory.segment != ZYDIS_REGISTER_FS && memory.segment != ZYDIS_REGISTER_GS &&
                                section && !section->writable() && img_.in_image(table, input.bound) &&
                                end <= uint64_t(section->va) + std::min(section->raw_size, section->vsize)) {
                                uint32_t maximum = 0;
                                for (uint32_t i = 0; i < input.bound; ++i) maximum = std::max<uint32_t>(maximum, img_.read8(table + i));
                                const Guard output{in.op(0).reg.value, maximum + 1};
                                add_guard(next, output);
                                guard_transfers.emplace(Edge{a, next}, GuardTransfer{input, output, table, input.bound});
                                transferred = true;
                            }
                        }
                    }
                    // After the conditional has established a range, unrelated
                    // register/stack/SSE operations may intervene. Check every
                    // explicit and implicit write rather than a mnemonic list.
                    if (!transferred) if (auto guard = guards.find(a); guard != guards.end() && guard->second.bound) {
                        const bool identity = in.mnem() == ZYDIS_MNEMONIC_LEA && in.nops() == 2 &&
                            in.op(0).type == ZYDIS_OPERAND_TYPE_REGISTER && in.op(0).size == 32 &&
                            in.op(1).type == ZYDIS_OPERAND_TYPE_MEMORY && in.op(1).mem.base == in.op(0).reg.value &&
                            in.op(1).mem.index == ZYDIS_REGISTER_NONE && in.op(1).mem.disp.value == 0;
                        if ((!writes_register(in, guard->second.index) || identity) && (!guard->second.stack_slot || !writes_memory(in))) {
                            add_guard(next, guard->second);
                            guard_transfers.emplace(Edge{a, next}, GuardTransfer{guard->second, guard->second});
                        }
                    }
                    break;
                }
                case Flow::Call:
                    if (auto t = in.branch_target(); t && img_.is_code(*t)) f.callees.insert(*t);
                    if (call_is_noreturn(in)) {
                        n.term = true;
                        n.kind = BlockEnd::NoReturnCall;
                    }
                    break;
                case Flow::Ret:
                    n.term = true;
                    n.kind = BlockEnd::Ret;
                    f.returns = true;
                    {
                        const uint32_t pop = in.nops() ? uint32_t(in.op(0).imm.value.u) : 0;
                        if (f.ret_pop == 0xFFFFFFFF) f.ret_pop = pop;
                        else if (f.ret_pop != pop) f.ret_pop = 0xFFFFFFFE;  // inconsistent
                    }
                    break;
                case Flow::Stop:
                    n.term = true;
                    n.kind = BlockEnd::Stop;
                    break;
                case Flow::CondJump:
                    // Both JA/JAE fallthrough and JB/JBE taken edges prove a
                    // finite unsigned index range. The CMP must be adjacent.
                    if ((is_ja_like(in.mnem()) || in.mnem() == ZYDIS_MNEMONIC_JBE || in.mnem() == ZYDIS_MNEMONIC_JB) && nhist && in.branch_target()) {
                        const Insn& compare = hist[nhist - 1];
                        if (compare.mnem() == ZYDIS_MNEMONIC_CMP && compare.nops() == 2 &&
                            ((compare.op(0).type == ZYDIS_OPERAND_TYPE_REGISTER && compare.op(0).size == 32) || stack_local(compare.op(0)))) {
                            std::optional<uint32_t> constant;
                            int definition = nhist - 1;
                            if (compare.op(1).type == ZYDIS_OPERAND_TYPE_IMMEDIATE) constant = uint32_t(compare.op(1).imm.value.u);
                            else if (compare.op(1).type == ZYDIS_OPERAND_TYPE_REGISTER && compare.op(1).size == 32) {
                                const ZydisRegister reg = compare.op(1).reg.value;
                                for (int h = nhist - 2; h >= 0; --h) {
                                    const Insn& previous = hist[h];
                                    if (classify(previous) != Flow::Normal) break;
                                    if (!writes_register(previous, reg)) continue;
                                    if (previous.mnem() == ZYDIS_MNEMONIC_MOV && previous.nops() == 2 &&
                                        previous.op(0).type == ZYDIS_OPERAND_TYPE_REGISTER && previous.op(0).reg.value == reg && previous.op(0).size == 32 &&
                                        previous.op(1).type == ZYDIS_OPERAND_TYPE_IMMEDIATE) {
                                        constant = uint32_t(previous.op(1).imm.value.u); definition = h;
                                    } else if (previous.mnem() == ZYDIS_MNEMONIC_POP && previous.nops() == 1 &&
                                        previous.op(0).type == ZYDIS_OPERAND_TYPE_REGISTER && previous.op(0).reg.value == reg && previous.op(0).size == 32 && reg != ZYDIS_REGISTER_ESP) {
                                        for (int k = h - 1; k >= 0; --k) {
                                            const Insn& push = hist[k];
                                            if (push.mnem() == ZYDIS_MNEMONIC_PUSH && push.ins.operand_width == 32 &&
                                                push.nops() == 1 && push.op(0).type == ZYDIS_OPERAND_TYPE_IMMEDIATE) {
                                                constant = uint32_t(push.op(0).imm.value.u); definition = k; break;
                                            }
                                            if (classify(push) != Flow::Normal || writes_register(push, ZYDIS_REGISTER_ESP) || writes_memory(push)) break;
                                        }
                                    }
                                    break; // Never look past a clobber of the bound register.
                                }
                            }
                            const uint64_t count = constant ? uint64_t(*constant) + uint64_t(in.mnem() == ZYDIS_MNEMONIC_JNBE || in.mnem() == ZYDIS_MNEMONIC_JBE) : 0;
                            if (count && count <= 4096) {
                                const uint32_t target = is_ja_like(in.mnem()) ? next : *in.branch_target();
                                Guard fact{compare.op(0).type == ZYDIS_OPERAND_TYPE_REGISTER ? compare.op(0).reg.value : ZYDIS_REGISTER_EBP, uint32_t(count)};
                                if (stack_local(compare.op(0))) fact.stack_slot = int32_t(compare.op(0).mem.disp.value);
                                add_guard(target, fact);
                                auto& chain = guard_edges[{in.addr, target}];
                                for (int h = definition; h < nhist; ++h) chain.push_back(hist[h].addr);
                            }
                        }
                    }

                    if (auto t = in.branch_target()) {
                        n.succ.push_back(*t);
                        if (img_.is_code(*t) && !(*t != start && known_starts_.count(*t))) {
                            leaders.insert(*t);
                            work.push_back(*t);
                        }
                    }
                    n.term = true;
                    n.kind = BlockEnd::CondJump;
                    n.succ.push_back(next);
                    leaders.insert(next);
                    work.push_front(next);
                    break;
                case Flow::Jump:
                    n.term = true;
                    if (auto t = in.branch_target()) {
                        n.succ.push_back(*t);
                        if (*t != start && known_starts_.count(*t)) {
                            n.kind = BlockEnd::TailCall;
                        } else {
                            n.kind = BlockEnd::Jump;
                            leaders.insert(*t);
                            work.push_back(*t);
                        }
                    } else if (auto m = in.abs_mem(0); m && img_.import_at(*m)) {
                        n.kind = BlockEnd::ImportJump;
                    } else {
                        JumpTable jt;
                        bool guarded = false;
                        bool resolved = resolve_jump_table(in, jt);
                        if (!resolved) {
                            if (auto guard = guards.find(in.addr); guard != guards.end())
                                resolved = guarded = resolve_guarded_table(in, guard->second.index, guard->second.bound, jt);
                        }
                        if (resolved) {
                            // Bound the table by a preceding "cmp r, imm; ja/jae".
                            uint32_t bound = 0;
                            uint32_t byte_table = 0;
                            for (int h = nhist - 1; h >= 0; --h) {
                                const Insn& p = hist[h];
                                if (p.mnem() == ZYDIS_MNEMONIC_MOVZX && p.nops() == 2 &&
                                    p.op(1).type == ZYDIS_OPERAND_TYPE_MEMORY && p.op(1).size == 8 &&
                                    p.op(1).mem.base != ZYDIS_REGISTER_NONE &&
                                    p.op(1).mem.index == ZYDIS_REGISTER_NONE)
                                    byte_table = uint32_t(p.op(1).mem.disp.value);
                                if (p.mnem() == ZYDIS_MNEMONIC_CMP && p.nops() == 2 &&
                                    p.op(1).type == ZYDIS_OPERAND_TYPE_IMMEDIATE && h + 1 < nhist &&
                                    is_ja_like(hist[h + 1].mnem())) {
                                    const uint32_t imm = uint32_t(p.op(1).imm.value.u);
                                    bound = hist[h + 1].mnem() == ZYDIS_MNEMONIC_JNBE ? imm + 1 : imm;
                                    break;
                                }
                            }
                            if (bound && byte_table && img_.in_image(byte_table, bound)) {
                                uint32_t maxidx = 0;
                                for (uint32_t k = 0; k < bound; ++k)
                                    maxidx = std::max<uint32_t>(maxidx, img_.read8(byte_table + k));
                                for (uint32_t k = 0; k < bound; ++k) {
                                    const uint32_t ba = byte_table + k;
                                    if (img_.is_code(ba)) cover_[ba - text_lo_] = kTable;
                                }
                                bound = maxidx + 1;
                            }
                            if (!jt.displaced && bound && bound < jt.targets.size()) jt.targets.resize(bound);
                            if (guarded) guarded_tables.insert(in.addr);
                            else for (uint32_t k = 0; k < jt.targets.size() * 4; ++k)
                                if (img_.is_code(jt.table + k)) cover_[jt.table + k - text_lo_] = kTable;
                            n.kind = BlockEnd::JumpTable;
                            for (uint32_t t : jt.targets) {
                                n.succ.push_back(t);
                                leaders.insert(t);
                                forced.insert(t);
                                work.push_back(t);
                            }
                            tables_[in.addr] = std::move(jt);
                        } else {
                            n.kind = BlockEnd::IndirectJump;
                            f.has_indirect_jump = true;
                        }
                    }
                    break;
            }
            nodes[a] = std::move(n);
            if (nodes[a].term) break;
            if (nhist == history_size) {
                std::move(hist + 1, hist + history_size, hist);
                nhist = history_size - 1;
            }
            hist[nhist++] = in;
            a = next;
        }
    }

    // Prove every incoming dispatch path, including loopback guards. A no-op
    // can transfer a range only if all of its own incoming paths are proved;
    // jumping directly into a conditional after its CMP must also be rejected.
    std::map<uint32_t, std::vector<uint32_t>> predecessors;
    for (const auto& [address, node] : nodes) {
        if (node.term) for (auto target : node.succ) predecessors[target].push_back(address);
        else predecessors[address + node.len].push_back(address);
    }
    bool rejected = false;
    for (uint32_t dispatch : guarded_tables) {
        const auto range = guards.at(dispatch);
        std::set<uint32_t> visiting;
        std::set<std::pair<uint32_t, uint32_t>> byte_maps;
        std::function<bool(uint32_t, Guard)> prove = [&](uint32_t target, Guard expected) {
            if (target == start || known_starts_.count(target) || visiting.size() >= 64 || !visiting.insert(target).second) return false;
            const auto inputs = predecessors.find(target);
            bool valid = inputs != predecessors.end() && !inputs->second.empty();
            if (valid) for (auto source : inputs->second) {
                const Edge edge{source, target};
                if (const auto root = guard_edges.find(edge); root != guard_edges.end()) {
                    const auto fact = guards.find(target);
                    const auto& chain = root->second;
                    if (chain.empty() || fact == guards.end() || !same_guard(fact->second, expected)) valid = false;
                    uint32_t next = source;
                    for (auto previous = chain.rbegin(); valid && previous != chain.rend(); ++previous) {
                        const auto incoming = predecessors.find(next);
                        if (known_starts_.count(next) || incoming == predecessors.end() || incoming->second.size() != 1 || incoming->second.front() != *previous) valid = false;
                        next = *previous;
                    }
                } else if (const auto transfer = guard_transfers.find(edge); transfer != guard_transfers.end()) {
                    const auto& fact = transfer->second;
                    if (!same_guard(fact.output, expected) || !prove(source, fact.input)) valid = false;
                    else if (fact.bytes) byte_maps.emplace(fact.table, fact.bytes);
                } else valid = false;
                if (!valid) break;
            }
            visiting.erase(target); return valid;
        };
        const bool valid = range.bound && !range.stack_slot && prove(dispatch, range);
        if (!valid) {
            nodes.at(dispatch).kind = BlockEnd::IndirectJump;
            nodes.at(dispatch).succ.clear();
            tables_.erase(dispatch);
            rejected = true;
        } else {
            for (const auto& [table, bytes] : byte_maps)
                for (uint32_t k = 0; k < bytes; ++k)
                    if (img_.is_code(table + k)) cover_[table + k - text_lo_] = kTable;
            const auto& table = tables_.at(dispatch);
            for (uint32_t k = 0; k < table.targets.size() * 4; ++k)
                if (img_.is_code(table.table + k)) cover_[table.table + k - text_lo_] = kTable;
        }
    }
    if (rejected) {
        // Discard bodies reached only through a rejected candidate's pointers.
        std::set<uint32_t> reachable;
        std::deque<uint32_t> pending{start};
        while (!pending.empty()) {
            const auto address = pending.front(); pending.pop_front();
            const auto node = nodes.find(address);
            if (node == nodes.end() || !reachable.insert(address).second) continue;
            if (node->second.term) for (auto target : node->second.succ) pending.push_back(target);
            else pending.push_back(address + node->second.len);
        }
        for (auto node = nodes.begin(); node != nodes.end(); )
            if (!reachable.count(node->first)) node = nodes.erase(node); else ++node;
        f.callees.clear(); f.insn_count = uint32_t(nodes.size()); f.returns = false; f.ret_pop = 0xFFFFFFFF; f.has_invalid = false;
        for (const auto& [address, node] : nodes) {
            Insn instruction;
            if (node.kind == BlockEnd::Invalid || !dis_.decode(address, instruction)) { f.has_invalid = true; continue; }
            if (classify(instruction) == Flow::Call)
                if (const auto target = instruction.branch_target(); target && img_.is_code(*target)) f.callees.insert(*target);
            if (node.kind == BlockEnd::Ret) {
                f.returns = true;
                const uint32_t pop = instruction.nops() ? uint32_t(instruction.op(0).imm.value.u) : 0;
                if (f.ret_pop == 0xFFFFFFFF) f.ret_pop = pop; else if (f.ret_pop != pop) f.ret_pop = 0xFFFFFFFE;
            }
        }
    }
    f.has_indirect_jump = std::any_of(nodes.begin(), nodes.end(), [](const auto& item) { return item.second.kind == BlockEnd::IndirectJump; });

    // Form blocks from the explored instructions.
    std::vector<uint32_t> addrs;
    addrs.reserve(nodes.size());
    for (auto& [a, n] : nodes) addrs.push_back(a);
    std::sort(addrs.begin(), addrs.end());
    Block cur;
    bool open = false;
    for (size_t i = 0; i < addrs.size(); ++i) {
        const uint32_t a = addrs[i];
        const Node& n = nodes[a];
        if (open && (leaders.count(a) || cur.end != a)) {
            // Close the previous block by fallthrough into this leader or a gap.
            cur.kind = BlockEnd::Fallthrough;
            cur.succ = {cur.end};
            f.blocks[cur.start] = cur;
            open = false;
        }
        if (!open) {
            cur = Block{};
            cur.start = a;
            open = true;
        }
        cur.end = a + n.len;
        if (n.term) {
            cur.kind = n.kind;
            cur.succ = n.succ;
            f.blocks[cur.start] = cur;
            open = false;
        }
    }
    if (open) {
        cur.kind = BlockEnd::Fallthrough;
        cur.succ = {cur.end};
        f.blocks[cur.start] = cur;
    }
    // A fallthrough into another function's entry is a tail call.
    for (auto& [s, b] : f.blocks)
        if (b.kind == BlockEnd::Fallthrough && !f.blocks.count(b.end)) b.kind = BlockEnd::TailCall;
    return f;
}

void Discovery::compute_noreturn() {
    std::set<uint32_t> nr;
    for (auto& [a, f] : funcs_) nr.insert(a);
    bool changed = true;
    while (changed) {
        changed = false;
        for (auto it = nr.begin(); it != nr.end();) {
            const Function& f = funcs_.at(*it);
            bool ret = f.returns || f.has_indirect_jump || f.has_invalid;
            for (auto& [s, b] : f.blocks) {
                if (ret) break;
                if (b.kind == BlockEnd::ImportJump) ret = true;
                // Any edge leaving the function is a tail call into another entry.
                for (uint32_t t : b.succ)
                    if (!f.blocks.count(t) && !nr.count(t)) ret = true;
                if (b.kind == BlockEnd::TailCall && b.succ.empty()) ret = true;
            }
            if (ret) {
                it = nr.erase(it);
                changed = true;
            } else {
                ++it;
            }
        }
    }
    noreturn_funcs_ = std::move(nr);
}

void Discovery::mark_coverage() {
    for (uint8_t& c : cover_)
        if (c == kCode || c == kPadding) c = kUnknown;
    for (auto& [a, f] : funcs_)
        for (auto& [s, b] : f.blocks)
            for (uint32_t x = b.start; x < b.end && x < text_hi_; ++x)
                if (x >= text_lo_ && cover_[x - text_lo_] != kTable) cover_[x - text_lo_] = kCode;
    for (uint32_t x = text_lo_; x < text_hi_; ++x) {
        uint8_t& c = cover_[x - text_lo_];
        if (c != kUnknown) continue;
        const uint8_t v = img_.read8(x);
        if (v == 0xCC || v == 0x90) c = kPadding;
    }
}

uint32_t Discovery::scan_gaps_for_functions() {
    // Unreferenced (dead) functions: MSVC lays functions out on 16-byte
    // boundaries separated by int3 padding, so a gap that starts aligned or
    // right after int3 padding is taken as a function entry if it decodes
    // cleanly. New callees are drained normally, and rounds repeat until no
    // more functions are found.
    uint32_t added = 0;
    for (int round = 0; round < 1; ++round) {
        uint32_t round_added = 0;
        std::deque<uint32_t> queue;
        for (auto [lo, hi] : gaps(1)) {
            // Gap boundaries: aligned, after int3 padding, or directly after a
            // terminated block (hand-written CRT code is packed without padding).
            const bool after_int3 = lo > text_lo_ && img_.read8(lo - 1) == 0xCC;
            const bool after_code = lo > text_lo_ && cover_[lo - 1 - text_lo_] == kCode;
            if ((lo & 0xF) && !after_int3 && !after_code) continue;
            known_starts_.insert(lo);
            Function f = build(lo);
            if (f.has_invalid || f.insn_count < 2) {
                known_starts_.erase(lo);
                continue;
            }
            for (uint32_t cal : f.callees)
                if (known_starts_.insert(cal).second) queue.push_back(cal);
            funcs_[lo] = std::move(f);
            ++round_added;
        }
        while (!queue.empty()) {
            const uint32_t a = queue.front();
            queue.pop_front();
            Function f = build(a);
            for (uint32_t cal : f.callees)
                if (known_starts_.insert(cal).second) queue.push_back(cal);
            funcs_[a] = std::move(f);
            ++round_added;
        }
        mark_coverage();
        added += round_added;
        if (!round_added) break;
    }
    return added;
}

void Discovery::run() {
    std::deque<uint32_t> queue;
    std::map<uint32_t, uint32_t> thin_callbacks;
    std::set<uint32_t> authoritative_starts;
    known_starts_.insert(cfg_.external_entries.begin(), cfg_.external_entries.end());
    auto seed = [&](uint32_t a) {
        if (img_.is_code(a)) {
            authoritative_starts.insert(a);
            if (known_starts_.insert(a).second) queue.push_back(a);
        }
    };
    if (!cfg_.only_entries) {
        seed(img_.entry_point());
        for (const Export& e : img_.exports()) seed(e.addr);
    }
    for (uint32_t a : cfg_.extra_entries) seed(a);
    if (const auto& tls = img_.tls(); !cfg_.only_entries && tls && tls->callbacks)
        for (uint32_t p = tls->callbacks; img_.in_image(p, 4) && img_.read32(p); p += 4) seed(img_.read32(p));

    if (!cfg_.only_entries) {
        // MSVC emits packed six-byte import jump thunks. These are legitimate
        // entry points even when stripped images omit relocations and only
        // indirect data references reach them. Require at least two adjacent
        // exact FF25/known-IAT instructions: individual tail jumps inside real
        // bodies and arbitrary nearby bytes must not become new entry seeds.
        const auto thunk = [&](uint32_t address) {
            if (!img_.in_image(address, 6) || !img_.is_code(address + 5) ||
                img_.read8(address) != 0xFF || img_.read8(address + 1) != 0x25 ||
                !img_.import_at(img_.read32(address + 2))) return false;
            Insn instruction;
            return dis_.decode(address, instruction) && instruction.ins.length == 6 &&
                   instruction.mnem() == ZYDIS_MNEMONIC_JMP && instruction.abs_mem(0).has_value();
        };
        for (const auto& section : img_.sections()) if (section.executable()) {
            const uint64_t end = uint64_t(section.va) + section.vsize;
            uint64_t address = section.va;
            while (address + 12 <= end) {
                if (!thunk(uint32_t(address)) || !thunk(uint32_t(address + 6))) { ++address; continue; }
                do {
                    const auto before = known_starts_.size(); seed(uint32_t(address));
                    if (known_starts_.size() != before) ++seeds_import_thunks_;
                    address += 6;
                } while (address + 6 <= end && thunk(uint32_t(address)));
            }
        }
        // Some stripped MSVC images have readonly callback/vtable pointers to
        // isolated code-folding jump stubs. Do not infer a vtable's extent from
        // numeric "code pointers": UTF16 strings can fall in the code VA range.
        // Instead require exact independently recognizable function bytes:
        // a 16-aligned five-byte E9 followed by eleven INT3 padding bytes.
        for (const auto& section : img_.sections()) {
            if (section.executable() || section.writable() || !(section.characteristics & 0x40000000)) continue;
            const uint32_t size = std::min(section.raw_size, section.vsize);
            for (uint32_t offset = 0; uint64_t(offset) + 4 <= size; offset += 4) {
                const uint32_t reference = section.va + offset;
                if (reference & 3) continue;
                const uint32_t address = img_.read32(reference);
                if (!thin_callbacks.count(address))
                    if (auto target = thin_callback(img_, dis_, address)) thin_callbacks.emplace(address, *target);
            }
        }
    }

    auto drain = [&]() {
        while (!queue.empty()) {
            const uint32_t a = queue.front();
            queue.pop_front();
            Function f = build(a);
            for (uint32_t c : f.callees)
                if (known_starts_.insert(c).second) {
                    queue.push_back(c);
                    ++seeds_calls_;
                }
            funcs_[a] = std::move(f);
        }
    };

    // Relocations are processed once each. Those inside code are only used
    // once the containing instruction has been decoded, so jump-table bases
    // and case labels in not-yet-discovered code are never mistaken for entries.
    std::vector<bool> reloc_done(img_.relocations().size(), false);
    auto reloc_pass = [&]() {
        if (cfg_.no_reloc_entries || cfg_.only_entries) return;
        const auto& relocs = img_.relocations();
        for (size_t i = 0; i < relocs.size(); ++i) {
            if (reloc_done[i]) continue;
            const uint32_t r = relocs[i];
            if (img_.is_code(r)) {
                const uint8_t c = cover_[r - text_lo_];
                if (c == kTable) {
                    reloc_done[i] = true;
                    continue;
                }
                if (c != kCode) continue;
            }
            reloc_done[i] = true;
            const uint32_t v = img_.read32(r);
            if (!img_.is_code(v) || cover_[v - text_lo_] == kTable) continue;
            if (known_starts_.insert(v).second) {
                queue.push_back(v);
                ++seeds_relocs_;
            }
        }
    };
    auto thin_callback_pass = [&]() {
        auto add = [&](const auto& candidates) {
            for (const auto& [address, target] : candidates) {
                // Require a separately discovered destination. This avoids
                // turning pointer-looking constants into new deep analyses.
                if (!known_starts_.count(target)) continue;
                const auto before = known_starts_.size(); seed(address);
                if (known_starts_.size() != before) ++seeds_thin_callbacks_;
            }
        };
        add(thin_callbacks);
        add(immediate_thin_callbacks_);
    };
    auto rebuild_all = [&]() {
        compute_noreturn();
        for (auto& [a, f] : funcs_) f = build(a);
        for (auto& [a, f] : funcs_)
            for (uint32_t c : f.callees)
                if (known_starts_.insert(c).second) queue.push_back(c);
        drain();
        mark_coverage();
    };

    const bool gap_scan = !cfg_.only_entries && !std::getenv("RECOMP_NO_GAPSCAN");
    for (int iter = 0; iter < 32; ++iter) {
        const size_t before = known_starts_.size();
        drain();
        mark_coverage();
        reloc_pass();
        drain();
        thin_callback_pass();
        drain();
        rebuild_all();
        if (known_starts_.size() != before) continue;
        if (!gap_scan) break;
        gap_phase_ = true;
        const uint32_t g = scan_gaps_for_functions();
        seeds_gaps_ += g;
        if (!g) break;
    }
    // Discard speculative code starts inside inferred table data. Config,
    // entry/export/TLS and structurally proven thunk/callback entries outrank
    // this inference: executable bytes can also be consumed as table data.
    for (auto it = funcs_.begin(); it != funcs_.end();) {
        const uint32_t a = it->first;
        if (a >= text_lo_ && a < text_hi_ && cover_[a - text_lo_] == kTable && !authoritative_starts.count(a)) {
            known_starts_.erase(a);
            it = funcs_.erase(it);
        } else {
            ++it;
        }
    }
    for (auto& [a, f] : funcs_) f = build(a);
    compute_noreturn();
    mark_coverage();
}

Discovery::Coverage Discovery::coverage() const {
    Coverage c;
    c.total = cover_.size();
    for (uint8_t v : cover_) {
        if (v == kCode) ++c.code;
        else if (v == kTable) ++c.table_data;
        else if (v == kPadding) ++c.padding;
        else ++c.unknown;
    }
    return c;
}

std::vector<std::pair<uint32_t, uint32_t>> Discovery::gaps(size_t min_len) const {
    std::vector<std::pair<uint32_t, uint32_t>> out;
    uint32_t i = 0;
    const uint32_t n = uint32_t(cover_.size());
    while (i < n) {
        if (cover_[i] != kUnknown) {
            ++i;
            continue;
        }
        uint32_t j = i;
        while (j < n && cover_[j] == kUnknown) ++j;
        if (j - i >= min_len) out.emplace_back(text_lo_ + i, text_lo_ + j);
        i = j;
    }
    return out;
}

}  // namespace recomp
