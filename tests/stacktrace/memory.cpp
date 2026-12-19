//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// stacktrace's readers (src/core/stacktrace/): the memory of every structure
// that grows with the input, per unit of input (EXPECT_MEMORY_LINEAR): the
// sections, symbols and relocations of an object file; the units, their
// abbreviations, names and ranges; the line tables, their files and
// directories; the index a stacktrace builds of a file (stacktrace_index::
// probe). The inputs are built here, byte by byte, as ELF64 and DWARF 4/5
// define them (DWARF 5 7.5, 6.2.4); among them the shapes a review found
// growing past linear: one relocation table named by many sections, one
// range list named by many units, one line program named by many units, a
// file's compressed sections each at the 64 MB cap, entry formats of no
// bytes with a count of a million.
#include <tests/types.h>
#include <tests/common/memory_meter.h>
#include <src/core/stacktrace/dwarf.h>
#include <src/core/stacktrace/index.h>
#include <src/core/stacktrace/object_file.h>
#include <tests/source_root.h>

#include <algorithm>
#include <cstdint>
#include <ctime>
#include <fstream>
#include <iterator>
#include <string>
#include <unordered_set>
#include <vector>

namespace dw = sgcl::detail::dwarf;
namespace obj = sgcl::detail::object;
namespace sx = sgcl::detail::stacktrace_index;
using memory_linearity::Options;

namespace {
    // Little-endian bytes, LEB128 and C strings appended
    struct Out {
        std::vector<uint8_t> b;

        Out& le(uint64_t v, int n) {
            for (int i = 0; i < n; ++i) {
                b.push_back(uint8_t(v >> (8 * i)));
            }
            return *this;
        }

        Out& uleb(uint64_t v) {
            do {
                const auto byte = uint8_t(v & 0x7f);
                v >>= 7;
                b.push_back(v ? uint8_t(byte | 0x80) : byte);
            } while (v);
            return *this;
        }

        Out& str(std::string_view s) {
            b.insert(b.end(), s.begin(), s.end());
            b.push_back(0);
            return *this;
        }

        Out& add(const std::vector<uint8_t>& v) {
            b.insert(b.end(), v.begin(), v.end());
            return *this;
        }

        void set(size_t at, uint64_t v, int n) {
            for (int i = 0; i < n; ++i) {
                b[at + size_t(i)] = uint8_t(v >> (8 * i));
            }
        }
    };

    // A section of an ELF64 file built below: its bytes, or the bytes of an
    // earlier section (same_as: its place in the list) taken again
    struct ElfSection {
        std::string name;
        uint32_t type = 1;   // SHT_PROGBITS
        uint64_t flags = 0;
        uint32_t link = 0;
        uint32_t info = 0;
        std::vector<uint8_t> data;
        int same_as = -1;
    };

    constexpr uint32_t ShtSymtab = 2;
    constexpr uint32_t ShtStrtab = 3;
    constexpr uint32_t ShtRela = 4;
    constexpr uint64_t ShfCompressed = 0x800;

    // An ELF64 little-endian file for aarch64 (EM_AARCH64): the header, the
    // sections' bytes, .shstrtab, the section headers; the list's section i
    // is the file's section i + 1 (0 is the null section)
    std::vector<uint8_t> elf(uint16_t type, const std::vector<ElfSection>& sections) {
        Out o;
        o.b.resize(64);
        std::vector<uint64_t> offset(sections.size()), size(sections.size()), name(sections.size());
        Out names;
        names.b.push_back(0);
        for (size_t i = 0; i < sections.size(); ++i) {
            name[i] = names.b.size();
            names.str(sections[i].name);
            if (sections[i].same_as >= 0) {
                offset[i] = offset[size_t(sections[i].same_as)];
                size[i] = size[size_t(sections[i].same_as)];
                continue;
            }
            o.b.resize((o.b.size() + 7) & ~size_t(7));
            offset[i] = o.b.size();
            size[i] = sections[i].data.size();
            o.add(sections[i].data);
        }
        const uint64_t shstrtab_name = names.b.size();
        names.str(".shstrtab");
        const uint64_t shstrtab = o.b.size();
        o.add(names.b);
        o.b.resize((o.b.size() + 7) & ~size_t(7));
        const uint64_t shoff = o.b.size();
        const auto header = [&](uint64_t nm, uint32_t ty, uint64_t fl, uint64_t off, uint64_t sz, uint32_t link, uint32_t info) {
            o.le(nm, 4).le(ty, 4).le(fl, 8).le(0, 8).le(off, 8).le(sz, 8).le(link, 4).le(info, 4).le(1, 8).le(0, 8);
        };
        header(0, 0, 0, 0, 0, 0, 0);
        for (size_t i = 0; i < sections.size(); ++i) {
            const ElfSection& s = sections[i];
            header(name[i], s.type, s.flags, offset[i], size[i], s.link, s.info);
        }
        header(shstrtab_name, ShtStrtab, 0, shstrtab, names.b.size(), 0, 0);
        const uint8_t ident[16] = {0x7f, 'E', 'L', 'F', 2, 1, 1};
        std::copy(ident, ident + 16, o.b.begin());
        o.set(16, type, 2);
        o.set(18, 183, 2);   // EM_AARCH64
        o.set(20, 1, 4);
        o.set(40, shoff, 8);
        o.set(52, 64, 2);
        o.set(58, 64, 2);
        o.set(60, sections.size() + 2, 2);
        o.set(62, sections.size() + 1, 2);
        return o.b;
    }

