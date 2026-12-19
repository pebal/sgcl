//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The line programs of stacktrace's DWARF reader
// (src/core/stacktrace/dwarf.h) on any bytes. The input's first byte
// chooses the unit the program is read for (none, a DWARF 4 or 5 unit of 4
// or 8 address bytes, 64-bit DWARF) and the offset of the program; the
// rest is .debug_line, and also .debug_line_str and .debug_str (the
// strings the header names). What must hold:
//   - nothing is read outside the section (ASan), and the reading ends;
//   - at most a row per byte of the program (every operation that makes a
//     row takes a byte at least), so memory follows the input;
//   - every sequence ascends, ends with its end row at or past its last
//     row's address, and the sequences are sorted by their first address;
//   - find_row of every row's address returns a row at or before it in a
//     sequence that ends past it, and of an address past every sequence
//     nothing; every row's file has a path (or none) without a fault;
//   - read again, the same rows (no state kept between readings).
// Built with libFuzzer (tests/fuzz/run.sh tests/core/fuzz/dwarf_line_fuzz.cpp)
// or replayed by the library's own driver (tests/fuzz/driver.cpp).
// Its seeds (tests/core/fuzz/seeds/dwarf_line/) hold no path of the machine that made them:
// a seed compiled from the tree, or one the fuzzer finds, goes through
// tools/fuzz_seed_paths.py, which says how (DESIGN 1182).
#include <src/core/stacktrace/dwarf.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace {
    namespace dw = sgcl::detail::dwarf;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    bool same(const dw::LineTable& a, const dw::LineTable& b) {
        if (a.rows.size() != b.rows.size() || a.sequences.size() != b.sequences.size() || a.files.size() != b.files.size()) {
            return false;
        }
        for (size_t i = 0; i < a.rows.size(); ++i) {
            if (a.rows[i].address != b.rows[i].address || a.rows[i].file != b.rows[i].file || a.rows[i].line != b.rows[i].line) {
                return false;
            }
        }
        return true;
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 1) {
        return 0;
    }
    const uint8_t choice = data[0];
    const uint8_t* bytes = data + 1;
    const size_t n = size - 1;
    dw::Sections s;
    s.line = {bytes, n};
    s.line_str = {bytes, n};
    s.str = {bytes, n};
    s.str_offsets = {bytes, n};
    dw::Unit unit;
    unit.version = (choice & 2) ? 5 : 4;
    unit.address_size = (choice & 4) ? 4 : 8;
    unit.dwarf64 = (choice & 8) != 0;
    unit.comp_dir = "/comp";
    const dw::Unit* u = (choice & 1) ? &unit : nullptr;
    const uint64_t offset = (choice >> 4) * 3 % (n + 1);
    dw::LineTable t;
    dw::Budget budget{16 * n + 64};
    dw::read_line_table(s, offset, u, t, budget);
    check(t.rows.size() <= n + t.sequences.size());   // a row a byte, and an end row a sequence
    for (size_t k = 0; k < t.sequences.size(); ++k) {
        const auto& q = t.sequences[k];
        check(q.first < q.end && q.end < t.rows.size());
        check(t.rows[q.end].file == dw::EndFile);
        check(t.rows[q.first].address == q.low);
        for (uint32_t i = q.first + 1; i <= q.end; ++i) {
            check(t.rows[i].address >= t.rows[i - 1].address);
        }
        check(k == 0 || t.sequences[k - 1].low <= q.low);
        for (uint32_t i = q.first; i < q.end; ++i) {
            const dw::LineRow* r = dw::find_row(t, t.rows[i].address);
            if (r) {
                check(r->address <= t.rows[i].address && r->file != dw::EndFile);
            }
            (void)dw::file_path(t, t.rows[i].file, unit.comp_dir);
        }
    }
    uint64_t top = 0;
    for (const auto& r : t.rows) {
        top = r.address > top ? r.address : top;
    }
    if (top < UINT64_MAX) {
        check(dw::find_row(t, top) == nullptr || t.rows.empty() || dw::find_row(t, top)->address <= top);
    }
    dw::LineTable again;
    dw::Budget budget2{16 * n + 64};
    dw::read_line_table(s, offset, u, again, budget2);
    check(same(t, again));
    return 0;
}
