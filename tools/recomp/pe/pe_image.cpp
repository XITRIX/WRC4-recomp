#include "pe/pe_image.h"

#include <algorithm>
#include <cstring>
#include <fstream>

#include "recomp/sha256.h"

namespace recomp {

namespace {

template <typename T>
bool read_at(const std::vector<uint8_t>& file, size_t off, T& out) {
    if (off > file.size() || sizeof(T) > file.size() - off) return false;
    std::memcpy(&out, file.data() + off, sizeof(T));
    return true;
}

std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return std::tolower(c); });
    return s;
}

}  // namespace

std::optional<PeImage> PeImage::load(const std::string& path, std::string& error) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        error = "cannot open " + path;
        return std::nullopt;
    }
    std::vector<uint8_t> file((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    auto fail = [&](const char* why) -> std::optional<PeImage> {
        error = std::string("invalid PE32 image: ") + why;
        return std::nullopt;
    };
    uint16_t mz = 0;
    uint32_t pe_off = 0, sig = 0;
    if (!read_at(file, 0, mz) || mz != 0x5A4D || !read_at(file, 0x3C, pe_off) ||
        !read_at(file, pe_off, sig) || sig != 0x00004550)
        return fail("missing MZ/PE header");
    uint16_t machine = 0, nsections = 0, opt_size = 0, magic = 0;
    const size_t pe = pe_off, opt = pe + 24;
    if (!read_at(file, pe + 4, machine) || !read_at(file, pe + 6, nsections) ||
        !read_at(file, pe + 20, opt_size) || !read_at(file, opt, magic) ||
        opt_size < 96 || opt + opt_size > file.size())
        return fail("truncated optional header");
    if (machine != 0x14C || magic != 0x10B) return fail("only PE32 i386 images are supported");

    PeImage img;
    uint32_t entry_rva = 0, size_of_headers = 0, ndirs = 0;
    read_at(file, opt + 16, entry_rva);
    read_at(file, opt + 28, img.image_base_);
    read_at(file, opt + 56, img.image_size_);
    read_at(file, opt + 60, size_of_headers);
    read_at(file, opt + 92, ndirs);
    if (!img.image_size_ || img.image_size_ > (512u << 20) ||
        uint64_t(img.image_base_) + img.image_size_ > (1ull << 32) ||
        entry_rva >= img.image_size_ || size_of_headers > img.image_size_ || size_of_headers > file.size())
        return fail("invalid image/header extent (maximum supported image: 512 MiB)");
    img.entry_point_ = entry_rva ? img.image_base_ + entry_rva : 0;

    struct Dir { uint32_t rva = 0, size = 0; };
    std::vector<Dir> dirs(std::min<uint32_t>(ndirs, 16));
    if (96 + dirs.size() * 8 > opt_size) return fail("truncated data directory");
    for (size_t i = 0; i < dirs.size(); ++i) {
        read_at(file, opt + 96 + i * 8, dirs[i].rva);
        read_at(file, opt + 100 + i * 8, dirs[i].size);
        // The certificate directory is a file offset, not an RVA.
        if (i != 4 && dirs[i].rva && uint64_t(dirs[i].rva) + dirs[i].size > img.image_size_)
            return fail("data directory outside image");
    }

    img.mapped_.assign(img.image_size_, 0);
    std::memcpy(img.mapped_.data(), file.data(), size_of_headers);
    const size_t sec_off = opt + opt_size;
    if (sec_off + size_t(nsections) * 40 > file.size()) return fail("truncated section table");
    for (uint16_t i = 0; i < nsections; ++i) {
        const size_t s = sec_off + size_t(i) * 40;
        char name[9] = {};
        std::memcpy(name, file.data() + s, 8);
        Section sec;
        sec.name = name;
        uint32_t rva = 0, raw_ptr = 0;
        read_at(file, s + 8, sec.vsize);
        read_at(file, s + 12, rva);
        read_at(file, s + 16, sec.raw_size);
        read_at(file, s + 20, raw_ptr);
        read_at(file, s + 36, sec.characteristics);
        if (!sec.vsize) sec.vsize = sec.raw_size;
        if (uint64_t(rva) + sec.vsize > img.image_size_ ||
            uint64_t(raw_ptr) + sec.raw_size > file.size()) return fail("section outside image/file");
        sec.va = img.image_base_ + rva;
        const uint32_t copy = std::min(sec.raw_size, sec.vsize);
        std::memcpy(img.mapped_.data() + rva, file.data() + raw_ptr, copy);
        img.sections_.push_back(sec);
    }
    auto range = [&](uint32_t rva, uint64_t n) { return uint64_t(rva) + n <= img.image_size_; };
    auto u16 = [&](uint32_t rva) -> uint16_t {
        uint16_t v = 0;
        if (range(rva, 2)) std::memcpy(&v, img.mapped_.data() + rva, 2);
        return v;
    };
    auto u32 = [&](uint32_t rva) -> uint32_t {
        uint32_t v = 0;
        if (range(rva, 4)) std::memcpy(&v, img.mapped_.data() + rva, 4);
        return v;
    };
    auto str = [&](uint32_t rva, std::string& s) -> bool {
        if (!range(rva, 1)) return false;
        const char* p = reinterpret_cast<const char*>(img.mapped_.data() + rva);
        const size_t n = strnlen(p, img.image_size_ - rva);
        if (n == img.image_size_ - rva) return false;
        s.assign(p, n);
        return true;
    };

    // Imports (directory 1).
    if (dirs.size() > 1 && dirs[1].rva) {
        uint32_t d = dirs[1].rva;
        const uint64_t end = uint64_t(d) + dirs[1].size;
        for (;;) {
            if (!range(d, 20) || uint64_t(d) + 20 > end) return fail("unterminated import directory");
            const uint32_t ilt = u32(d), name_rva = u32(d + 12), iat = u32(d + 16);
            if (!name_rva && !iat) break;
            std::string dll;
            if (!name_rva || !iat || !str(name_rva, dll) || dll.empty()) return fail("invalid import DLL name/IAT");
            dll = lower(dll);
            const uint32_t lookup = ilt ? ilt : iat;
            for (uint32_t k = 0;; ++k) {
                const uint64_t slot = uint64_t(lookup) + uint64_t(k) * 4;
                const uint64_t target = uint64_t(iat) + uint64_t(k) * 4;
                if (slot + 4 > img.image_size_ || target + 4 > img.image_size_)
                    return fail("unterminated import lookup/IAT");
                const uint32_t entry = u32(uint32_t(slot));
                if (!entry) break;
                Import imp;
                imp.dll = dll;
                imp.iat_va = img.image_base_ + uint32_t(target);
                if (entry & 0x80000000) imp.ordinal = uint16_t(entry & 0xFFFF);
                else {
                    if (!range(entry, 3) || !str(entry + 2, imp.name) || imp.name.empty())
                        return fail("invalid import-by-name record");
                    imp.ordinal = u16(entry);  // PE hint, retained for old shim ABI
                }
                img.imports_.push_back(std::move(imp));
            }
            d += 20;
        }
    }

    // Exports (directory 0). Exported data is retained, but only code is seeded.
    if (!dirs.empty() && dirs[0].rva) {
        const uint32_t d = dirs[0].rva;
        if (dirs[0].size < 40 || !range(d, 40)) return fail("truncated export directory");
        const uint32_t ordinal_base = u32(d + 16), count = u32(d + 20), names = u32(d + 24);
        const uint32_t eat = u32(d + 28), ent = u32(d + 32), eot = u32(d + 36);
        if (uint64_t(ordinal_base) + count > 0x10000 || !range(eat, uint64_t(count) * 4) ||
            !range(ent, uint64_t(names) * 4) || !range(eot, uint64_t(names) * 2))
            return fail("invalid export tables/ordinal range");
        std::vector<std::vector<std::string>> by_index(count);
        for (uint32_t i = 0; i < names; ++i) {
            const uint16_t index = u16(eot + i * 2);
            std::string name;
            if (index >= count || !str(u32(ent + i * 4), name) || name.empty())
                return fail("invalid export name/ordinal");
            by_index[index].push_back(std::move(name));
        }
        for (uint32_t i = 0; i < count; ++i) {
            const uint32_t rva = u32(eat + i * 4);
            if (!rva) continue;  // sparse EAT slot
            if (!range(rva, 1)) return fail("export target outside image");
            if (rva >= d && uint64_t(rva) < uint64_t(d) + dirs[0].size)
                return fail("forwarded exports are unsupported (refusing a string as a code address)");
            const uint16_t ordinal = uint16_t(ordinal_base + i);
            if (by_index[i].empty()) img.exports_.push_back({"", ordinal, img.image_base_ + rva});
            else for (const std::string& name : by_index[i])
                img.exports_.push_back({name, ordinal, img.image_base_ + rva});
        }
    }

    // Base relocations (directory 5). Save HIGHLOW locations for discovery/rebase.
    if (dirs.size() > 5 && dirs[5].rva) {
        img.relocation_directory_ = true;
        uint32_t off = dirs[5].rva;
        const uint64_t end = uint64_t(off) + dirs[5].size;
        while (off < end) {
            if (uint64_t(off) + 8 > end) return fail("truncated relocation block");
            const uint32_t page = u32(off), block = u32(off + 4);
            if (block < 8 || block % 2 || uint64_t(off) + block > end) return fail("invalid relocation block size");
            for (uint32_t e = 8; e < block; e += 2) {
                const uint16_t v = u16(off + e), type = v >> 12;
                if (!type) continue;  // ABSOLUTE padding
                const uint64_t rva = uint64_t(page) + (v & 0xFFF);
                if (rva + 4 > img.image_size_) return fail("relocation target outside image");
                if (type == 3) img.relocs_.push_back(img.image_base_ + uint32_t(rva));
                else img.unsupported_relocation_ = true;
            }
            off += block;
        }
        std::sort(img.relocs_.begin(), img.relocs_.end());
        if (std::adjacent_find(img.relocs_.begin(), img.relocs_.end()) != img.relocs_.end())
            return fail("duplicate HIGHLOW relocation target");
        img.reloc_set_.insert(img.relocs_.begin(), img.relocs_.end());
    }

    // TLS (directory 9). Fields are absolute VAs in PE32.
    if (dirs.size() > 9 && dirs[9].rva) {
        const uint32_t d = dirs[9].rva;
        if (dirs[9].size < 24 || !range(d, 24)) return fail("truncated TLS directory");
        TlsInfo t;
        t.raw_start = u32(d); t.raw_end = u32(d + 4); t.index_addr = u32(d + 8);
        t.callbacks = u32(d + 12); t.zero_fill = u32(d + 16);
        if (t.raw_end < t.raw_start || (t.raw_end > t.raw_start &&
            !img.in_image(t.raw_start, t.raw_end - t.raw_start)) ||
            (t.index_addr && !img.in_image(t.index_addr, 4))) return fail("invalid TLS template/index");
        if (t.callbacks) {
            uint32_t p = t.callbacks;
            for (;;) {
                if (!img.in_image(p, 4)) return fail("unterminated TLS callback array");
                const uint32_t fn = img.read32(p);
                if (!fn) break;
                if (!img.is_code(fn)) return fail("TLS callback outside executable section");
                p += 4;
            }
        }
        img.tls_ = t;
    }
    for (size_t i = 0; i < img.imports_.size(); ++i) img.import_index_[img.imports_[i].iat_va] = i;
    img.sha256_ = sha256_hex(file.data(), file.size());
    return img;
}

bool PeImage::rebase(uint32_t base, std::string& error) {
    if (base == image_base_) return true;
    if (!base || (base & 0xFFFF) || uint64_t(base) + image_size_ > (1ull << 32)) {
        error = "image base must be a nonzero 64 KiB-aligned PE32 address";
        return false;
    }
    if (!relocation_directory_ || relocs_.empty() || unsupported_relocation_) {
        error = "cannot rebase image without a complete supported HIGHLOW relocation table";
        return false;
    }
    const uint32_t delta = base - image_base_;
    for (uint32_t a : relocs_) {
        const uint32_t rva = a - image_base_;
        uint32_t v = read32(a) + delta;
        std::memcpy(mapped_.data() + rva, &v, 4);
    }
    // Mirror the loaded ImageBase in the optional header too.
    uint32_t pe = 0;
    std::memcpy(&pe, mapped_.data() + 0x3C, 4);
    std::memcpy(mapped_.data() + size_t(pe) + 24 + 28, &base, 4);
    if (entry_point_) entry_point_ += delta;
    for (Section& s : sections_) s.va += delta;
    import_index_.clear();
    for (size_t i = 0; i < imports_.size(); ++i) {
        imports_[i].iat_va += delta;
        import_index_[imports_[i].iat_va] = i;
    }
    for (Export& e : exports_) e.addr += delta;
    reloc_set_.clear();
    for (uint32_t& a : relocs_) { a += delta; reloc_set_.insert(a); }
    if (tls_) {
        if (tls_->raw_start) tls_->raw_start += delta;
        if (tls_->raw_end) tls_->raw_end += delta;
        if (tls_->index_addr) tls_->index_addr += delta;
        if (tls_->callbacks) tls_->callbacks += delta;
    }
    image_base_ = base;
    return true;
}

PeImage PeImage::from_code(uint32_t image_base, uint32_t code_va, const std::vector<uint8_t>& code) {
    PeImage img;
    img.image_base_ = image_base;
    img.image_size_ = code_va - image_base + uint32_t(code.size());
    img.entry_point_ = code_va;
    img.mapped_.assign(img.image_size_, 0);
    std::memcpy(img.mapped_.data() + (code_va - image_base), code.data(), code.size());
    Section s;
    s.name = ".text";
    s.va = code_va;
    s.vsize = s.raw_size = uint32_t(code.size());
    s.characteristics = 0x60000020;  // code, execute, read
    img.sections_.push_back(s);
    return img;
}

const Section* PeImage::section_at(uint32_t addr) const {
    for (const Section& s : sections_)
        if (s.contains(addr)) return &s;
    return nullptr;
}

uint32_t PeImage::read32(uint32_t addr) const {
    uint32_t v = 0;
    if (in_image(addr, 4)) std::memcpy(&v, ptr(addr), 4);
    return v;
}

uint32_t PeImage::bytes_left(uint32_t addr) const {
    const Section* s = section_at(addr);
    return s ? s->va + s->vsize - addr : 0;
}

const Import* PeImage::import_at(uint32_t iat_va) const {
    auto it = import_index_.find(iat_va);
    return it == import_index_.end() ? nullptr : &imports_[it->second];
}

}  // namespace recomp