    constexpr uint16_t EtRel = 1;
    constexpr uint16_t EtExec = 2;

    // A DWARF 4 unit of 32-bit DWARF and 8-byte addresses: its header, then
    // its first entry's bytes
    void unit4(Out& info, const std::vector<uint8_t>& entry) {
        info.le(2 + 4 + 1 + entry.size(), 4).le(4, 2).le(0, 4).le(8, 1).add(entry);
    }

    // A line program's header fields after the version (DWARF 4: min
    // length, max ops, is_stmt, line_base -5, line_range 14, opcode_base 13
    // and the standard opcodes' lengths)
    void line_fields(Out& p) {
        p.le(1, 1).le(1, 1).le(1, 1).le(uint8_t(int8_t(-5)), 1).le(14, 1).le(13, 1);
        p.add({0, 1, 1, 1, 1, 0, 0, 0, 1, 0, 0, 1});
    }

    // The rows of a sequence at `address`: n special opcodes (address + 1,
    // line + 0), the end
    void rows(Out& p, uint64_t address, size_t n) {
        p.add({0, 9, 2}).le(address, 8);
        for (size_t i = 0; i < n; ++i) {
            p.b.push_back(uint8_t(13 + 5 + 14 * 1));
        }
        p.add({0, 1, 1});
    }

    // A DWARF 4 line program: one file, n rows at `address`
    std::vector<uint8_t> program4(size_t n, uint64_t address = 0x1000) {
        Out p;
        p.le(0, 4).le(4, 2);
        const size_t header_length_at = p.b.size();
        p.le(0, 4);
        line_fields(p);
        p.b.push_back(0);   // no directories
        p.str("a.c").add({0, 0, 0}).b.push_back(0);
        p.set(header_length_at, p.b.size() - header_length_at - 4, 4);
        rows(p, address, n);
        p.set(0, p.b.size() - 4, 4);
        return p.b;
    }

    // A DWARF 5 line program's header: the directory entry formats and
    // `directories` entries, the file entry formats and `files` entries
    // (each format a (content, form) pair, each entry its bytes), no rows:
    // `tail` opcodes of no operands (DW_LNS_negate_stmt) and the end
    std::vector<uint8_t> program5(const std::vector<std::pair<uint64_t, uint64_t>>& directory_formats, uint64_t directories,
                                  const std::vector<uint8_t>& directory_entry, const std::vector<std::pair<uint64_t, uint64_t>>& file_formats,
                                  uint64_t files, const std::vector<uint8_t>& file_entry, size_t entries_written, size_t tail = 0) {
        Out p;
        p.le(0, 4).le(5, 2).le(8, 1).le(0, 1);
        const size_t header_length_at = p.b.size();
        p.le(0, 4);
        line_fields(p);
        p.le(directory_formats.size(), 1);
        for (const auto& [content, form] : directory_formats) {
            p.uleb(content).uleb(form);
        }
        p.uleb(directories);
        for (size_t i = 0; i < std::min<uint64_t>(directories, entries_written); ++i) {
            p.add(directory_entry);
        }
        p.le(file_formats.size(), 1);
        for (const auto& [content, form] : file_formats) {
            p.uleb(content).uleb(form);
        }
        p.uleb(files);
        for (size_t i = 0; i < std::min<uint64_t>(files, entries_written); ++i) {
            p.add(file_entry);
        }
        p.set(header_length_at, p.b.size() - header_length_at - 4, 4);
        p.b.resize(p.b.size() + tail, 6);
        p.add({0, 1, 1});   // an end_sequence
        p.set(0, p.b.size() - 4, 4);
        return p.b;
    }

