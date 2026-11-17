// Maps SHA-verified registered PE32 modules into one guest address space.
// No guest x86 bytes are executed: exports dispatch to their lifted C bodies.
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstring>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <mutex>
#include <set>
#include <vector>

#include "recomp/host.h"
#include "recomp/startup_trace.h"
#include "recomp/sha256.h"

namespace rt {
namespace {
std::atomic<bool> g_initialized{false};
std::vector<uint32_t> g_attach_order;
ImportResolver g_import_resolver = nullptr;
ImportResolver g_guest_export_resolver = nullptr;
// The lock covers both the flag and dispatch: after suppression returns, another
// thread cannot begin a new callout for that DLL. Reentrant DLL callbacks may
// call DisableThreadLibraryCalls themselves, as permitted during DLL startup.
std::recursive_mutex g_notification_mutex;
std::set<uint32_t> g_disabled_thread_notifications;

std::string module_key(std::string name) {
    const size_t slash = name.find_last_of("/\\");
    if (slash != std::string::npos) name.erase(0, slash + 1);
    std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    if (name.find('.') == std::string::npos) name += ".dll";
    return name;
}
int module_index(const std::string& name) {
    const std::string key = module_key(name);
    for (uint32_t i = 0; i < recomp_module_count; ++i)
        if (module_key(recomp_modules[i].name) == key) return int(i);
    return -1;
}
bool in_image(const RecompImageInfo& image, uint32_t address, uint64_t size) {
    return address >= image.image_base && uint64_t(address) + size <= uint64_t(image.image_base) + image.image_size;
}

// Validate and stage every image before touching guest memory.
bool stage_image(const std::filesystem::path& path, const RecompImageInfo& info,
                 std::vector<uint8_t>& mapped, std::string& error) {
    auto fail = [&](const char* why) { error = path.string() + ": " + why; return false; };
    std::ifstream input(path, std::ios::binary);
    if (!input) return fail("cannot open module");
    std::vector<uint8_t> file((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    if (recomp::sha256_hex(file.data(), file.size()) != info.sha256) return fail("SHA-256 differs from the lifted build");
    auto fits = [&](uint64_t p, uint64_t n) { return p <= file.size() && n <= file.size() - p; };
    auto u16 = [&](size_t p) { uint16_t v; std::memcpy(&v, file.data() + p, 2); return v; };
    auto u32 = [&](size_t p) { uint32_t v; std::memcpy(&v, file.data() + p, 4); return v; };
    if (!fits(0, 64) || u16(0) != 0x5A4D) return fail("invalid DOS header");
    const uint32_t pe = u32(0x3C);
    if (!fits(pe, 24) || u32(pe) != 0x4550 || u16(pe + 4) != 0x14C) return fail("invalid x86 PE header");
    const uint16_t sections = u16(pe + 6), opt_size = u16(pe + 20);
    const uint64_t opt = uint64_t(pe) + 24;
    if (opt_size < 224 || !fits(opt, opt_size) || u16(opt) != 0x10B ||
        !fits(opt + opt_size, uint64_t(sections) * 40)) return fail("truncated PE32 tables");
    const uint32_t file_base = u32(opt + 28), image_size = u32(opt + 56), headers = u32(opt + 60);
    if (!image_size || image_size != info.image_size || headers > image_size || !fits(0, headers)) return fail("unexpected image layout");
    if (uint64_t(info.image_base) + image_size > kReturnSentinel || info.image_base < 0x10000 ||
        (info.image_base & (kGranularity - 1))) return fail("invalid guest image range");
    if (info.entry && !in_image(info, info.entry, 1)) return fail("invalid module entry point");
    mapped.assign(image_size, 0);
    std::memcpy(mapped.data(), file.data(), headers);
    for (uint32_t i = 0; i < sections; ++i) {
        const size_t s = size_t(opt + opt_size + uint64_t(i) * 40);
        const uint32_t virtual_size = u32(s + 8), rva = u32(s + 12), raw_size = u32(s + 16), raw = u32(s + 20);
        const uint32_t copy = std::min(raw_size, virtual_size ? virtual_size : raw_size);
        if (uint64_t(rva) + std::max(virtual_size, copy) > image_size || !fits(raw, copy)) return fail("invalid section extent");
        if (copy) std::memcpy(mapped.data() + rva, file.data() + raw, copy);
    }
    const uint32_t delta = info.image_base - file_base;
    if (delta) {
        if (u32(opt + 92) <= 5) return fail("rebased module has no relocation directory");
        const uint32_t reloc = u32(opt + 96 + 5 * 8), length = u32(opt + 100 + 5 * 8);
        if (!reloc || !length || uint64_t(reloc) + length > image_size) return fail("invalid relocation directory");
        auto m16 = [&](size_t p) { uint16_t v; std::memcpy(&v, mapped.data() + p, 2); return v; };
        auto m32 = [&](size_t p) { uint32_t v; std::memcpy(&v, mapped.data() + p, 4); return v; };
        uint64_t at = reloc, end = uint64_t(reloc) + length;
        while (at < end) {
            if (end - at < 8) return fail("truncated relocation block");
            const uint32_t page = m32(at), block = m32(at + 4);
            if (block < 8 || (block & 1) || block > end - at) return fail("invalid relocation block");
            for (uint64_t p = at + 8; p < at + block; p += 2) {
                const uint16_t item = m16(p), type = item >> 12;
                if (!type) continue;
                const uint64_t target = uint64_t(page) + (item & 0xFFF);
                if (type != 3 || target + 4 > image_size) return fail("unsupported or invalid PE relocation");
                const uint32_t value = m32(target) + delta;
                std::memcpy(mapped.data() + target, &value, 4);
            }
            at += block;
        }
        std::memcpy(mapped.data() + opt + 28, &info.image_base, 4);
    }
    if (info.tls_end < info.tls_start || (info.tls_end > info.tls_start &&
        !in_image(info, info.tls_start, uint64_t(info.tls_end) - info.tls_start)) ||
        (info.tls_index && !in_image(info, info.tls_index, 4)) ||
        (info.tls_callbacks && !in_image(info, info.tls_callbacks, 4))) return fail("invalid TLS descriptor");
    return true;
}

void tls_callbacks(X86* cpu, const RecompModule& module, uint32_t reason) {
    const RecompImageInfo& info = *module.image;
    if (!info.tls_callbacks) return;
    uint32_t at = info.tls_callbacks;
    for (uint32_t n = 0; n < 1024; ++n, at += 4) {
        if (!in_image(info, at, 4)) fatal("TLS callback table escapes %s", module.name);
        const uint32_t callback = rd32(at);
        if (!callback) return;
        invoke(cpu, callback, {info.image_base, reason, 0}, true);
    }
    fatal("TLS callback table is unterminated in %s", module.name);
}
}  // namespace

void set_import_resolver(ImportResolver resolver) { g_import_resolver = resolver; }
void set_guest_export_resolver(ImportResolver resolver) { g_guest_export_resolver = resolver; }

uint32_t thunk_for_import(uint32_t index) { return kThunkBase + index * 16; }

uint32_t guest_module_handle(const std::string& name) {
    if (name.empty()) return recomp_image_info.image_base;
    const int i = module_index(name);
    return i < 0 ? 0 : recomp_modules[i].image->image_base;
}
uint32_t guest_module_export(uint32_t base, const char* name, uint16_t ordinal) {
    for (uint32_t i = 0; i < recomp_module_count; ++i) {
        const RecompModule& module = recomp_modules[i];
        if (module.image->image_base != base) continue;
        for (uint32_t j = 0; j < module.export_count; ++j) {
            const RecompExport& exp = module.exports[j];
            if (name ? (exp.name && std::strcmp(exp.name, name) == 0) : exp.ordinal == ordinal) return exp.addr;
        }
    }
    return 0;
}

uint32_t resolve_guest_module_export(uint32_t base, const char* name, uint16_t ordinal) {
    const uint32_t original = guest_module_export(base, name, ordinal);
    if (!original || !g_guest_export_resolver) return original;
    for (uint32_t i = 0; i < recomp_module_count; ++i) {
        const auto& module = recomp_modules[i];
        if (module.image->image_base != base) continue;
        for (uint32_t j = 0; j < module.export_count; ++j) {
            const auto& entry = module.exports[j];
            if (name ? (entry.name && std::strcmp(entry.name, name) == 0) : entry.ordinal == ordinal) {
                const uint32_t native = g_guest_export_resolver(module.name, entry.name, entry.ordinal);
                return native ? native : original;
            }
        }
    }
    return original;
}

bool load_image(const std::string& exe_path, std::string& error) {
    if (!recomp_module_count) { error = "empty guest module registry"; return false; }
    const std::filesystem::path main_path(exe_path);
    std::vector<std::vector<uint8_t>> images(recomp_module_count);
    uint64_t imports = 0;
    for (uint32_t i = 0; i < recomp_module_count; ++i) {
        const RecompModule& module = recomp_modules[i];
        const RecompImageInfo& info = *module.image;
        for (uint32_t j = 0; j < i; ++j) {
            const RecompImageInfo& prior = *recomp_modules[j].image;
            if (info.image_base < uint64_t(prior.image_base) + prior.image_size &&
                prior.image_base < uint64_t(info.image_base) + info.image_size) {
                error = "overlapping registered module ranges"; return false;
            }
        }
        auto path = i ? main_path.parent_path() / module.name : main_path;
        if (i && !std::filesystem::exists(path))
            if (const char* directory = std::getenv("WRC4_RUNTIME_DIR"))
                path = std::filesystem::path(directory) / module.name;
        if (!stage_image(path, info, images[i], error)) return false;
        imports += module.import_count;
        for (uint32_t j = 0; j < module.import_count; ++j)
            if (!in_image(info, module.imports[j].iat, 4)) { error = "IAT slot outside registered module"; return false; }
    }
    if (imports > 0x8000) { error = "import thunks exceed their reserved dispatch range"; return false; }
    // Reserve every DLL before heap/TEB allocations can occupy a preferred range.
    for (uint32_t i = 0; i < recomp_module_count; ++i) {
        const auto& info = *recomp_modules[i].image;
        if (vm_alloc(info.image_base, info.image_size, true) != info.image_base) {
            error = "guest module range is not available: " + std::string(recomp_modules[i].name); return false;
        }
        std::memcpy(host_ptr(info.image_base), images[i].data(), images[i].size());
        if (info.tls_index) wr32(info.tls_index, i);
    }
    uint32_t thunk_index = 0;
    for (uint32_t i = 0; i < recomp_module_count; ++i) {
        const auto& module = recomp_modules[i];
        for (uint32_t j = 0; j < module.import_count; ++j) {
            const auto& imp = module.imports[j];
            const int dependency = module_index(imp.dll);
            uint32_t target = 0;
            if (dependency >= 0) {
                target = resolve_guest_module_export(recomp_modules[dependency].image->image_base,
                                             imp.name && *imp.name ? imp.name : nullptr, imp.ordinal);
                if (!target) { error = std::string(module.name) + ": unresolved guest import " + imp.dll + "!" + imp.name; return false; }
            } else {
                if (g_import_resolver)
                    target = g_import_resolver(imp.dll, imp.name && *imp.name ? imp.name : nullptr, imp.ordinal);
                if (!target) {
                    target = thunk_for_import(thunk_index++);
                    register_thunk(target, imp.fn);
                }
            }
            wr32(imp.iat, target);
        }
        startup_trace("image.ready", module.image->image_base, module.image->image_size);
        log("loaded %s (%u imports)", module.name, module.import_count);
    }
    return true;
}

bool disable_thread_library_calls(uint32_t module) {
    std::lock_guard lk(g_notification_mutex);
    // Registry entry zero is the executable, not an HMODULE for this operation.
    for (uint32_t i = 1; i < recomp_module_count; ++i) {
        const RecompImageInfo& image = *recomp_modules[i].image;
        if (image.image_base != module) continue;
        // TLS callbacks are part of the static TLS contract even with no data
        // template; suppressing that module's thread initialization is unsafe.
        if (image.tls_start || image.tls_end || image.tls_index || image.tls_zero_fill || image.tls_callbacks) return false;
        g_disabled_thread_notifications.insert(module);
        return true;
    }
    return false;
}

bool initialize_modules(X86* cpu, std::string& error) {
    if (g_initialized.load(std::memory_order_acquire)) return true;
    g_attach_order.clear();
    std::vector<uint8_t> state(recomp_module_count);
    std::function<void(uint32_t)> visit = [&](uint32_t i) {
        if (state[i]) return;  // PE import cycles initialize in deterministic DFS order.
        state[i] = 1;
        const auto& module = recomp_modules[i];
        for (uint32_t j = 0; j < module.import_count; ++j) {
            const int dependency = module_index(module.imports[j].dll);
            if (dependency > 0) visit(uint32_t(dependency));
        }
        state[i] = 2;
        if (i) g_attach_order.push_back(i);
    };
    visit(0);
    for (uint32_t i = 1; i < recomp_module_count; ++i) visit(i);
    for (uint32_t i : g_attach_order) {
        const auto& module = recomp_modules[i];
        tls_callbacks(cpu, module, 1);
        if (module.image->entry && !invoke(cpu, module.image->entry, {module.image->image_base, 1, 0}, true)) {
            error = std::string(module.name) + ": DLL_PROCESS_ATTACH failed"; return false;
        }
    }
    tls_callbacks(cpu, recomp_modules[0], 1);
    g_initialized.store(true, std::memory_order_release);
    return true;
}

void notify_modules(X86* cpu, uint32_t reason) {
    if (!g_initialized.load(std::memory_order_acquire)) return;
    auto notify = [&](uint32_t i) {
        std::lock_guard lk(g_notification_mutex);
        const auto& module = recomp_modules[i];
        if ((reason == 2 || reason == 3) && g_disabled_thread_notifications.count(module.image->image_base)) return;
        tls_callbacks(cpu, module, reason);
        if (i && module.image->entry) invoke(cpu, module.image->entry, {module.image->image_base, reason, 0}, true);
    };
    if (reason == 3) {
        notify(0);
        for (auto i = g_attach_order.rbegin(); i != g_attach_order.rend(); ++i) notify(*i);
    } else {
        for (uint32_t i : g_attach_order) notify(i);
        notify(0);
    }
}
}  // namespace rt
