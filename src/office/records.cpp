//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/office/detail/records.h: a row's cells and a record's
// fields, both ways, through a view's table
#include <sgcl/core/detail/value_ops.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/mapper.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/office/detail/records.h>
#include <sgcl/office/error.h>
#include <sgcl/office/sheets.h>
#include <sgcl/time/datetime.h>
#include <sgcl/time/layout.h>
#include <src/office/detail/sheet_text.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>

namespace sgcl::inline v1::office::detail {
    namespace {
        using sgcl::detail::MapperEntry;
        using sgcl::detail::MapperTable;
        using sgcl::detail::ValueKind;
        using sgcl::detail::ValueOps;

        bool is_datetime(const ValueOps* o) noexcept {
            return sgcl::detail::same_ops(o, sgcl::detail::value_ops<time::datetime>());
        }

        std::string where(const cell& c) {
            return ref_text(c.row(), c.column());
        }

        error mismatch(const cell& c, std::string_view field, std::string_view words) {
            return error(error::reason::type_mismatch, string(), string(where(c)), string(std::string(field) + ": " + std::string(words)));
        }

        // The text a cell gives a field of text: a text as it is, the others as they show
        std::string text_of(const cell& c) {
            if (c.type() == cell::kind::text || c.type() == cell::kind::error) {
                return std::string(c.text().as_string_view());
            }
            if (c.type() == cell::kind::number) {
                std::string s;
                put_number(s, c.number());
                return s;
            }
            return std::string(c.to_string().as_string_view());
        }

        // A value of the entry's type from a cell: 0 done, 1 not of the type, 2 out of its range
        int set_from(void* p, const ValueOps* o, const MapperTable& t, const MapperEntry& f, const cell& c, const MapperTable* view) {
            // an optional or a pointer: its value made, the cell set into it (a loop, not a call a wrapper)
            while (!is_datetime(o) && (o->kind == ValueKind::optional || o->kind == ValueKind::pointer)) {
                p = o->emplace(p);
                o = o->inner();
            }
            if (is_datetime(o)) {
                if (c.type() == cell::kind::date || c.type() == cell::kind::number) {
                    cell d = c;
                    auto v = c.type() == cell::kind::date ? c.date() : serial_to_date(c.number(), DateSystem::excel1900);
                    if (!v) {
                        return 2;
                    }
                    *static_cast<time::datetime*>(p) = *v;
                    return 0;
                }
                if (c.type() == cell::kind::text) {
                    auto v = time::datetime::parse(c.text(), time::rfc3339);
                    if (!v) {
                        return 1;
                    }
                    *static_cast<time::datetime*>(p) = *v;
                    return 0;
                }
                return 1;
            }
            switch (o->kind) {
                case ValueKind::boolean:
                    if (c.type() == cell::kind::boolean) {
                        o->set_bool(p, c.boolean());
                        return 0;
                    }
                    if (c.type() == cell::kind::number && (c.number() == 0 || c.number() == 1)) {
                        o->set_bool(p, c.number() == 1);
                        return 0;
                    }
                    break;
                case ValueKind::floating:
                    if (c.type() == cell::kind::number || c.type() == cell::kind::date) {
                        o->set_double(p, c.number());
                        return 0;
                    }
                    if (c.type() == cell::kind::boolean) {
                        o->set_double(p, c.boolean() ? 1 : 0);
                        return 0;
                    }
                    break;
                case ValueKind::signed_integer:
                case ValueKind::unsigned_integer:
                    if (c.type() == cell::kind::number || c.type() == cell::kind::date) {
                        double v = c.number();
                        if (v != std::floor(v)) {
                            return 1;
                        }
                        if (o->kind == ValueKind::signed_integer) {
                            if (!(v >= -9223372036854775808.0 && v < 9223372036854775808.0)) {
                                return 2;
                            }
                            return o->set_int(p, int64_t(v)) ? 0 : 2;
                        }
                        if (!(v >= 0 && v < 18446744073709551616.0)) {
                            return 2;
                        }
                        return o->set_uint(p, uint64_t(v)) ? 0 : 2;
                    }
                    break;
                default:
                    break;
            }
            return sgcl::detail::set_value_text(p, o, &t, &f, text_of(c), view);
        }