    constexpr uint64_t AtName = 0x03;
    constexpr uint64_t AtStmtList = 0x10;
    constexpr uint64_t AtLowPc = 0x11;
    constexpr uint64_t AtHighPc = 0x12;
    constexpr uint64_t AtRanges = 0x55;
    constexpr uint64_t FormAddr = 0x01;
    constexpr uint64_t FormData4 = 0x06;
    constexpr uint64_t FormData1 = 0x0b;
    constexpr uint64_t FormString = 0x08;
    constexpr uint64_t FormUdata = 0x0f;
    constexpr uint64_t FormSecOffset = 0x17;
    constexpr uint64_t LnctPath = 1;
    constexpr uint64_t LnctDirectoryIndex = 2;

    // An abbreviation table of one code (1): a compile unit without
    // children, its (attribute, form) pairs
    std::vector<uint8_t> abbrev(const std::vector<std::pair<uint64_t, uint64_t>>& specs) {
        Out a;
        a.uleb(1).uleb(0x11).le(0, 1);
        for (const auto& [attribute, form] : specs) {
            a.uleb(attribute).uleb(form);
        }
        a.add({0, 0, 0});
        return a.b;
    }

    dw::Sections of(const std::vector<uint8_t>& info, const std::vector<uint8_t>& abbrevs) {
        dw::Sections s;
        s.info = {info.data(), info.size()};
        s.abbrev = {abbrevs.data(), abbrevs.size()};
        return s;
    }

    // The budget stacktrace gives read_units (stacktrace.cpp: 16 a byte)
    dw::Budget units_budget(const dw::Sections& s) {
        return dw::Budget{16 * (s.info.size + s.ranges.size + s.rnglists.size) + 4096};
    }
}

// An object file's sections and symbols: a section header (64 bytes) or a
// symbol (24 bytes and its name) of the input keeps one SectionInfo or
// Symbol, at most three at the peak (a doubling vector's copy), four
// allocated in all
TEST(StacktraceMemory, SectionsAndSymbols) {
    const auto gen = [](size_t n) {
        std::vector<ElfSection> s;
        Out symbols;
        Out strings;
        strings.b.push_back(0);
        for (size_t i = 0; i < n; ++i) {
            symbols.le(strings.b.size(), 4).le(0x12, 1).le(0, 1).le(1, 2).le(0x1000 + i, 8).le(4, 8);
            strings.str("f" + std::to_string(i));
            s.push_back({".text." + std::to_string(i), 1, 0, 0, 0, {0, 0, 0, 0}});
        }
        s.push_back({".symtab", ShtSymtab, 0, uint32_t(n + 2), 0, symbols.b});
        s.push_back({".strtab", ShtStrtab, 0, 0, 0, strings.b});
        return elf(EtExec, s);
    };
    const auto read = [](const std::vector<uint8_t>& bytes) {
        const obj::File f = obj::read_file({bytes.data(), bytes.size()}, obj::host_cpu());
        return f.sections.size() + f.symbols.size();
    };
    EXPECT_EQ(read(gen(10)), 10u + 4 + 10);   // and the null section, .symtab, .strtab, .shstrtab; 10 symbols
    constexpr double Unit = sizeof(obj::SectionInfo) + sizeof(obj::Symbol);
    EXPECT_MEMORY_LINEAR(gen, read, Options{.n = 2000, .peak_per_unit = 3 * Unit, .allocated_per_unit = 4 * Unit, .which = memory_linearity::memory::unmanaged});
}

