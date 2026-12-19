//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/core/mapper.h (DESIGN 529, 570): the state of a view
// (hidden: its table at the start, MapperStateHead) and the builders of it,
// the text of a value, mapper_error's message
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/json_number.h>
#include <sgcl/core/detail/value_ops.h>
#include <sgcl/core/field_list.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/mapper.h>
#include <sgcl/core/detail/text_checks.h>   // escape_controls (RULES 4 "Errors")
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1 {
    string mapper_error::message() const {
        std::string m;
        sgcl::detail::append_escaped_controls(m, _field.as_string_view());   // a name from the input (a key, a column)
        m += ": ";
        switch (_why) {
            case reason::unknown_field:
                m += "no such entry";
                break;
            case reason::read_only:
                m += "the entry has no setter";
                break;
            case reason::write_only:
                m += "the entry has no getter";
                break;
            case reason::type_mismatch:
                m += "not a value of the entry's type";
                break;
            case reason::out_of_range:
                m += "out of the entry's range";
                break;
            case reason::refused:
                if (_detail.empty()) {
                    m += "refused";
                } else {
                    sgcl::detail::append_escaped_controls(m, _detail.as_string_view());
                }
                break;
            case reason::no_text:
                m += "the entry's type has no text";
                break;
        }
        return string(std::string_view(m));
    }

    namespace detail {
        std::string no_view_message(const ValueOps* ops) {
            return std::string(ops->type) + " has no default view: give it describe(field_list&), or pass a view of it";
        }

        optional<double> special_float(std::string_view t) noexcept {
            auto same = [](std::string_view a, std::string_view lower) noexcept {
                if (a.size() != lower.size()) {
                    return false;
                }
                for (size_t i = 0; i < a.size(); ++i) {
                    if (char(a[i] | 0x20) != lower[i]) {
                        return false;
                    }
                }
                return true;
            };
            if (t.size() < 3 || t.size() > 9) {
                return nullopt;
            }
            if (same(t, "nan")) {
                return std::numeric_limits<double>::quiet_NaN();
            }
            double sign = 1;
            if (t[0] == '+' || t[0] == '-') {
                sign = t[0] == '-' ? -1 : 1;
                t.remove_prefix(1);
            }
            if (same(t, "inf") || same(t, "infinity")) {
                return sign * std::numeric_limits<double>::infinity();
            }
            return nullopt;
        }

        int value_text(const void* p, const ValueOps* ops, const MapperTable* t, const MapperEntry* e, std::string& out, bool text_place, const MapperTable* view) {
            // an optional's or a pointer's value, a level at a time (no recursion)
            while (ops->kind == ValueKind::optional || ops->kind == ValueKind::pointer) {
                if (!ops->has_value(p)) {
                    out.clear();
                    return TextDone;
                }
                p = ops->value(p);
                ops = ops->inner();
            }
            switch (ops->kind) {
                case ValueKind::boolean:
                    out = ops->get_bool(p) ? "true" : "false";
                    return TextDone;
                case ValueKind::signed_integer:
                case ValueKind::unsigned_integer:
                case ValueKind::floating: {
                    if (ops->kind == ValueKind::floating && !std::isfinite(ops->get_double(p))) {
                        double d = ops->get_double(p);
                        out = std::isnan(d) ? "NaN" : d > 0 ? "+Inf" : "-Inf";
                        return TextDone;
                    }
                    char buf[NumberTextSize];
                    out.assign(buf, ops->number_text(p, buf));
                    return TextDone;
                }
                case ValueKind::enumeration:
                    if (e && e->names_count) {
                        int64_t i = ops->get_int(p);
                        if (i < 0 || uint64_t(i) >= e->names_count) {
                            return TextMismatch;
                        }
                        out.assign(FieldAccess::name(*t, *e, size_t(i)));
                        return TextDone;
                    } else {
                        char buf[NumberTextSize];
                        out.assign(buf, ops->number_text(p, buf));
                        return TextDone;
                    }
                case ValueKind::string:
                case ValueKind::text:
                    out.assign(ops->get_text(p).as_string_view());
                    return TextDone;
                case ValueKind::record: {
                    if (table_of(view, ops) && view->value_form && view->value_form->get) {
                        struct Ctx {
                            std::string* out;
                            bool text_place;
                            int status;
                        } ctx{&out, text_place, TextNone};
                        // the value form's value is of another type: its text by the plain rules
                        auto f = [&ctx](const void* v, const ValueOps* o) -> bool {
                            ctx.status = value_text(v, o, nullptr, nullptr, *ctx.out, ctx.text_place);
                            return ctx.status == TextDone;
                        };
                        emit_value_form(*view->value_form, p, f);
                        return ctx.status;
                    }
                    if (ops->convert_text) {
                        out.assign(ops->convert_text(p).as_string_view());
                        return TextDone;
                    }
                    if (text_place) {
                        out.assign(ops->type);
                        return TextDone;
                    }
                    return TextNone;
                }
                default:
                    return TextNone;
            }
        }

        int set_value_text(void* p, const ValueOps* ops, const MapperTable* t, const MapperEntry* e, std::string_view text, const MapperTable* view) {
            while (ops->kind == ValueKind::optional || ops->kind == ValueKind::pointer) {
                if (text.empty()) {
                    ops->reset(p);
                    return TextDone;
                }
                p = ops->emplace(p);
                ops = ops->inner();
            }
            switch (ops->kind) {
                case ValueKind::boolean:
                    // strconv.ParseBool's words
                    if (text == "1" || text == "t" || text == "T" || text == "TRUE" || text == "true" || text == "True") {
                        ops->set_bool(p, true);
                        return TextDone;
                    }
                    if (text == "0" || text == "f" || text == "F" || text == "FALSE" || text == "false" || text == "False") {
                        ops->set_bool(p, false);
                        return TextDone;
                    }
                    return TextMismatch;
                case ValueKind::floating:
                    if (auto special = special_float(text)) {
                        ops->set_double(p, *special);
                        return TextDone;
                    }
                    return ops->set_literal(p, text);
                case ValueKind::signed_integer:
                case ValueKind::unsigned_integer:
                    return ops->set_literal(p, text);
                case ValueKind::enumeration:
                    if (e && e->names_count) {
                        size_t i = FieldAccess::index_of(*t, *e, text);
                        return i < e->names_count && ops->set_int(p, int64_t(i)) ? TextDone : TextMismatch;
                    }
                    return ops->set_literal(p, text);
                case ValueKind::string:
                case ValueKind::text:
                    return ops->set_text(p, text) ? TextDone : TextMismatch;
                case ValueKind::record:
                    if (table_of(view, ops) && view->value_form && view->value_form->set) {
                        int status = TextNone;
                        auto f = [&](void* v, const ValueOps* o) -> bool {
                            status = set_value_text(v, o, nullptr, nullptr, text);
                            return status == TextDone;
                        };
                        std::string message;
                        int r = fill_value_form(*view->value_form, p, f, message);
                        return r == SetDone ? TextDone : r == SetRefused ? TextMismatch : status;
                    }
                    return TextNone;
                default:
                    return TextNone;
            }
        }

        bool default_options(const field_options& o) noexcept {
            return !o.required && !o.omit_empty && !o.quoted && !o.attribute && !o.text && o.names.empty() && o.tag.empty() && !o.number && !o.zigzag
                && !o.fixed && !o.unpacked && o.oneof.empty() && !o.min && !o.max && !o.min_length && o.max_length == SIZE_MAX && o.pattern.empty()
                && o.one_of.empty();
        }

        namespace {
            // A read of the value at object + offset through a getter's door:
            // a member read in place by one entry and written elsewhere
            struct OffsetGetter {
                ptrdiff_t offset;
                const ValueOps* ops;
            };

            bool offset_getter_thunk(const void* fn, const void* object, void* ctx, EmitFn emit) {
                const auto& g = *static_cast<const OffsetGetter*>(fn);
                return emit(ctx, static_cast<const char*>(object) + g.offset, g.ops);
            }

            const void* offset_place(const void* fn, const void* object) noexcept {
                return static_cast<const char*>(object) + static_cast<const OffsetGetter*>(fn)->offset;
            }
        }

        // The state of a view: the table and what it points into. Made once,
        // never changed; plain memory but the closures, which are managed
        struct MapperState : MapperStateHead {
            // plain: a mapped type's table: an entry a field the program's describe() names, made once a type and kept for the program's life (the program's code, not input) (DESIGN 886)
            std::vector<MapperEntry> entries;
            std::vector<MapperAccessor> accessors;   // plain: as entries: one a field of the program's type (DESIGN 886)
            std::vector<const char*> names;   // plain: as entries: one a field of the program's type (DESIGN 886)
            std::vector<uint32_t> numbers;   // plain: as entries: one a field of the program's type (DESIGN 886)
            std::vector<FieldConstraint> constraints;   // plain: as entries: one a constraint the program's describe() names (DESIGN 886)
            std::vector<std::unique_ptr<char[]>> texts;   // plain: as entries: the names the program's describe() gives (DESIGN 886)
            std::deque<OffsetGetter> offset_getters;   // plain: as entries: one a field of the program's type (DESIGN 886)
            std::unique_ptr<uint32_t[]> index;   // plain: as entries: the fields' index, 2 slots a field of the program's type (DESIGN 886)
            MapperAccessor value_form;
            bool has_value_form = false;
            vector<tracked_ptr<const void>> kept;     // closures, entries' views, the base view

            const char* text(std::string_view s) {
                auto p = std::make_unique<char[]>(s.size() + 1);
                if (!s.empty()) {
                    copy_bytes(p.get(), s.data(), s.size());
                }
                p[s.size()] = 0;
                const char* r = p.get();
                texts.push_back(std::move(p));
                return r;
            }

            void keep(const tracked_ptr<const void>& p) {
                if (p) {
                    kept.push_back(p);
                }
            }
        };

        namespace {
            // An entry while a state is made: its two directions apart, put
            // together at the end
            struct BuildEntry {
                MapperEntry entry;           // the name, the type, the options (the side tables' indexes are the new state's)
                EntrySide get;
                EntrySide set;
                const MapperTable* view = nullptr;
                const ValueOps* view_of = nullptr;
            };

            // An offset found on the probe, for a member given by its pointer
            void place_side(EntrySide& side, const void* probe) noexcept {
                if (side.direct && side.offset_of) {
                    if (probe) {
                        side.offset = side.offset_of(side.fn, probe);
                    } else {
                        side.direct = false;   // no probe: through the member pointer
                    }
                }
            }

            // The options of field_options into an entry and the state's side tables
            void apply_options(MapperState& s, MapperEntry& e, const field_options& o) {
                e.flags &= uint16_t(~(Required | OmitEmpty | AsString | Attribute | Text | Zigzag | Fixed | Unpacked));
                e.flags |= uint16_t((o.required ? Required : 0) | (o.omit_empty ? OmitEmpty : 0) | (o.quoted ? AsString : 0) | (o.attribute ? Attribute : 0)
                                    | (o.text ? Text : 0) | (o.zigzag ? Zigzag : 0) | (o.fixed ? Fixed : 0) | (o.unpacked ? Unpacked : 0));
                e.names_from = uint32_t(s.names.size());
                e.names_count = uint32_t(o.names.size());
                for (const string& n : o.names) {
                    s.names.push_back(s.text(n.as_string_view()));
                }
                e.tag = o.tag.empty() ? nullptr : s.text(o.tag.as_string_view());
                e.number = o.number;
                e.numbers_from = uint32_t(s.numbers.size());
                e.numbers_count = uint32_t(o.oneof.size());
                for (uint32_t n : o.oneof) {
                    s.numbers.push_back(n);
                }
                e.constraint = 0;
                if (o.min || o.max || o.min_length || o.max_length != SIZE_MAX || !o.pattern.empty() || !o.one_of.empty()) {
                    FieldConstraint c;
                    c.has_min = bool(o.min);
                    c.has_max = bool(o.max);
                    c.min = o.min.value_or(0);
                    c.max = o.max.value_or(0);
                    c.min_length = o.min_length;
                    c.max_length = o.max_length;
                    c.pattern = o.pattern.empty() ? nullptr : s.text(o.pattern.as_string_view());
                    c.one_of_from = uint32_t(s.names.size());
                    c.one_of_count = uint32_t(o.one_of.size());
                    for (const string& v : o.one_of) {
                        s.names.push_back(s.text(v.as_string_view()));
                    }
                    s.constraints.push_back(c);
                    e.constraint = uint32_t(s.constraints.size());
                }
            }

            // An entry of another table (a base view, a default view) taken into
            // the state: its options copied into the state's side tables, its
            // directions as they were
            BuildEntry take_entry(MapperState& s, const MapperTable& from, const MapperEntry& e) {
                BuildEntry b;
                b.entry = e;
                b.entry.flags &= uint16_t(~(GetsThrough | SetsThrough | NoGet | NoSet | Viewed));
                b.entry.accessor = 0;
                b.entry.names_from = uint32_t(s.names.size());
                for (uint32_t i = 0; i < e.names_count; ++i) {
                    s.names.push_back(from.names[e.names_from + i]);
                }
                b.entry.numbers_from = uint32_t(s.numbers.size());
                for (uint32_t i = 0; i < e.numbers_count; ++i) {
                    s.numbers.push_back(from.numbers[e.numbers_from + i]);
                }
                if (e.constraint) {
                    FieldConstraint c = from.constraints[e.constraint - 1];
                    const uint32_t one_of_from = uint32_t(s.names.size());
                    for (uint32_t i = 0; i < c.one_of_count; ++i) {
                        s.names.push_back(from.names[c.one_of_from + i]);
                    }
                    c.one_of_from = one_of_from;
                    s.constraints.push_back(c);
                    b.entry.constraint = uint32_t(s.constraints.size());
                }
                const MapperAccessor* a = from.accessor(e);
                if (!(e.flags & NoGet)) {
                    b.get.present = true;
                    if (e.flags & GetsThrough) {
                        b.get.get = a->get;
                        b.get.fn = a->get_fn;
                        b.get.place = a->get_place;
                        b.get.hold = a->hold;
                    } else {
                        b.get.direct = true;
                        b.get.offset = e.offset;
                    }
                }
                if (!(e.flags & NoSet)) {
                    b.set.present = true;
                    if (e.flags & SetsThrough) {
                        b.set.set = a->set;
                        b.set.fn = a->set_fn;
                        b.set.place = a->set_place;
                        b.set.make = a->make;
                        b.set.set_from = a->set_from;
                    } else {
                        b.set.direct = true;
                        b.set.offset = e.offset;
                    }
                }
                if (e.flags & Viewed) {
                    b.view = a->view;
                    b.view_of = a->view_of;
                }
                return b;
            }

            BuildEntry spec_entry(MapperState& s, const EntrySpec& spec, const void* probe, const char* who) {
                if (spec.name.empty()) {
                    throw invalid_argument(std::string(who) + ": an entry with an empty name");
                }
                BuildEntry b;
                b.entry.name = std::string_view(s.text(spec.name.as_string_view()), spec.name.size());
                b.entry.ops = spec.ops;
                b.get = spec.get;
                b.set = spec.set;
                place_side(b.get, probe);
                place_side(b.set, probe);
                b.view = spec.view;
                b.view_of = spec.view_of;
                if (spec.has_options) {
                    apply_options(s, b.entry, spec.options);
                }
                s.keep(spec.get_closure);
                s.keep(spec.set_closure);
                s.keep(spec.view_state);
                return b;
            }

            // The directions of an entry put together: one offset where both
            // are in place at one, the functions in an accessor otherwise
            void finish_entry(MapperState& s, BuildEntry& b) {
                MapperEntry& e = b.entry;
                MapperAccessor a;
                bool need = false;
                if (!b.get.present) {
                    e.flags |= NoGet;
                }
                if (!b.set.present) {
                    e.flags |= NoSet;
                }
                if (b.get.present && b.set.present && b.get.direct && b.set.direct) {
                    if (b.get.offset == b.set.offset) {
                        e.offset = b.get.offset;
                    } else {
                        e.offset = b.set.offset;
                        s.offset_getters.push_back(OffsetGetter{b.get.offset, e.ops});
                        a.get = &offset_getter_thunk;
                        a.get_fn = &s.offset_getters.back();
                        a.get_place = &offset_place;
                        e.flags |= GetsThrough;
                        need = true;
                    }
                } else {
                    if (b.get.present) {
                        if (b.get.direct) {
                            e.offset = b.get.offset;
                        } else {
                            e.flags |= GetsThrough;
                        }
                        a.get = b.get.get;
                        a.get_fn = b.get.fn;
                        a.get_place = b.get.place;
                        a.hold = b.get.hold;
                        need = need || !b.get.direct;
                    }
                    if (b.set.present) {
                        if (b.set.direct) {
                            e.offset = b.set.offset;
                        } else {
                            e.flags |= SetsThrough;
                        }
                        a.set = b.set.set;
                        a.set_fn = b.set.fn;
                        a.set_place = b.set.place;
                        a.make = b.set.make;
                        a.set_from = b.set.set_from;
                        need = need || !b.set.direct;
                    }
                }
                if (b.view) {
                    e.flags |= Viewed;
                    a.view = b.view;
                    a.view_of = b.view_of;
                    need = true;
                }
                a.value_ops = e.ops;
                if (need || a.get || a.set) {
                    s.accessors.push_back(a);
                    e.accessor = uint32_t(s.accessors.size());
                }
                s.entries.push_back(e);
            }

            // The table of the state over its arrays, and the index of its names
            void finish_state(MapperState& s, const ValueOps* record, ptrdiff_t unknown, bool representations) {
                MapperTable& t = s.table;
                t.entries = s.entries.data();
                t.count = uint32_t(s.entries.size());
                t.names = s.names.data();
                t.numbers = s.numbers.data();
                t.constraints = s.constraints.data();
                t.accessors = s.accessors.data();
                t.unknown = unknown;
                t.record = record;
                t.value_form = s.has_value_form ? &s.value_form : nullptr;
                t.view = true;
                t.representations = representations;
                t.plain = table_plain(t);
                s.index = make_name_index(t);
            }

            void no_duplicates(const std::vector<BuildEntry>& entries, const char* who) {
                for (size_t i = 1; i < entries.size(); ++i) {
                    for (size_t j = 0; j < i; ++j) {
                        if (entries[i].entry.name == entries[j].entry.name) {
                            throw invalid_argument(std::string(who) + ": the entry \"" + std::string(entries[i].entry.name) + "\" is given twice");
                        }
                    }
                }
            }

            // The value form given into the state (a setter and its getter
            // of one type); from the base's when not given
            void value_form(MapperState& s, const ValueFormSpec& f, const MapperAccessor* inherited) {
                if (inherited) {
                    s.value_form = *inherited;
                    s.has_value_form = true;
                }
                if (f.set && f.get && !same_ops(f.set_ops, f.get_ops)) {
                    throw invalid_argument("mapper: the value form's setter takes another type than its getter gives");
                }
                if (f.set) {
                    // a setter alone keeps the inherited getter: of the setter's type
                    if (!f.get && inherited && inherited->get && !same_ops(inherited->value_ops, f.set_ops)) {
                        throw invalid_argument("mapper: the value form's setter takes another type than the view's value form gives");
                    }
                    s.value_form.set = f.set;
                    s.value_form.set_fn = f.set_fn;
                    s.value_form.make = f.make;
                    s.value_form.set_from = f.set_from;
                    s.value_form.value_ops = f.set_ops;
                    s.has_value_form = true;
                    s.keep(f.set_closure);
                }
                if (f.get) {
                    s.value_form.get = f.get;
                    s.value_form.get_fn = f.get_fn;
                    s.value_form.hold = f.hold;
                    s.value_form.value_ops = f.get_ops;
                    s.has_value_form = true;
                    s.keep(f.get_closure);
                }
            }

            tracked_ptr<const MapperStateHead> share(tracked_ptr<MapperState> s) noexcept {
                return static_pointer_cast<const MapperStateHead>(tracked_ptr<const MapperState>(std::move(s)));
            }
        }

        tracked_ptr<const MapperStateHead> mapper_make(const MapperBuild& b, const EntrySpec* const* specs, size_t n, const ValueFormSpec& form) {
            auto s = make_tracked<MapperState>();
            std::vector<BuildEntry> built;
            built.reserve(n);
            for (size_t i = 0; i < n; ++i) {
                built.push_back(spec_entry(*s, *specs[i], b.probe, b.who));
            }
            no_duplicates(built, b.who);
            for (auto& e : built) {
                finish_entry(*s, e);
            }
            value_form(*s, form, nullptr);
            finish_state(*s, b.record, NoUnknown, b.representations);
            return share(std::move(s));
        }

        tracked_ptr<const MapperStateHead> mapper_narrow(const MapperBuild& b, const MapperTable& from, const tracked_ptr<const MapperStateHead>& base,
                                                         const string* names, size_t n) {
            auto s = make_tracked<MapperState>();
            std::vector<BuildEntry> built;
            built.reserve(n);
            for (size_t k = 0; k < n; ++k) {
                const uint32_t i = from.find(names[k].as_string_view());
                if (i == from.count) {
                    throw invalid_argument(std::string(b.who) + ": no entry \"" + std::string(names[k].as_string_view()) + "\" in the view narrowed");
                }
                built.push_back(take_entry(*s, from, from.entries[i]));
            }
            no_duplicates(built, b.who);
            for (auto& e : built) {
                finish_entry(*s, e);
            }
            if (from.value_form) {
                s->value_form = *from.value_form;
                s->has_value_form = true;
            }
            s->keep(static_pointer_cast<const void>(base));
            finish_state(*s, b.record, from.unknown, from.representations);
            return share(std::move(s));
        }

        tracked_ptr<const MapperStateHead> mapper_extend(const MapperBuild& b, const MapperTable& from, const tracked_ptr<const MapperStateHead>& base,
                                                         const EntrySpec* const* specs, size_t n, const ValueFormSpec& form) {
            auto s = make_tracked<MapperState>();
            std::vector<BuildEntry> built;
            built.reserve(from.count + n);
            for (const MapperEntry& e : from) {
                BuildEntry x = take_entry(*s, from, e);
                x.set = EntrySide{};   // read only, until an entry below writes it
                built.push_back(x);
            }
            const size_t inherited = built.size();
            std::vector<bool> overridden(inherited);
            for (size_t i = 0; i < n; ++i) {
                const EntrySpec& spec = *specs[i];
                size_t k = 0;
                while (k < inherited && built[k].entry.name != spec.name.as_string_view()) {
                    ++k;
                }
                if (k == inherited) {
                    built.push_back(spec_entry(*s, spec, b.probe, b.who));
                    continue;
                }
                if (overridden[k]) {
                    throw invalid_argument(std::string(b.who) + ": the entry \"" + std::string(spec.name.as_string_view()) + "\" is given twice");
                }
                overridden[k] = true;
                BuildEntry& x = built[k];
                if (!same_ops(spec.ops, x.entry.ops)) {
                    throw invalid_argument(std::string(b.who) + ": the entry \"" + std::string(spec.name.as_string_view()) + "\" takes another type than the view's gives");
                }
                x.set = spec.set;
                place_side(x.set, b.probe);
                s->keep(spec.set_closure);
                if (spec.get.present) {
                    x.get = spec.get;
                    place_side(x.get, b.probe);
                    s->keep(spec.get_closure);
                }
                if (spec.view) {
                    x.view = spec.view;
                    x.view_of = spec.view_of;
                    s->keep(spec.view_state);
                }
                if (spec.has_options) {
                    apply_options(*s, x.entry, spec.options);
                }
            }
            no_duplicates(built, b.who);
            for (auto& e : built) {
                finish_entry(*s, e);
            }
            value_form(*s, form, from.value_form);
            s->keep(static_pointer_cast<const void>(base));
            finish_state(*s, b.record, from.unknown, from.representations || b.representations);
            return share(std::move(s));
        }

        tracked_ptr<const MapperStateHead> mapper_as_value(const MapperBuild& b, const tracked_ptr<const MapperStateHead>& base) {
            auto s = make_tracked<MapperState>();
            if (base && base->table.value_form) {
                s->value_form = *base->table.value_form;
                s->has_value_form = true;
            }
            s->keep(static_pointer_cast<const void>(base));
            finish_state(*s, b.record, NoUnknown, b.representations);
            return share(std::move(s));
        }
    }
}
