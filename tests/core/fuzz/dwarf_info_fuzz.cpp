//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The compile units of stacktrace's DWARF reader (src/core/stacktrace/dwarf.h:
// read_units) on any bytes. The input's first 8 bytes cut the rest into
// .debug_info, .debug_abbrev, .debug_rnglists, .debug_ranges, .debug_addr,
// .debug_str and .debug_str_offsets (a byte each: the share of the rest,
// in 256ths; the last takes what is left). What must hold:
//   - nothing is read outside a section (ASan), and the reading ends within
//     its budget (16 operations a byte);
//   - the ranges are sorted, each low below its high, none overlapping the
//     one before it, each naming a unit that was read;
//   - at most a unit per 4 bytes of .debug_info (a unit's header takes 7
//     bytes at least), so memory follows the input;
//   - each line program the units name, read once (however many name it,
//     found by sorting, all of them within one budget of 16 operations a
//     byte, as the stacktrace's index reads them), keeps its own invariants (the line
//     harness's: ascending sequences, an end row each);
//   - read again, the same units and ranges.
// Built with libFuzzer (tests/fuzz/run.sh tests/core/fuzz/dwarf_info_fuzz.cpp)
// or replayed by the library's own driver (tests/fuzz/driver.cpp).
// Its seeds (tests/core/fuzz/seeds/dwarf_info/) hold no path of the machine that made them:
// a seed compiled from the tree, or one the fuzzer finds, goes through
// tools/fuzz_seed_paths.py, which says how (DESIGN 1182).
#include <src/core/stacktrace/dwarf.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace {
    namespace dw = sgcl::detail::dwarf;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 8) {
        return 0;
    }
    const uint8_t* rest = data + 8;
    size_t left = size - 8;
    const size_t total = left;
    dw::Section* parts[7];
    dw::Sections s;
    parts[0] = &s.info;
    parts[1] = &s.abbrev;
    parts[2] = &s.rnglists;
    parts[3] = &s.ranges;
    parts[4] = &s.addr;
    parts[5] = &s.str;
    parts[6] = &s.str_offsets;
    for (int i = 0; i < 7; ++i) {
        const size_t take = i == 6 ? left : (total * data[i] / 256 < left ? total * data[i] / 256 : left);
        *parts[i] = {rest, take};
        rest += take;
        left -= take;
    }
    s.line = s.info;   // the line programs the units name, read from the same bytes
    s.line_str = s.str;
    std::vector<dw::Unit> units;
    std::vector<dw::Range> ranges;
    dw::Budget budget{16 * (size - 8) + 64};
    dw::read_units(s, units, ranges, budget);
    check(units.size() <= s.info.size / 4 + 1);
    for (size_t i = 0; i < ranges.size(); ++i) {
        check(ranges[i].low < ranges[i].high);
        check(ranges[i].unit < units.size());
        check(i == 0 || ranges[i - 1].high <= ranges[i].low);
    }
    // each line program once, all within one budget (as the stacktrace's
    // index; sorted, the file's offsets never hashed)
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
        for (const auto& q : t.sequences) {
            check(q.end < t.rows.size() && t.rows[q.end].file == dw::EndFile);
            for (uint32_t k = q.first + 1; k <= q.end; ++k) {
                check(t.rows[k].address >= t.rows[k - 1].address);
            }
        }
    }
    std::vector<dw::Unit> units2;
    std::vector<dw::Range> ranges2;
    dw::Budget budget2{16 * (size - 8) + 64};
    dw::read_units(s, units2, ranges2, budget2);
    check(units2.size() == units.size() && ranges2.size() == ranges.size());
    for (size_t i = 0; i < ranges.size(); ++i) {
        check(ranges[i].low == ranges2[i].low && ranges[i].high == ranges2[i].high && ranges[i].unit == ranges2[i].unit);
    }
    return 0;
}