// One relocation table named by many .rela sections, all for .debug_info
// (the review's C1: each was applied, entries x sections relocations): a
// table is taken once, by the first section that names it; a unit of input
// (a section header and an entry) keeps one SectionInfo and one Relocation
TEST(StacktraceMemory, Relocations) {
    const auto gen = [](size_t n) {
        Out table;
        for (size_t k = 0; k < n; ++k) {
            table.le(k, 8).le(257, 8).le(int64_t(k), 8);   // R_AARCH64_ABS64 of the null symbol
        }
        std::vector<ElfSection> s;
        s.push_back({".debug_info", 1, 0, 0, 0, std::vector<uint8_t>(16)});
        s.push_back({".symtab", ShtSymtab, 0, 3, 0, std::vector<uint8_t>(24)});
        s.push_back({".strtab", ShtStrtab, 0, 0, 0, {0}});
        s.push_back({".rela.debug_info", ShtRela, 0, 2, 1, table.b});
        for (size_t i = 1; i < n; ++i) {
            s.push_back({".rela.debug_info", ShtRela, 0, 2, 1, {}, 3});
        }
        return elf(EtRel, s);
    };
    const auto read = [](const std::vector<uint8_t>& bytes) {
        const obj::File f = obj::read_file({bytes.data(), bytes.size()}, obj::host_cpu());
        dw::Sections s;
        std::vector<dw::Relocation> relocations;
        std::vector<obj::OwnedSection> owned;
        obj::dwarf_sections(f, s, relocations, owned, {});
        return relocations.size();
    };
    EXPECT_EQ(read(gen(10)), 10u);
    constexpr double Unit = sizeof(obj::SectionInfo) + sizeof(dw::Relocation);
    EXPECT_MEMORY_LINEAR(gen, read, Options{.n = 100, .peak_per_unit = 3 * Unit, .allocated_per_unit = 4 * Unit, .which = memory_linearity::memory::unmanaged});
}

// Units, each with its name and its own range (low_pc, high_pc): a unit of
// input (a unit of 26 bytes) keeps one Unit and one Range
TEST(StacktraceMemory, Units) {
    const std::vector<uint8_t> abbrevs = abbrev({{AtName, FormString}, {AtLowPc, FormAddr}, {AtHighPc, FormData4}});
    const auto gen = [](size_t n) {
        Out info;
        for (size_t i = 0; i < n; ++i) {
            Out e;
            e.uleb(1).str("u").le(0x1000 + 16 * i, 8).le(16, 4);
            unit4(info, e.b);
        }
        return info.b;
    };
    const auto read = [&](const std::vector<uint8_t>& info) {
        const dw::Sections s = of(info, abbrevs);
        std::vector<dw::Unit> units;
        std::vector<dw::Range> ranges;
        dw::Budget budget = units_budget(s);
        dw::read_units(s, units, ranges, budget);
        return units.size() + ranges.size();
    };
    EXPECT_EQ(read(gen(10)), 20u);
    constexpr double Unit = sizeof(dw::Unit) + sizeof(dw::Range);
    EXPECT_MEMORY_LINEAR(gen, read, Options{.n = 2000, .peak_per_unit = 3 * Unit, .allocated_per_unit = 4 * Unit, .which = memory_linearity::memory::unmanaged});
}

// One abbreviation of n attributes (data1 each): its specifications are
// held while the entry is read, one Spec (24 bytes) for 3 bytes of input
TEST(StacktraceMemory, Abbreviations) {
    const auto gen = [](size_t n) {
        std::vector<std::pair<uint64_t, uint64_t>> specs;
        for (size_t i = 0; i < n; ++i) {
            specs.emplace_back(0x2000 + i % 64, FormData1);   // DW_AT_lo_user and on: attributes the reader skips
        }
        Out info;
        Out e;
        e.uleb(1);
        e.b.resize(e.b.size() + n);
        unit4(info, e.b);
        return std::pair(info.b, abbrev(specs));
    };
    const auto read = [](const std::pair<std::vector<uint8_t>, std::vector<uint8_t>>& in) {
        const dw::Sections s = of(in.first, in.second);
        std::vector<dw::Unit> units;
        std::vector<dw::Range> ranges;
        dw::Budget budget = units_budget(s);
        dw::read_units(s, units, ranges, budget);
        return units.size();
    };
    EXPECT_EQ(read(gen(10)), 1u);
    constexpr double Spec = 24;
    EXPECT_MEMORY_LINEAR(gen, read, Options{.n = 1000, .peak_per_unit = 3 * Spec, .allocated_per_unit = 4 * Spec, .which = memory_linearity::memory::unmanaged});
}

