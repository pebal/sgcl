//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The object files of stacktrace (object_file.h). The layouts by their
// published descriptions, read field by field at their offsets: Mach-O's
// mach_header_64 (32 bytes), load_command, segment_command_64 (72) and
// section_64 (80), symtab_command, uuid_command, nlist_64 (16),
// relocation_info (8), fat_header and fat_arch (big-endian; 20 bytes, 32
// for fat_arch_64); ELF's Elf64_Ehdr (64), Elf64_Shdr (64), Elf64_Sym
// (24), Elf64_Rela (24), Elf64_Chdr (24) and the note format.
#include <src/core/stacktrace/dwarf.h>
#include <src/core/stacktrace/object_file.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::detail::object {
    namespace {
        uint64_t le(const uint8_t* p, unsigned n) noexcept {
            uint64_t v = 0;
            for (unsigned i = 0; i < n; ++i) {
                v |= uint64_t(p[i]) << (8 * i);
            }
            return v;
        }

        uint64_t be(const uint8_t* p, unsigned n) noexcept {
            uint64_t v = 0;
            for (unsigned i = 0; i < n; ++i) {
                v = (v << 8) | p[i];
            }
            return v;
        }

        // [offset, offset + size) inside the file
        bool inside(const Bytes& b, uint64_t offset, uint64_t size) noexcept {
            return offset <= b.size && size <= b.size - offset;
        }

        // A name of a fixed field: up to its NUL, at most `max` bytes
        std::string_view fixed_name(const uint8_t* p, size_t max) noexcept {
            size_t n = 0;
            while (n < max && p[n]) {
                ++n;
            }
            return std::string_view(reinterpret_cast<const char*>(p), n);
        }

        // A string of a string table: empty when it does not end inside it
        std::string_view table_string(const Bytes& b, uint64_t table, uint64_t table_size, uint64_t index) noexcept {
            if (index >= table_size || !inside(b, table, table_size)) {
                return {};
            }
            const auto* start = reinterpret_cast<const char*>(b.data + table + index);
            const size_t room = size_t(table_size - index);
            const void* nul = std::memchr(start, 0, room);
            return nul ? std::string_view(start, size_t(static_cast<const char*>(nul) - start)) : std::string_view();
        }

        constexpr uint32_t MhMagic64 = 0xfeedfacf;
        constexpr uint32_t FatMagic = 0xcafebabe;
        constexpr uint32_t FatMagic64 = 0xcafebabf;
        constexpr uint32_t LcSegment64 = 0x19;
        constexpr uint32_t LcSymtab = 0x2;
        constexpr uint32_t LcUuid = 0x1b;
        constexpr uint8_t NStab = 0xe0;
        constexpr uint8_t NSo = 0x64;
        constexpr uint8_t NOso = 0x66;
        constexpr uint8_t NFun = 0x24;
        constexpr uint32_t MaxFatArchs = 64;

        void read_macho(File& f) {
            const Bytes& b = f.bytes;
            if (b.size < 32) {
                return;
            }
            f.cpu = uint32_t(le(b.data + 4, 4));
            f.file_type = uint32_t(le(b.data + 12, 4));
            const uint64_t ncmds = le(b.data + 16, 4);
            const uint64_t sizeofcmds = le(b.data + 20, 4);
            if (!inside(b, 32, sizeofcmds) || ncmds > sizeofcmds / 8) {   // every command takes 8 bytes at least
                return;
            }
            uint64_t at = 32;
            const uint64_t end = 32 + sizeofcmds;
            uint64_t symoff = 0, nsyms = 0, stroff = 0, strsize = 0;
            uint32_t ordinal = 0;
            for (uint64_t i = 0; i < ncmds; ++i) {
                if (end - at < 8) {
                    return;
                }
                const auto cmd = uint32_t(le(b.data + at, 4));
                const uint64_t size = le(b.data + at + 4, 4);
                if (size < 8 || size > end - at) {
                    return;
                }
                const uint8_t* c = b.data + at;
                if (cmd == LcSegment64 && size >= 72) {
                    const std::string_view segment = fixed_name(c + 8, 16);
                    const uint64_t vmaddr = le(c + 24, 8);
                    const uint64_t nsects = le(c + 64, 4);
                    if (segment == "__TEXT") {
                        f.text_address = vmaddr;
                    }
                    if (nsects > (size - 72) / 80) {
                        return;
                    }
                    for (uint64_t k = 0; k < nsects; ++k) {
                        const uint8_t* s = c + 72 + 80 * k;
                        SectionInfo info;
                        info.name = fixed_name(s, 16);
                        info.segment = fixed_name(s + 16, 16);
                        info.address = le(s + 32, 8);
                        info.size = le(s + 40, 8);
                        info.offset = le(s + 48, 4);
                        info.relocation_offset = le(s + 56, 4);
                        info.relocation_count = le(s + 60, 4);
                        info.index = ++ordinal;
                        const uint32_t type = uint32_t(le(s + 64, 4)) & 0xff;
                        const bool zerofill = type == 0x1 || type == 0xc || type == 0x12;   // S_ZEROFILL, S_GB_ZEROFILL, S_THREAD_LOCAL_ZEROFILL: no bytes in the file
                        if (!zerofill && !inside(b, info.offset, info.size)) {
                            continue;   // not inside the file: not taken
                        }
                        if (zerofill) {
                            info.offset = 0;   // no bytes in the file: none taken
                            info.size = 0;
                        }
                        if (!inside(b, info.relocation_offset, info.relocation_count * 8) || info.relocation_count > b.size / 8) {
                            info.relocation_count = 0;
                        }
                        f.sections.push_back(info);
                    }
                } else if (cmd == LcSymtab && size >= 24) {
                    symoff = le(c + 8, 4);
                    nsyms = le(c + 12, 4);
                    stroff = le(c + 16, 4);
                    strsize = le(c + 20, 4);
                } else if (cmd == LcUuid && size >= 24) {
                    f.has_uuid = true;
                    std::memcpy(f.uuid, c + 8, 16);
                }
                at += size;
            }
            if (nsyms && inside(b, symoff, nsyms * 16) && nsyms <= b.size / 16 && inside(b, stroff, strsize)) {
                f.symbols.reserve(size_t(nsyms));
                // the debug map: N_OSO opens an object, N_FUN pairs (name and
                // address, then the size under an empty name) name its functions
                int32_t object = -1;
                bool open = false;
                for (uint64_t k = 0; k < nsyms; ++k) {
                    const uint8_t* n = b.data + symoff + 16 * k;
                    Symbol sym;
                    sym.name = table_string(b, stroff, strsize, le(n, 4));
                    sym.type = n[4];
                    sym.section = n[5];
                    sym.value = le(n + 8, 8);
                    if (sym.type & NStab) {
                        if (sym.type == NOso) {
                            f.map.objects.push_back(sym.name);
                            object = int32_t(f.map.objects.size() - 1);
                            open = false;
                        } else if (sym.type == NSo && sym.name.empty()) {
                            object = -1;   // the end of a source's entries
                        } else if (sym.type == NFun && object >= 0) {
                            if (!sym.name.empty()) {
                                f.map.functions.push_back({sym.value, 0, sym.name, uint32_t(object)});
                                open = true;
                            } else if (open) {
                                f.map.functions.back().size = sym.value;
                                open = false;
                            }
                        }
                    }
                    f.symbols.push_back(sym);
                }
                std::sort(f.map.functions.begin(), f.map.functions.end(), [](const MapFunction& a, const MapFunction& c) { return a.address < c.address; });
            }
            f.kind = Kind::macho;
        }

        constexpr uint16_t ElfRel = 1;
        constexpr uint32_t ShtSymtab = 2;
        constexpr uint32_t ShtRela = 4;
        constexpr uint32_t ShtNote = 7;
        constexpr uint32_t ShtNobits = 8;
        constexpr uint64_t ShfCompressed = 0x800;

        void read_elf(File& f) {
            const Bytes& b = f.bytes;
            if (b.size < 64 || b.data[4] != 2 || b.data[5] != 1) {   // ELFCLASS64, ELFDATA2LSB
                return;
            }
            f.file_type = uint32_t(le(b.data + 16, 2));
            f.cpu = uint32_t(le(b.data + 18, 2));
            const uint64_t shoff = le(b.data + 40, 8);
            const uint64_t shentsize = le(b.data + 58, 2);
            uint64_t shnum = le(b.data + 60, 2);
            uint64_t shstrndx = le(b.data + 62, 2);
            if (shentsize < 64 || !inside(b, shoff, shentsize)) {
                return;
            }
            if (shnum == 0) {   // the count past 0xff00 is section 0's sh_size
                shnum = le(b.data + shoff + 32, 8);
            }
            if (shstrndx == 0xffff) {   // SHN_XINDEX: in section 0's sh_link
                shstrndx = le(b.data + shoff + 40, 4);
            }
            if (shnum > b.size / shentsize || !inside(b, shoff, shnum * shentsize) || shstrndx >= shnum) {
                return;
            }
            const auto header = [&](uint64_t i) { return b.data + shoff + i * shentsize; };
            const uint64_t names = le(header(shstrndx) + 24, 8);
            const uint64_t names_size = le(header(shstrndx) + 32, 8);
            uint64_t symtab = 0;
            for (uint64_t i = 0; i < shnum; ++i) {
                const uint8_t* h = header(i);
                SectionInfo info;
                info.name = table_string(b, names, names_size, le(h, 4));
                const auto type = uint32_t(le(h + 4, 4));
                const uint64_t flags = le(h + 8, 8);
                info.address = le(h + 16, 8);
                info.offset = le(h + 24, 8);
                info.size = type == ShtNobits ? 0 : le(h + 32, 8);
                info.compressed = (flags & ShfCompressed) != 0;
                info.index = uint32_t(i);
                if (!inside(b, info.offset, info.size)) {
                    info.offset = 0;   // not inside the file: no bytes taken
                    info.size = 0;
                }
                if (type == ShtSymtab) {
                    symtab = i;
                }
                if (type == ShtNote && info.name == ".note.gnu.build-id" && info.size >= 16) {
                    const uint8_t* n = b.data + info.offset;
                    const uint64_t namesz = le(n, 4);
                    const uint64_t descsz = le(n + 4, 4);
                    const uint64_t desc = 12 + ((namesz + 3) & ~uint64_t(3));
                    if (le(n + 8, 4) == 3 && namesz <= info.size && desc <= info.size && descsz <= info.size - desc) {   // NT_GNU_BUILD_ID
                        f.build_id = std::string_view(reinterpret_cast<const char*>(n + desc), size_t(descsz));
                    }
                }
                if (info.name == ".gnu_debuglink" && info.size) {
                    f.debuglink = fixed_name(b.data + info.offset, size_t(info.size));
                }
                if (type == ShtRela) {
                    // the relocations of the section sh_info names: kept on that section
                    info.relocation_offset = le(h + 44, 4);   // sh_info
                    info.relocation_count = info.size / 24;
                    info.segment = "rela";
                }
                f.sections.push_back(info);
            }
            if (symtab) {
                const uint8_t* h = header(symtab);
                const uint64_t offset = le(h + 24, 8);
                const uint64_t size = le(h + 32, 8);
                const uint64_t link = le(h + 40, 4);
                if (inside(b, offset, size) && link < shnum) {
                    const uint64_t strs = le(header(link) + 24, 8);
                    const uint64_t strs_size = le(header(link) + 32, 8);
                    for (uint64_t k = 0; k < size / 24; ++k) {
                        const uint8_t* s = b.data + offset + 24 * k;
                        Symbol sym;
                        sym.name = table_string(b, strs, strs_size, le(s, 4));
                        sym.type = s[4];
                        sym.section = uint16_t(le(s + 6, 2));
                        sym.value = le(s + 8, 8);
                        f.symbols.push_back(sym);
                    }
                }
            }
            f.kind = Kind::elf;
        }

        // The DWARF section names: Mach-O's (sectname, 16 bytes at most) and ELF's
        struct Name {
            dwarf::Section dwarf::Sections::*member;
            const char* macho;
            const char* elf;
        };

        constexpr Name Names[] = {
            {&dwarf::Sections::info, "__debug_info", ".debug_info"},
            {&dwarf::Sections::abbrev, "__debug_abbrev", ".debug_abbrev"},
            {&dwarf::Sections::line, "__debug_line", ".debug_line"},
            {&dwarf::Sections::line_str, "__debug_line_str", ".debug_line_str"},
            {&dwarf::Sections::str, "__debug_str", ".debug_str"},
            {&dwarf::Sections::str_offsets, "__debug_str_offs", ".debug_str_offsets"},
            {&dwarf::Sections::addr, "__debug_addr", ".debug_addr"},
            {&dwarf::Sections::ranges, "__debug_ranges", ".debug_ranges"},
            {&dwarf::Sections::rnglists, "__debug_rnglists", ".debug_rnglists"},
        };

        // The relocations of a Mach-O object's section: the extern
        // UNSIGNED ones (the symbol's address plus the addend in place) and
        // the SUBTRACTOR + UNSIGNED pairs (the one less the other plus the
        // addend); a non-extern relocation leaves the address in place as it
        // is (the section's address in the object)
        void macho_relocations(const File& f, const SectionInfo& s, std::vector<dwarf::Relocation>& out) {
            const Bytes& b = f.bytes;
            const bool arm = f.cpu == CpuArm64;
            const uint32_t subtractor = arm ? 1 : 5;
            uint64_t pending = 0;
            bool has_pending = false;
            for (uint64_t k = 0; k < s.relocation_count; ++k) {
                const uint8_t* r = b.data + s.relocation_offset + 8 * k;
                const auto address = uint32_t(le(r, 4));
                const auto info = uint32_t(le(r + 4, 4));
                if (address & 0x80000000u) {   // a scattered relocation: not in 64-bit objects
                    continue;
                }
                const uint32_t symbol = info & 0xffffff;
                const unsigned length = 1u << ((info >> 25) & 3);
                const bool is_extern = (info >> 27) & 1;
                const uint32_t type = info >> 28;
                if (!is_extern || symbol >= f.symbols.size() || (length != 4 && length != 8) || !inside(Bytes{b.data + s.offset, size_t(s.size)}, address, length)) {
                    has_pending = false;
                    continue;
                }
                const uint64_t value = f.symbols[symbol].value;
                if (type == subtractor) {
                    pending = value;
                    has_pending = true;
                    continue;
                }
                if (type != 0) {   // not UNSIGNED: no address of the DWARF's
                    has_pending = false;
                    continue;
                }
                uint64_t addend = le(b.data + s.offset + address, length);
                if (length == 4) {
                    addend = uint64_t(int64_t(int32_t(uint32_t(addend))));
                }
                uint64_t result = value + addend - (has_pending ? pending : 0);
                if (length == 4) {
                    result &= 0xffffffffu;
                }
                out.push_back({address, result});
                has_pending = false;
            }
        }

        // The relocations of an ELF relocatable object's section: its .rela
        // section's entries of the absolute types (the symbol's value plus
        // the addend; a section symbol's value is its section's address, 0)
        void elf_relocations(const File& f, const SectionInfo& rela, std::vector<dwarf::Relocation>& out) {
            const Bytes& b = f.bytes;
            for (uint64_t k = 0; k < rela.relocation_count; ++k) {
                const uint8_t* r = b.data + rela.offset + 24 * k;
                const uint64_t offset = le(r, 8);
                const uint64_t info = le(r + 8, 8);
                const auto addend = int64_t(le(r + 16, 8));
                const auto symbol = uint32_t(info >> 32);
                const auto type = uint32_t(info);
                const bool abs64 = (f.cpu == 62 && type == 1) || (f.cpu == 183 && type == 257);   // R_X86_64_64, R_AARCH64_ABS64
                const bool abs32 = (f.cpu == 62 && (type == 10 || type == 11)) || (f.cpu == 183 && type == 258);   // R_X86_64_32(S), R_AARCH64_ABS32
                if ((!abs64 && !abs32) || symbol >= f.symbols.size()) {
                    continue;
                }
                uint64_t value = f.symbols[symbol].value + uint64_t(addend);
                if (abs32) {
                    value &= 0xffffffffu;
                }
                out.push_back({offset, value});
            }
        }
    }

    uint32_t host_cpu() noexcept {
#if defined(__aarch64__) || defined(_M_ARM64)
        return CpuArm64;
#else
        return CpuX86_64;
#endif
    }

    namespace {
        // A thin file: Mach-O or ELF, never a fat one (a slice of a fat
        // file naming the fat file again is not followed: no recursion that
        // the data chooses)
        File read_thin(Bytes bytes) {
            File f;
            if (bytes.size < 8) {
                return f;
            }
            f.bytes = bytes;
            if (uint32_t(le(bytes.data, 4)) == MhMagic64) {
                read_macho(f);
            } else if (bytes.data[0] == 0x7f && bytes.data[1] == 'E' && bytes.data[2] == 'L' && bytes.data[3] == 'F') {
                read_elf(f);
            }
            if (f.kind == Kind::none) {
                f = File();
            }
            return f;
        }
    }

    File read_file(Bytes bytes, uint32_t cpu) {
        if (bytes.size < 8) {
            return File();
        }
        const auto magic_be = uint32_t(be(bytes.data, 4));
        if (magic_be != FatMagic && magic_be != FatMagic64) {
            return read_thin(bytes);
        }
        const bool wide = magic_be == FatMagic64;
        const uint64_t count = be(bytes.data + 4, 4);
        const uint64_t entry = wide ? 32 : 20;
        if (count > MaxFatArchs || !inside(bytes, 8, count * entry)) {
            return File();
        }
        for (uint64_t i = 0; i < count; ++i) {
            const uint8_t* a = bytes.data + 8 + i * entry;
            const auto arch = uint32_t(be(a, 4));
            const uint64_t offset = wide ? be(a + 8, 8) : be(a + 8, 4);
            const uint64_t size = wide ? be(a + 16, 8) : be(a + 12, 4);
            if (arch == cpu && inside(bytes, offset, size)) {
                return read_thin(Bytes{bytes.data + offset, size_t(size)});
            }
        }
        return File();
    }

    bool dwarf_sections(const File& f, dwarf::Sections& out, std::vector<dwarf::Relocation>& relocations,
                        std::vector<OwnedSection>& owned, Inflate inflate, uint64_t inflate_limit) {
        out = dwarf::Sections();
        bool any = false;
        uint64_t inflated = 0;
        // the relocations first, all of them, so that the sections can point
        // into the vector once it no longer grows
        struct Run {
            dwarf::Section dwarf::Sections::*member;
            size_t first;
            size_t count;
        };
        std::vector<Run> runs;
        // the byte ranges of the relocation tables taken: a table whose
        // bytes overlap one taken is not taken again (a crafted file naming
        // one table from many sections would multiply its entries)
        std::vector<std::pair<uint64_t, uint64_t>> taken;
        const auto take = [&](uint64_t begin, uint64_t size) {
            const uint64_t end = begin + size;
            for (const auto& [b, e] : taken) {
                if (begin < e && b < end) {
                    return false;
                }
            }
            taken.emplace_back(begin, end);
            return true;
        };
        const bool relocatable = (f.kind == Kind::macho && f.file_type == 1) || (f.kind == Kind::elf && f.file_type == ElfRel);
        for (const Name& n : Names) {
            const SectionInfo* found = nullptr;
            for (const SectionInfo& s : f.sections) {
                if (f.kind == Kind::macho ? (s.segment == "__DWARF" && s.name == n.macho) : (s.segment != "rela" && s.name == n.elf)) {
                    found = &s;
                    break;
                }
            }
            if (!found || !found->size) {
                continue;
            }
            dwarf::Section section;
            section.data = f.bytes.data + found->offset;
            section.size = size_t(found->size);
            if (found->compressed) {
                // Elf64_Chdr: ch_type, ch_reserved, ch_size, ch_addralign; the data after it
                if (found->size < 24 || !inflate.call) {
                    continue;
                }
                const uint8_t* h = f.bytes.data + found->offset;
                const auto kind = int(le(h, 4));
                const uint64_t size = le(h + 8, 8);
                if (size > inflate_limit - inflated) {   // past what the file may decompress to in all: not read
                    continue;
                }
                OwnedSection o;
                if (!inflate.call(kind, Bytes{h + 24, size_t(found->size - 24)}, size, o) || o.size != size) {
                    continue;
                }
                inflated += size;
                section.data = o.data;
                section.size = o.size;
                owned.push_back(std::move(o));
            }
            out.*(n.member) = section;
            any = true;
            if (relocatable) {
                const size_t first = relocations.size();
                if (f.kind == Kind::macho) {
                    if (take(found->relocation_offset, found->relocation_count * 8)) {
                        macho_relocations(f, *found, relocations);
                    }
                } else {
                    for (const SectionInfo& r : f.sections) {
                        if (r.segment == "rela" && r.relocation_offset == found->index && take(r.offset, r.size)) {
                            elf_relocations(f, r, relocations);
                            break;   // one table per section
                        }
                    }
                }
                std::sort(relocations.begin() + ptrdiff_t(first), relocations.end(), [](const dwarf::Relocation& a, const dwarf::Relocation& b) { return a.offset < b.offset; });
                runs.push_back({n.member, first, relocations.size() - first});
            }
        }
        for (const Run& r : runs) {
            (out.*(r.member)).relocations = relocations.data() + r.first;
            (out.*(r.member)).relocation_count = r.count;
        }
        return any;
    }

    const Symbol* find_symbol(const File& f, std::string_view name) {
        for (const Symbol& s : f.symbols) {
            const bool stab = f.kind == Kind::macho && (s.type & NStab) != 0;
            if (s.name == name && !stab && s.section != 0) {   // defined, not a debugger's entry
                return &s;
            }
        }
        return nullptr;
    }
}
