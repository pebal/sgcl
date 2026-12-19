//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// What the office fuzz harnesses share: a workbook's cells written back
// (XLSX or ODS) and read again, compared by what each format keeps of a
// cell (its kind, value, format, formula), and the stored package of parts.
#pragma once

#include <sgcl/compress.h>
#include <sgcl/io.h>
#include <sgcl/office.h>

#include <cmath>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace office_fuzz {
    using namespace sgcl;

    // A zip of the parts, stored (the fuzzer's bytes reach the reader as they are)
    inline vector<std::byte> stored(const std::vector<std::pair<std::string, std::string>>& parts) {
        io::buffer b;
        compress::zip::options o;
        o.method = compress::zip::method::store;
        {
            compress::zip::writer w(b, o);
            for (auto& [name, data] : parts) {
                w.add(string(name), span<const std::byte>(reinterpret_cast<const std::byte*>(data.data()), data.size()));
            }
            if (!w.close()) {
                __builtin_trap();
            }
        }
        auto d = b.data();
        return vector<std::byte>(d.begin(), d.end());
    }

    // A text as ODS keeps it: C0 controls but tab and line feed dropped
    // (XML 1.0 holds none of them; a carriage return ends a line)
    inline std::string ods_text(std::string_view s) {
        std::string out;
        for (char c : s) {
            if (uint8_t(c) >= 0x20 || c == '\t' || c == '\n') {
                out += c;
            }
        }
        return out;
    }

    // A read cell as a value to write
    inline office::cell_value value_of(const office::cell& c) {
        office::style s;
        s.format = c.format();
        if (!c.formula().empty()) {
            office::formula f{c.formula(), nullopt};
            if (c.type() == office::cell::kind::number && std::isfinite(c.number())) {
                f.cached = c.number();
            }
            return office::cell_value(office::cell_value(f), s);
        }
        switch (c.type()) {
            case office::cell::kind::number: return office::cell_value(c.number(), s);
            case office::cell::kind::text:
            case office::cell::kind::error: return office::cell_value(c.text(), s);
            case office::cell::kind::boolean: return office::cell_value(office::cell_value(c.boolean()), s);
            case office::cell::kind::date:
                if (auto d = c.date()) {
                    return office::cell_value(*d, s);
                }
                return office::cell_value(c.number(), s);
            default: return office::cell_value();
        }
    }

    // Whether b, read back, keeps what a, read first, held
    inline bool same(const office::cell& a, const office::cell& b, bool ods) {
        if (!a.formula().empty()) {
            return ods ? std::string(b.formula().as_string_view()) == ods_text(a.formula().as_string_view()) : b.formula() == a.formula();
        }
        if (a.type() == office::cell::kind::empty) {
            return b.type() == office::cell::kind::empty;
        }
        switch (a.type()) {
            case office::cell::kind::number:
                if (b.type() == office::cell::kind::error || (ods && b.type() == office::cell::kind::text)) {
                    return !std::isfinite(a.number());   // NaN and the infinities: #NUM!
                }
                return (b.type() == office::cell::kind::number || b.type() == office::cell::kind::date) && b.number() == a.number();
            case office::cell::kind::text:
            case office::cell::kind::error:
                return b.type() == office::cell::kind::text && (ods ? std::string(b.text().as_string_view()) == ods_text(a.text().as_string_view()) : b.text() == a.text());
            case office::cell::kind::boolean:
                return b.type() == office::cell::kind::boolean && b.boolean() == a.boolean();
            case office::cell::kind::date: {
                auto x = a.date();
                if (!x) {
                    return b.number() == a.number();
                }
                auto y = b.date();
                // written to the millisecond a serial holds: compared at that
                return y && std::llabs(x->unix_milli() - y->unix_milli()) <= 1;
            }
            default:
                return false;
        }
    }

    inline bool used(const vector<office::cell>& row) {
        for (auto& c : row) {
            if (c.type() != office::cell::kind::empty || !c.formula().empty()) {
                return true;
            }
        }
        return false;
    }

    // The sheets of a workbook written as `f` and read back, cell by cell
    // the same: each row that holds a cell read back at its own row, in
    // order. Nothing is checked when the writer refuses what the reader
    // took (a sheet name, a text past XLSX's 32 767 characters, every sheet
    // hidden, rows out of order)
    inline void round_trip(const office::workbook& book, office::workbook_format f, size_t max_rows) {
        io::buffer out;
        auto w = office::workbook_writer::create(out, {.format = f});
        if (!w) {
            __builtin_trap();
        }
        vector<vector<vector<office::cell>>> kept;   // a sheet's rows that hold a cell
        size_t rows = 0;
        for (size_t i = 0; i < book.sheet_count() && i < 4; ++i) {
            auto s = book.sheet_at(i);
            if (!s) {
                return;
            }
            if (!w->add_sheet(s->name(), {.hidden = s->hidden()})) {
                return;
            }
            kept.push_back(vector<vector<office::cell>>());
            uint32_t next = 0;
            for (auto& r : s->rows()) {
                if (!r) {
                    return;
                }
                if (rows++ >= max_rows || r->empty()) {
                    break;
                }
                uint32_t row = r->front().row();
                if (row < next) {
                    return;
                }
                for (; next < row; ++next) {
                    if (!w->write_row({})) {
                        return;
                    }
                }
                vector<office::cell_value> values;
                for (auto& c : *r) {
                    values.push_back(value_of(c));
                }
                if (!w->write_row(values)) {
                    return;
                }
                ++next;
                if (used(*r)) {
                    kept.back().push_back(*r);
                }
            }
        }
        if (!w->close()) {
            return;
        }
        auto back = office::workbook::from_bytes(out.data());
        // no sheet written: the writer's one empty sheet
        if (!back || back->sheet_count() != std::max<size_t>(kept.size(), 1)) {
            __builtin_trap();
        }
        const bool ods = f == office::workbook_format::ods;
        for (size_t i = 0; i < kept.size(); ++i) {
            size_t k = 0;
            for (auto& r : back->sheet_at(i)->rows()) {
                if (!r) {
                    __builtin_trap();
                }
                if (!used(*r)) {
                    continue;   // styled empty cells only
                }
                if (k >= kept[i].size()) {
                    __builtin_trap();
                }
                const auto& want = kept[i][k++];
                if (want.front().row() != r->front().row()) {
                    __builtin_trap();
                }
                for (size_t c = 0; c < want.size() || c < r->size(); ++c) {
                    if (c >= want.size()) {
                        if ((*r)[c].type() != office::cell::kind::empty) {
                            __builtin_trap();
                        }
                    } else if (c >= r->size()) {
                        if (want[c].type() != office::cell::kind::empty || !want[c].formula().empty()) {
                            __builtin_trap();
                        }
                    } else if (!same(want[c], (*r)[c], ods)) {
                        __builtin_trap();
                    }
                }
            }
            if (k != kept[i].size()) {
                __builtin_trap();
            }
        }
    }
}