// One .debug_ranges list of n entries named by n units (the review's C2:
// read for each, units x entries ranges): read once, for the first unit; a
// unit of input (a unit of 16 bytes and an entry of 16) keeps one Unit and
// one Range
TEST(StacktraceMemory, SharedRangeList) {
    const std::vector<uint8_t> abbrevs = abbrev({{AtRanges, FormSecOffset}});
    const auto gen = [](size_t n) {
        Out info;
        Out list;
        for (size_t i = 0; i < n; ++i) {
            Out e;
            e.uleb(1).le(0, 4);
            unit4(info, e.b);
            list.le(0x1000 + 32 * i, 8).le(0x1000 + 32 * i + 16, 8);
        }
        list.le(0, 8).le(0, 8);
        return std::pair(info.b, list.b);
    };
    const auto read = [&](const std::pair<std::vector<uint8_t>, std::vector<uint8_t>>& in) {
        dw::Sections s = of(in.first, abbrevs);
        s.ranges = {in.second.data(), in.second.size()};
        std::vector<dw::Unit> units;
        std::vector<dw::Range> ranges;
        dw::Budget budget = units_budget(s);
        dw::read_units(s, units, ranges, budget);
        return ranges.size();
    };
    EXPECT_EQ(read(gen(10)), 10u);
    constexpr double Unit = sizeof(dw::Unit) + sizeof(dw::Range);
    EXPECT_MEMORY_LINEAR(gen, read, Options{.n = 100, .peak_per_unit = 3 * Unit, .allocated_per_unit = 4 * Unit, .which = memory_linearity::memory::unmanaged});
}

// The file and directory entries of a DWARF 5 line program: an entry of
// input (a path and a directory index, 3 bytes) keeps one LineFile, or one
// directory's view
TEST(StacktraceMemory, LineEntries) {
    const auto gen = [](size_t n) {
        return program5({{LnctPath, FormString}}, n, {'d', 0}, {{LnctPath, FormString}, {LnctDirectoryIndex, FormUdata}}, n, {'f', 0, 0}, n);
    };
    const auto read = [](const std::vector<uint8_t>& p) {
        dw::Sections s;
        s.line = {p.data(), p.size()};
        dw::LineTable t;
        dw::Budget budget{16 * p.size() + 4096};
        dw::read_line_table(s, 0, nullptr, t, budget);
        return t.files.size() + t.directories.size();
    };
    EXPECT_EQ(read(gen(10)), 20u);
    constexpr double Unit = sizeof(dw::LineFile) + sizeof(std::string_view);
    EXPECT_MEMORY_LINEAR(gen, read, Options{.n = 2000, .peak_per_unit = 3 * Unit, .allocated_per_unit = 4 * Unit, .which = memory_linearity::memory::unmanaged});
}

// Entry formats of no bytes (no formats, or only DW_FORM_flag_present's)
// with a count of a million, a million bytes of program after them (the
// review's M2: a million empty entries kept, 16 or 24 bytes each): refused,
// nothing kept; a count past the bytes its formats take refused too
TEST(StacktraceMemory, LineEntriesOfNoBytes) {
    constexpr uint64_t FormFlagPresent = 0x19;
    constexpr size_t Million = 1000000;
    const std::vector<std::vector<uint8_t>> programs = {
        program5({}, Million, {}, {}, 0, {}, 0, Million),
        program5({{LnctPath, FormString}}, 0, {}, {}, Million, {}, 0, Million),
        program5({{0x2001, FormFlagPresent}}, Million, {}, {}, 0, {}, 0, Million),
        program5({{LnctPath, FormString}}, Million, {'d', 0}, {}, 0, {}, 10, 1000),
    };
    for (const auto& p : programs) {
        dw::Sections s;
        s.line = {p.data(), p.size()};
        dw::LineTable t;
        dw::Budget budget{uint64_t(1) << 40};
        memory_meter m;
        EXPECT_FALSE(dw::read_line_table(s, 0, nullptr, t, budget));
        m.stop();
        EXPECT_TRUE(t.directories.empty());
        EXPECT_TRUE(t.files.empty());
        EXPECT_LT(m.unmanaged().peak_bytes, 4096u) << m.describe();
    }
}

namespace {
    // A file of n units without ranges, each naming one line program of n
    // rows (DW_AT_stmt_list 0): the review's C3 shape, every unit asked
    // when an address lies in no range
    std::vector<uint8_t> shared_program_file(size_t n) {
        Out info;
        for (size_t i = 0; i < n; ++i) {
            Out e;
            e.uleb(1).le(0, 4);
            unit4(info, e.b);
        }
        return elf(EtExec, {{".debug_info", 1, 0, 0, 0, info.b},
                            {".debug_abbrev", 1, 0, 0, 0, abbrev({{AtStmtList, FormSecOffset}})},
                            {".debug_line", 1, 0, 0, 0, program4(n)}});
    }

