//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Cells made from the input — numbers (any finite double), integers,
// texts of the input's bytes made UTF-8, booleans, dates of 1900..2200,
// formulas, styles, empty cells, rows and sheets, merges — written as XLSX
// or ODS (the first byte) and read back: every cell as written
// (tests/office/fuzz/sheet_check.h's rules of what each format keeps),
// every merge, the sheets' names and hidden flags.
//
//   tests/fuzz/run.sh tests/office/fuzz/sheet_roundtrip_fuzz.cpp 300
#include <tests/fuzz/input.h>
#include <tests/fuzz/memory.h>
#include <tests/office/fuzz/sheet_check.h>

#include <cstring>

namespace {
    using namespace sgcl;

    struct Input {
        const uint8_t* p;
        size_t n;
        size_t at = 0;

        uint8_t byte() {
            return at < n ? p[at++] : 0;
        }

        uint64_t word() {
            uint64_t v = 0;
            for (int i = 0; i < 8; ++i) {
                v = v << 8 | byte();
            }
            return v;
        }
    };

    // Bytes as UTF-8: each byte past ASCII as the code point it is (U+0080..U+00FF)
    std::string text_of(Input& in) {
        size_t len = in.byte() % 40;
        std::string s;
        for (size_t i = 0; i < len && in.at < in.n; ++i) {
            uint8_t c = in.byte();
            if (c < 0x80) {
                s += char(c);
            } else {
                s += char(0xC0 | (c >> 6));
                s += char(0x80 | (c & 0x3F));
            }
        }
        return s;
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    Input in{data, size};
    bool ods = in.byte() & 1;
    io::buffer out;
    auto w = office::workbook_writer::create(out, {.format = ods ? office::workbook_format::ods : office::workbook_format::xlsx});
    if (!w) {
        __builtin_trap();
    }
    static const char* formulas[] = {"A1+1", "SUM(A1:B2)", "IF(A1>0,\"yes\",\"no\")", "'Sheet two'!B3*2", "$A$1*B$2"};
    vector<vector<vector<office::cell_value>>> written;   // a sheet's rows
    vector<vector<office::cell_range>> merges;
    size_t sheets = 0;
    while (in.at < in.n && sheets < 3) {
        std::string name = "Sheet " + std::to_string(sheets + 1);
        bool hidden = sheets > 0 && (in.byte() & 1);
        if (!w->add_sheet(string(name), {.hidden = hidden})) {
            __builtin_trap();
        }
        ++sheets;
        written.push_back(vector<vector<office::cell_value>>());
        merges.push_back(vector<office::cell_range>());
        size_t rows = in.byte() % 24;
        for (size_t r = 0; r < rows && in.at < in.n; ++r) {
            vector<office::cell_value> row;
            size_t cells = in.byte() % 12;
            for (size_t c = 0; c < cells; ++c) {
                uint8_t k = in.byte();
                office::cell_value v;
                switch (k % 8) {
                    case 0: break;
                    case 1: {
                        uint64_t bits = in.word();
                        double d;
                        std::memcpy(&d, &bits, 8);
                        v = std::isfinite(d) ? office::cell_value(d) : office::cell_value(double(bits >> 11));
                        break;
                    }
                    case 2: v = office::cell_value(int64_t(in.word()) >> (in.byte() % 64)); break;
                    case 3: v = office::cell_value(string(text_of(in))); break;
                    case 4: v = office::cell_value(bool(in.byte() & 1)); break;
                    case 5: {
                        // 1900-03-01 (the 1900 system's serials agree with the calendar from it) to 2100
                        int64_t seconds = -2203891200LL + int64_t(in.word() % uint64_t(6311390400LL));
                        v = office::cell_value(time::datetime::from_unix(seconds, time::zone::utc()));
                        break;
                    }
                    case 6: v = office::cell_value(office::formula{string(formulas[in.byte() % 5]), nullopt}); break;
                    default: v = office::cell_value(1.0 * in.byte()); break;
                }
                if (k & 0x80) {
                    office::style s;
                    s.bold = k & 0x40;
                    s.format = string((k & 0x20) ? "0.00%" : (k & 0x10) ? "#,##0" : "");
                    if (v.type() != office::cell_value::kind::date) {
                        v = office::cell_value(v, s);
                    }
                }
                row.push_back(v);
            }
            if (!w->write_row(row)) {
                __builtin_trap();
            }
            written.back().push_back(row);
        }
        // a merge of the sheet, when the input asks
        if (in.byte() & 1) {
            office::cell_range m{in.byte() % 8u, in.byte() % 8u, 0, 0};
            m.last_row = m.first_row + 1 + in.byte() % 3;
            m.last_column = m.first_column + in.byte() % 3;
            if (w->merge(m)) {
                merges.back().push_back(m);
            } else {
                __builtin_trap();
            }
        }
    }
    if (!w->close()) {
        __builtin_trap();
    }
    sgcl_fuzz::output(out.size());
    auto book = office::workbook::from_bytes(out.data());
    if (!book) {
        __builtin_trap();
    }
    size_t want_sheets = sheets ? sheets : 1;
    if (book->sheet_count() != want_sheets) {
        __builtin_trap();
    }
    // every value as written, sheet after sheet, row after row
    for (size_t i = 0; i < written.size(); ++i) {
        auto sheet = book->sheet_at(i);
        if (!sheet || sheet->name() != string("Sheet " + std::to_string(i + 1))) {
            __builtin_trap();
        }
        auto m = sheet->merged();
        if (!m || m->size() != merges[i].size() || (!merges[i].empty() && (*m)[0] != merges[i][0])) {
            __builtin_trap();
        }
        auto all = sheet->read_all();
        if (!all) {
            __builtin_trap();
        }
        for (size_t r = 0; r < written[i].size(); ++r) {
            const auto& row = written[i][r];
            for (size_t c = 0; c < row.size(); ++c) {
                // ODS keeps no value under a merge but its first cell's
                bool covered = false;
                for (auto& g : merges[i]) {
                    covered = covered || (r >= g.first_row && r <= g.last_row && c >= g.first_column && c <= g.last_column && !(r == g.first_row && c == g.first_column));
                }
                if (ods && covered) {
                    continue;
                }
                const auto& v = row[c];
                const office::cell none;
                const office::cell& got = r < all->size() && c < (*all)[r].size() ? (*all)[r][c] : none;
                bool ok = true;
                switch (v.type()) {
                    case office::cell_value::kind::empty: ok = got.type() == office::cell::kind::empty; break;
                    case office::cell_value::kind::number: ok = got.number() == v.number() && got.type() == office::cell::kind::number; break;
                    case office::cell_value::kind::integer: ok = got.number() == double(v.integer()); break;
                    case office::cell_value::kind::text:
                        ok = got.type() == office::cell::kind::text && (ods ? std::string(got.text().as_string_view()) == office_fuzz::ods_text(v.text().as_string_view()) : got.text() == v.text());
                        break;
                    case office::cell_value::kind::boolean: ok = got.type() == office::cell::kind::boolean && got.boolean() == v.boolean(); break;
                    case office::cell_value::kind::date: {
                        auto d = got.date();
                        ok = got.type() == office::cell::kind::date && d && std::llabs(d->unix_milli() - v.date().unix_milli()) <= 1;
                        break;
                    }
                    case office::cell_value::kind::formula: ok = got.formula() == v.text(); break;
                }
                if (v.style() && v.type() != office::cell_value::kind::empty && v.type() != office::cell_value::kind::formula) {
                    ok = ok && got.format() == v.style()->format;
                }
                if (!ok) {
                    __builtin_trap();
                }
            }
        }
    }
    return 0;
}
