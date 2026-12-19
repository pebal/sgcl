//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The object files of stacktrace's reader (src/core/stacktrace/object_file.h)
// on any bytes: Mach-O (thin, fat for either CPU), ELF. What must hold:
//   - nothing is read outside the file (ASan);
//   - every section taken lies inside the file (or the slice of a fat
//     one), its relocations too; every symbol's and object path's name
//     lies inside it; the debug map's functions are sorted;
//   - the DWARF sections found (a compressed one through compress's zlib
//     and zstd, linked in by compress.h, its size held to what the header
//     names, all of the file's together to the limit given: 16 MB here)
//     lie inside the file
//     or in the buffers made for them, and their units and line tables
//     read without a fault;
//   - the whole index a stacktrace builds of it (units, line tables per
//     program, the fallback over the units without ranges) holds at most
//     the limit it is given (16 MB here), read once per input (the host's
//     CPU);
//   - read again, the same file.
// Built with libFuzzer (tests/fuzz/run.sh tests/core/fuzz/object_file_fuzz.cpp)
// or replayed by the library's own driver (tests/fuzz/driver.cpp).
// Its seeds (tests/core/fuzz/seeds/object_file/) hold no path of the machine that made them:
// a seed compiled from the tree, or one the fuzzer finds, goes through
// tools/fuzz_seed_paths.py, which says how (DESIGN 1182).
#include <src/core/stacktrace/dwarf.h>
#include <src/core/stacktrace/index.h>
#include <src/core/stacktrace/object_file.h>
#include <sgcl/compress/compress.h>   // compress's zlib and zstd linked into the reader (stacktrace_hooks)

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace {
    namespace dw = sgcl::detail::dwarf;
    namespace obj = sgcl::detail::object;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    bool within(const obj::Bytes& b, const void* p, size_t n) {
        const auto* q = static_cast<const uint8_t*>(p);
        return q >= b.data && q <= b.data + b.size && n <= size_t(b.data + b.size - q);
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    constexpr size_t Limit = size_t(16) << 20;
    const obj::Bytes whole{data, size};
    for (uint32_t cpu : {obj::CpuArm64, obj::CpuX86_64}) {
        const obj::File f = obj::read_file(whole, cpu);
        if (f.kind == obj::Kind::none || (f.kind == obj::Kind::elf && cpu != obj::CpuArm64)) {
            continue;   // an ELF is read alike for either CPU: once
        }
        check(within(whole, f.bytes.data, f.bytes.size));
        for (const auto& s : f.sections) {
            check(s.offset <= f.bytes.size && s.size <= f.bytes.size - s.offset);
            if (f.kind == obj::Kind::macho && s.relocation_count) {
                check(s.relocation_offset <= f.bytes.size && s.relocation_count * 8 <= f.bytes.size - s.relocation_offset);
            }
            check(s.name.empty() || within(whole, s.name.data(), s.name.size()));
        }
        for (const auto& sym : f.symbols) {
            check(sym.name.empty() || within(whole, sym.name.data(), sym.name.size()));
        }
        for (size_t i = 1; i < f.map.functions.size(); ++i) {
            check(f.map.functions[i - 1].address <= f.map.functions[i].address);
            check(f.map.functions[i].object < f.map.objects.size());
        }
        dw::Sections s;
        std::vector<dw::Relocation> relocations;
        std::vector<obj::OwnedSection> owned;
        if (obj::dwarf_sections(f, s, relocations, owned, obj::library_inflate(), Limit)) {
            for (const dw::Section* x : {&s.info, &s.abbrev, &s.line, &s.line_str, &s.str, &s.str_offsets, &s.addr, &s.ranges, &s.rnglists}) {
                bool inside = !x->size || within(f.bytes, x->data, x->size);
                uint64_t inflated = 0;
                for (const auto& o : owned) {
                    inside = inside || (x->data == o.data && x->size == o.size);
                    inflated += o.size;
                }
                check(inflated <= Limit);   // one file's decompression held to the limit
                check(inside);
                check(x->relocation_count == 0 || (x->relocations >= relocations.data() && x->relocations + x->relocation_count <= relocations.data() + relocations.size()));
            }
            std::vector<dw::Unit> units;
            std::vector<dw::Range> ranges;
            dw::Budget budget{16 * size + 64};
            dw::read_units(s, units, ranges, budget);
            // each line program once, however many units name it, all of
            // them within one budget (as the stacktrace's index reads them;
            // sorted, the file's offsets never hashed)
            std::vector<std::pair<uint64_t, size_t>> programs;   // (offset, the first unit naming it)
            for (size_t i = 0; i < units.size(); ++i) {
                if (units[i].has_line) {
                    programs.emplace_back(units[i].line_offset, i);
                }
            }
            std::sort(programs.begin(), programs.end());
            dw::Budget b{16 * s.line.size + 64};
            for (size_t i = 0; i < programs.size(); ++i) {
                if (i && programs[i].first == programs[i - 1].first) {
                    continue;
                }
                dw::LineTable t;
                dw::read_line_table(s, programs[i].first, &units[programs[i].second], t, b);
            }
        }
        const obj::File g = obj::read_file(whole, cpu);
        check(g.kind == f.kind && g.sections.size() == f.sections.size() && g.symbols.size() == f.symbols.size());
    }
    // the whole index as a stacktrace builds it: the units, a line table per
    // program, the units without ranges asked for an address no range holds
    // (the fallback); the addresses: 0, 1, the highest, and up to 61 words
    // of the input
    std::vector<uint64_t> addresses = {0, 1, UINT64_MAX};
    for (size_t i = 0; i + 8 <= size && addresses.size() < 64; i += size / 61 + 1) {
        uint64_t a = 0;
        for (int k = 0; k < 8; ++k) {
            a |= uint64_t(data[i + size_t(k)]) << (8 * k);
        }
        addresses.push_back(a);
    }
    const auto p = sgcl::detail::stacktrace_index::probe(whole, addresses.data(), addresses.size(), Limit);
    check(p.bytes <= Limit);
    return 0;
}