    // A file of n units without ranges, each naming a line program of its
    // own of `rows` rows
    std::vector<uint8_t> own_programs_file(size_t n, size_t rows_each) {
        Out info;
        Out line;
        for (size_t i = 0; i < n; ++i) {
            Out e;
            e.uleb(1).le(line.b.size(), 4);
            unit4(info, e.b);
            line.add(program4(rows_each, 0x100000 * (i + 1)));
        }
        return elf(EtExec, {{".debug_info", 1, 0, 0, 0, info.b},
                            {".debug_abbrev", 1, 0, 0, 0, abbrev({{AtStmtList, FormSecOffset}})},
                            {".debug_line", 1, 0, 0, 0, line.b}});
    }
}

// The index of a file whose units all name one line program: one line table
// for the program, however many units name it; a unit of input (a unit of
// 16 bytes and a row) keeps one Unit, its place among the units without
// ranges (4 bytes) and one row (and a bit of the units' ranged flags)
TEST(StacktraceMemory, IndexSharedLineTable) {
    const uint64_t addresses[] = {0x10, 0x1005};   // in no table, then in the first unit's
    const auto index = [&](const std::vector<uint8_t>& bytes) {
        return sx::probe({bytes.data(), bytes.size()}, addresses, 2);
    };
    const sx::Probe p = index(shared_program_file(100));
    EXPECT_EQ(p.tables, 1u);
    EXPECT_EQ(p.found, 1u);
    constexpr double Unit = sizeof(dw::Unit) + 4 + sizeof(dw::LineRow) + 1;
    EXPECT_MEMORY_LINEAR(shared_program_file, [&](const std::vector<uint8_t>& bytes) { return index(bytes).bytes; },
                         Options{.n = 100, .peak_per_unit = 3 * Unit, .allocated_per_unit = 4 * Unit, .which = memory_linearity::memory::unmanaged});
}

namespace {
    // A file of n units without ranges, each naming a line program of its
    // own header (at 64 * i), all of whose opcodes are one shared run of
    // `run` DW_LNS_negate_stmt (no row, no operand) and the end: n programs
    // over the same bytes
    std::vector<uint8_t> overlapping_programs_file(size_t n, size_t run) {
        Out line;
        const size_t opcodes = 64 * n;
        for (size_t i = 0; i < n; ++i) {
            Out p;
            p.le(0, 4).le(4, 2).le(0, 4);
            line_fields(p);
            p.b.push_back(0);
            p.str("a.c").add({0, 0, 0}).b.push_back(0);
            p.set(6, opcodes - (64 * i + 10), 4);   // the header's length: up to the shared opcodes
            p.set(0, opcodes + run + 3 - (64 * i + 4), 4);   // the length: to the section's end
            p.b.resize(64);
            line.add(p.b);
        }
        line.b.resize(opcodes + run, 6);
        line.add({0, 1, 1});
        Out info;
        for (size_t i = 0; i < n; ++i) {
            Out e;
            e.uleb(1).le(64 * i, 4);
            unit4(info, e.b);
        }
        return elf(EtExec, {{".debug_info", 1, 0, 0, 0, info.b},
                            {".debug_abbrev", 1, 0, 0, 0, abbrev({{AtStmtList, FormSecOffset}})},
                            {".debug_line", 1, 0, 0, 0, line.b}});
    }
}

// Line programs that overlap (each unit's header names the same opcodes):
// the work of all the tables together is bounded by the section's bytes,
// 16 a byte (each table's own budget of 16 a byte of the section would let
// n programs take n times that)
TEST(StacktraceMemory, IndexOverlappingPrograms) {
    const std::vector<uint8_t> bytes = overlapping_programs_file(256, 100000);
    const uint64_t at = 0x10;
    const sx::Probe p = sx::probe({bytes.data(), bytes.size()}, &at, 1);
    EXPECT_GE(p.tables, 2u);
    const size_t line = 64 * 256 + 100000 + 3;
    EXPECT_LE(p.work, 16 * line + 4096);
    EXPECT_GE(p.work, 2 * 100000u);   // the run read by two tables at least: the programs do overlap
}