        // ran: raised where the program's code may have run (a value form, a text type's to_text, a conversion)
        cell_value value_of(const void* p, const ValueOps* o, const MapperTable& t, const MapperEntry& f, const MapperTable* view, bool& ok, bool& ran) {
            // an optional or a pointer: an empty cell when it holds nothing, else its value's (a loop, not a call a wrapper)
            while (!is_datetime(o) && (o->kind == ValueKind::optional || o->kind == ValueKind::pointer)) {
                if (!o->has_value(p)) {
                    return cell_value();
                }
                p = o->value(p);
                o = o->inner();
            }
            if (is_datetime(o)) {
                return cell_value(*static_cast<const time::datetime*>(p));
            }
            switch (o->kind) {
                case ValueKind::boolean:
                    return cell_value(o->get_bool(p));
                case ValueKind::signed_integer:
                    return cell_value(o->get_int(p));
                case ValueKind::unsigned_integer:
                    return cell_value(o->get_uint(p));
                case ValueKind::floating:
                    return cell_value(o->get_double(p));
                case ValueKind::string:
                    return cell_value(o->get_text(p));
                default:
                    break;
            }
            std::string text;
            ran = true;
            if (sgcl::detail::value_text(p, o, &t, &f, text, false, view) != sgcl::detail::TextDone) {
                ok = false;
                return cell_value();
            }
            return cell_value(string(text));
        }

        const MapperTable* entry_view(const MapperTable& t, const MapperEntry& f) noexcept {
            return (f.flags & sgcl::detail::Viewed) ? t.accessors[f.accessor - 1].view : nullptr;
        }
    }

    error no_table_error() {
        return error(error::reason::type_mismatch, string(), string(), string("a type with neither a view nor describe(field_list&): no columns to match"));
    }

    void record_columns(const MapperTable& t, const vector<cell>& header, RecordColumns& out) {
        out.entries.assign(header.size(), UINT32_MAX);
        for (size_t j = 0; j < header.size(); ++j) {
            std::string name = header[j].type() == cell::kind::text ? std::string(header[j].text().as_string_view()) : std::string(header[j].to_string().as_string_view());
            for (uint32_t k = 0; k < t.size(); ++k) {
                const auto& f = t[k];
                if (!(f.flags & sgcl::detail::NoSet) && f.name == name) {
                    out.entries[j] = k;
                    break;
                }
            }
        }
    }

    expected<void, error> fill_record(const MapperTable& t, void* object, const vector<cell>& row, const RecordColumns& c) {
        size_t n = std::min(row.size(), c.entries.size());
        for (size_t j = 0; j < n; ++j) {
            uint32_t k = c.entries[j];
            const cell& v = row[j];
            if (k == UINT32_MAX || v.type() == cell::kind::empty) {
                continue;
            }
            const auto& f = t[k];
            const MapperTable* view = entry_view(t, f);
            int status = 0;
            auto fill = [&](void* p, const ValueOps* o) -> bool {
                status = set_from(p, o, t, f, v, view);
                return status == 0;
            };
            std::string refused;
            int r = sgcl::detail::fill_entry(t, f, object, fill, refused);
            if (r == sgcl::detail::SetRefused) {
                return unexpected<error>(mismatch(v, f.name, refused.empty() ? "the value was refused" : std::string_view(refused)));
            }
            if (status == 2) {
                return unexpected<error>(mismatch(v, f.name, "a value out of the field's range"));
            }
            if (status != 0) {
                return unexpected<error>(mismatch(v, f.name, "a cell of another type than the field's"));
            }
        }
        return {};
    }

    void record_header(const MapperTable& t, vector<cell_value>& out) {
        out.clear();
        for (const auto& f : t) {
            if (!(f.flags & sgcl::detail::NoGet)) {
                out.push_back(cell_value(string(f.name)));
            }
        }
    }

    void RowsHeld::_check() const {
        const void* d = nullptr;
        size_t n = 0;
        read(range, &d, &n);
        if (d != data || n != size || (open && row_at(range, open_at) != open)) {
            throw std::logic_error(std::string(walk) + ": the program's code changed the range while it was walked (its elements moved, its size changed or its open row was erased)");
        }
    }

    expected<void, error> record_cells(const MapperTable& t, const void* object, vector<cell_value>& out, const RowsHeld& rows) {
        out.clear();
        bool ran = false;   // the program's code ran since the range was last read
        for (const auto& f : t) {
            if (f.flags & sgcl::detail::NoGet) {
                continue;
            }
            if (ran) {
                rows.check();
                ran = false;
            }
            bool ok = true;
            const MapperTable* view = entry_view(t, f);
            const bool through = f.flags & sgcl::detail::GetsThrough;
            auto emit = [&](const void* p, const ValueOps* o) -> bool {
                if (through) {
                    rows.check();   // the getter ran: its value may be a reference into the row
                }
                out.push_back(value_of(p, o, t, f, view, ok, ran));
                return ok;
            };
            sgcl::detail::emit_entry(t, f, object, emit);
            if (through) {
                ran = true;   // the getter's value is destroyed after emit: its destructor is the program's code too
            }
            if (!ok) {
                return unexpected<error>(error(error::reason::type_mismatch, string(), string(), string(std::string(f.name) + ": a value a cell has no text for")));
            }
        }
        return {};
    }
}