// The index's limit, checked before a line table is made: line tables that
// would pass it are not made (the address is given no line), what the index
// holds stays within it; a limit the units alone pass leaves no index
TEST(StacktraceMemory, IndexLimit) {
    const std::vector<uint8_t> bytes = own_programs_file(64, 2000);   // 64 programs of about 32 KB of rows each
    std::vector<uint64_t> addresses;
    for (size_t i = 0; i < 64; ++i) {
        addresses.push_back(0x100000 * (i + 1) + 5);
    }
    const sx::Probe whole = sx::probe({bytes.data(), bytes.size()}, addresses.data(), addresses.size());
    EXPECT_EQ(whole.tables, 64u);
    EXPECT_EQ(whole.found, 64u);
    for (size_t limit : {size_t(4) << 10, size_t(100) << 10, size_t(1) << 20}) {
        memory_meter m;
        const sx::Probe p = sx::probe({bytes.data(), bytes.size()}, addresses.data(), addresses.size(), limit);
        m.stop();
        EXPECT_LE(p.bytes, limit);
        EXPECT_LT(p.found, 64u);
        EXPECT_LE(m.unmanaged().peak_bytes, limit + (16 << 10)) << m.describe();   // the index and the reader's few allocations
    }
    // one program larger than the limit: refused, nothing kept of it
    const std::vector<uint8_t> big = own_programs_file(1, 100000);
    const uint64_t at = 0x100005;
    const sx::Probe p = sx::probe({big.data(), big.size()}, &at, 1, size_t(256) << 10);
    EXPECT_LE(p.bytes, size_t(256) << 10);
    EXPECT_EQ(p.found, 0u);
}

namespace {
    // An inflater for the test: the size the header names, its bytes a
    // static buffer of zeros (no allocation, no page touched), counted
    constexpr size_t Claimed = size_t(16) << 20;
    uint8_t zeros[Claimed];
    size_t inflated = 0;

    bool fake_inflate(int, obj::Bytes, uint64_t size, obj::OwnedSection& out) {
        if (size > Claimed) {
            return false;
        }
        inflated += size_t(size);
        out.data = zeros;
        out.size = size_t(size);
        return true;
    }
}

// A file's compressed sections, every DWARF section at 16 MB: what the file
// decompresses to is held to 64 MB in all (the review's M1: 64 MB each, nine
// sections), the sections past it not read
TEST(StacktraceMemory, DecompressedPerFile) {
    const char* names[] = {".debug_info", ".debug_abbrev", ".debug_line", ".debug_line_str", ".debug_str",
                           ".debug_str_offsets", ".debug_addr", ".debug_ranges", ".debug_rnglists"};
    std::vector<ElfSection> s;
    for (const char* name : names) {
        Out chdr;
        chdr.le(1, 4).le(0, 4).le(Claimed, 8).le(1, 8).add({0x78, 0x9c, 3, 0});   // ELFCOMPRESS_ZLIB, the claimed size; a few bytes
        s.push_back({name, 1, ShfCompressed, 0, 0, chdr.b});
    }
    const std::vector<uint8_t> bytes = elf(EtExec, s);
    const obj::File f = obj::read_file({bytes.data(), bytes.size()}, obj::host_cpu());
    dw::Sections out;
    std::vector<dw::Relocation> relocations;
    std::vector<obj::OwnedSection> owned;
    inflated = 0;
    EXPECT_TRUE(obj::dwarf_sections(f, out, relocations, owned, {&fake_inflate}));
    size_t kept = 0;
    for (const auto& o : owned) {
        kept += o.size;
    }
    EXPECT_LE(inflated, obj::MaxInflate);
    EXPECT_LE(kept, obj::MaxInflate);
    EXPECT_EQ(owned.size(), size_t(obj::MaxInflate / Claimed));
}

// The reviews' shapes at the fuzzing's size (about 1 MB each, the seeds
// tests/core/fuzz/seeds/object_file/regression-review-*; the fourth, 50 000
// units naming offsets of one hash bucket, CollidingOffsets'): the reading
// and the whole index within the fuzzing's bound for a parser, 64 bytes per
// byte of input (they took 1.2 to 3.3 GB, and the third about 256 GB had its
// fallback run to the end)
TEST(StacktraceMemory, ReviewSeeds) {
    const std::string seeds = std::string(source_root_text()) + "/tests/core/fuzz/seeds/object_file/";
    for (const char* name : {"regression-review-overlapping-rela", "regression-review-shared-range-list", "regression-review-shared-line-program",
                             "regression-review-colliding-offsets"}) {
        std::ifstream in(seeds + name, std::ios::binary);
        const std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        ASSERT_GT(bytes.size(), 800000u) << name;
        memory_meter m;
        const obj::File f = obj::read_file({bytes.data(), bytes.size()}, obj::host_cpu());
        dw::Sections s;
        std::vector<dw::Relocation> relocations;
        std::vector<obj::OwnedSection> owned;
        obj::dwarf_sections(f, s, relocations, owned, {});
        const uint64_t addresses[] = {0x10, 0x1005};
        const sx::Probe p = sx::probe({bytes.data(), bytes.size()}, addresses, 2);
        m.stop();
        EXPECT_LE(relocations.size(), bytes.size() / 24) << name;
        const bool colliding = std::string_view(name) == "regression-review-colliding-offsets";
        EXPECT_LE(p.tables, colliding ? 50000u : 1u) << name;   // one per program: the colliding seed's units name 50 000 (none there)
        EXPECT_LE(m.unmanaged().peak_bytes, 64 * bytes.size()) << name << ": " << m.describe();
    }
}

namespace {
    double thread_cpu_seconds() {
        timespec t{};
        clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
        return double(t.tv_sec) + double(t.tv_nsec) * 1e-9;
    }

    // The least thread CPU time of five runs of f (the thread's own work:
    // no wait, no other thread counted)
    template<class F>
    double least_cpu(F f) {
        double best = 1e9;
        for (int i = 0; i < 5; ++i) {
            const double t0 = thread_cpu_seconds();
            f();
            best = std::min(best, thread_cpu_seconds() - t0);
        }
        return best;
    }

    // n offsets that all fall into one bucket of a standard hash table of
    // integers (std::hash of an integer is the integer itself in libc++ and
    // libstdc++): multiples of the bucket count such a table has once it
    // holds n keys; and n offsets spread over the buckets (0, 1, 2, ...)
    std::vector<uint64_t> colliding_offsets(size_t n) {
        std::unordered_set<uint64_t> probe;
        for (size_t i = 0; i < n; ++i) {
            probe.insert(i);
        }
        const uint64_t buckets = probe.bucket_count();
        std::vector<uint64_t> out;
        for (size_t i = 0; i < n; ++i) {
            out.push_back(uint64_t(i + 1) * buckets);
        }
        return out;
    }

    std::vector<uint64_t> spread_offsets(size_t n) {
        std::vector<uint64_t> out;
        for (size_t i = 0; i < n; ++i) {
            out.push_back(uint64_t(i + 1) * 16);
        }
        return out;
    }

    // DWARF 4 units, each naming the range list (DW_AT_ranges) and the line
    // program (DW_AT_stmt_list) at its offset, no section holding either
    std::vector<uint8_t> units_naming(const std::vector<uint64_t>& offsets) {
        Out info;
        for (uint64_t o : offsets) {
            Out e;
            e.uleb(1).le(o, 4).le(o, 4);
            unit4(info, e.b);
        }
        return info.b;
    }
}

// Offsets a file names (range lists, line programs) are never the keys of
// a hash table hashing them as they are: offsets crafted to fall into one
// bucket made each lookup walk all the others (the work quadratic under
// the cache's lock). The work for 20 000 colliding offsets against 20 000
// spread ones, the thread's CPU time, the least of five runs: the same
// within a factor of 4 (quadratic made it a hundred and more)
TEST(StacktraceMemory, CollidingOffsets) {
    constexpr size_t N = 20000;
    const std::vector<uint64_t> colliding = colliding_offsets(N);
    ASSERT_LT(colliding.back(), uint64_t(1) << 32);   // within a 32-bit DWARF offset
    const std::vector<uint8_t> abbrevs = abbrev({{AtRanges, FormSecOffset}, {AtStmtList, FormSecOffset}});
    for (const char* what : {"read_units", "probe"}) {
        double t[2];
        int k = 0;
        for (const auto& offsets : {spread_offsets(N), colliding}) {
            const std::vector<uint8_t> info = units_naming(offsets);
            if (std::string_view(what) == "read_units") {
                t[k++] = least_cpu([&] {
                    const dw::Sections s = of(info, abbrevs);
                    std::vector<dw::Unit> units;
                    std::vector<dw::Range> ranges;
                    dw::Budget budget = units_budget(s);
                    dw::read_units(s, units, ranges, budget);
                    EXPECT_EQ(units.size(), N);
                });
            } else {
                // every unit without ranges asked for an address: a line
                // table looked up (and refused: no .debug_line) per offset
                const std::vector<uint8_t> bytes = elf(EtExec, {{".debug_info", 1, 0, 0, 0, info},
                                                               {".debug_abbrev", 1, 0, 0, 0, abbrevs}});
                const uint64_t at = 0x10;
                t[k++] = least_cpu([&] { sx::probe({bytes.data(), bytes.size()}, &at, 1); });
            }
        }
        EXPECT_LE(t[1], 4 * t[0] + 0.002) << what << ": colliding " << t[1] * 1e3 << " ms, spread " << t[0] * 1e3 << " ms";
    }
}
