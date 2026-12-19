//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// record_batch::of and rows_as: a type's view as columns and back. The
// columns' types are read from a probe of the type (a default value, its
// containers given one default element each to see what they hold); the
// walk follows the type's operations, whose containers hand their elements
// to callbacks, its depth held to 32 (a type that holds itself refused)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/small_vector.h>
#include <sgcl/core/detail/value_ops.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/field_list.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/mapper.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/json.h>
#include <sgcl/office/arrow.h>
#include <sgcl/office/detail/records.h>
#include <sgcl/office/error.h>
#include <sgcl/time/zone.h>
#include <src/office/arrow_state.h>
#include <sgcl/time/datetime.h>
#include <src/office/detail/package.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::office::detail {
    // rows_as: a record's entries matched to the columns of a level (the
    // batch's columns, or a struct node's children) once a batch; each row
    // only compares an entry's name with its column's (a table made again
    // for each row, as describe() makes one, is matched again only where
    // a name changed: a binary search among the level's names)
    struct ArrowRowPlan {
        struct Match {
            uint32_t column = UINT32_MAX;   // the entry's column, or UINT32_MAX: no column of its name
            bool known = false;
            std::string missing;            // the name of an entry no column has (a found one's is its column's)
        };
        struct Level {
            std::vector<std::pair<std::string_view, uint32_t>> names;   // the level's columns by name, in order where alike
            std::vector<Match> matches;                                 // the table's entries, in order
        };
        // plain: one entry a node of the batch the plan reads (the batch's nodes, managed, hold above 100 B each), made once a batch (DESIGN 886)
        std::vector<int32_t> level_of;   // a node + 1 (0: the batch's columns) -> its level; -1 not yet
        // plain: a level a struct node of that batch, its names and matches one each a column and a record entry (DESIGN 886)
        std::vector<Level> levels;
        // The field lists of the records described object by object, a depth each (about 2 KB, 32 at most), made
        // at the first row that needs one and reused by every row after it (plan_scratch). Managed, not core's
        // FieldFrames: a plan is the garbage of every rows_as call, and plain lists in it stayed until its
        // collection uncounted (rows_as of 10 rows of a type of two such levels in a loop: 75 to 148 MB of RSS
        // against 16 to 24 MB, the bench's arrow_rows_as_described); the object a list last described is not read
        // through it after its row
        vector<tracked_ptr<field_list>> frames;
    };

    namespace {
        using sgcl::detail::CallView;
        using sgcl::detail::ElementHold;
        using sgcl::detail::MapperEntry;
        using sgcl::detail::MapperTable;
        using sgcl::detail::ValueKind;
        using sgcl::detail::ValueOps;

        // The levels of a batch's type the walks below take (shape, add, add_null, Filler::value and fill),
        // each a call a level of the type or the value; past it type_mismatch. The depth is the type's, a
        // file's nesting reaching it only as far as the type it is read as, so 32 bounds every walk whatever
        // the data (rules-lint marks at the calls). The deepest, measured on a pattern-filled thread
        // (tests/office/recursion_rows.cpp's types at 32 levels; package 1520's probe): 27 KB in Release
        // (rows_as of maps of records; of 21 KB), 78 KB in a build with assertions (of 69 KB); a field_list on
        // each record level's frame took them to 90 KB and 140 KB before (scratch_at)
        constexpr uint32_t MaxDepth = 32;

        bool is_datetime(const ValueOps* o) noexcept {
            return sgcl::detail::same_ops(o, sgcl::detail::value_ops<time::datetime>());
        }

        const MapperTable* view_of(const MapperTable* t, const MapperEntry* f) noexcept {
            return t && f && (f->flags & sgcl::detail::Viewed) ? t->accessors[f->accessor - 1].view : nullptr;
        }

        const MapperTable* table_for(const void* p, const ValueOps* o, const MapperTable* view, CallView call, field_list* scratch) {
            if (view && sgcl::detail::same_ops(view->record, o)) return view;
            if (call.table && sgcl::detail::same_ops(call.of, o)) return call.table;
            return o->default_view ? o->default_view(const_cast<void*>(p), scratch) : nullptr;
        }

        // The scratch list of a record at a depth of a walk: core's FieldFrames, a list a depth on the
        // heap, reused (each describe begins it again), and only for a type described object by object
        // (ValueOps::per_object); a frame a level holds none (a field_list is 2128 bytes, a walk's record
        // levels up to 32: what made its frames too large for a small thread before). A depth's list
        // stays its record's while the levels below it are walked
        field_list* scratch_at(sgcl::detail::FieldFrames& frames, const ValueOps* o, uint32_t depth) {
            return o->per_object ? &frames.at(depth) : nullptr;
        }

        // The same for rows_as, from the plan the call keeps (ArrowRowPlan::frames)
        field_list* plan_scratch(ArrowRowPlan& plan, const ValueOps* o, uint32_t depth) {
            if (!o->per_object) return nullptr;
            if (plan.frames.size() <= depth) {
                plan.frames.resize(MaxDepth + 1);   // once a call: a word a depth, the lists only where used
            }
            tracked_ptr<field_list>& l = plan.frames[depth];
            if (!l) {
                l = tracked_ptr<field_list>(make_tracked<field_list>());
            }
            return l.get();
        }

        struct Fail {
            std::string why;
        };

        // A column being made: its field, its buffers, its children
        struct Col {
            arrow_field* field = nullptr;
            const ValueOps* ops = nullptr;            // the values' operations (an optional's inner)
            const MapperTable* t = nullptr;           // the entry the column is of (an enum's names)
            const MapperEntry* e = nullptr;
            const MapperTable* view = nullptr;
            std::vector<uint8_t> validity;
            std::vector<uint8_t> data;
            std::vector<uint8_t> offsets;
            uint64_t length = 0;
            uint64_t nulls = 0;
            std::vector<Col> children;
            bool text_enum = false;                   // an enum written by its names
            // writing a value of the column runs none of the program's code (shape): no type of its own text,
            // JSON or iteration (ValueOps::calls_program), every record by a table of plain entries
            // (MapperTable::plain: no getter, no value form, not described object by object), and so for every
            // column below it. A container of such values needs no hold of its elements
            bool quiet = false;
        };

        void put_bit(std::vector<uint8_t>& v, uint64_t i, bool b) {
            if (i / 8 >= v.size()) v.push_back(0);
            if (b) v[i / 8] |= uint8_t(1u << (i % 8));
        }

        template<class T>
        void put(std::vector<uint8_t>& v, T x) {
            size_t at = v.size();
            v.resize(at + sizeof(T));
            std::memcpy(v.data() + at, &x, sizeof(T));
        }

        int32_t offset_at(const std::vector<uint8_t>& v, uint64_t i) noexcept {
            int32_t x;
            std::memcpy(&x, v.data() + i * 4, 4);
            return x;
        }

        // A value whose writing runs none of the program's code: a number, a bool, a string, an optional of one
        // (no text type, no record, no container, no enumeration's names, no entry view: a map's value has none)
        bool plain_value(const ValueOps* o) noexcept {
            while (o->kind == ValueKind::optional) {
                o = o->inner();
            }
            switch (o->kind) {
                case ValueKind::boolean: case ValueKind::signed_integer: case ValueKind::unsigned_integer:
                case ValueKind::floating: case ValueKind::string:
                    return true;
                default:
                    return false;
            }
        }

        // A map's key whose text, made or read, runs the program's code: every kind but those whose text is the
        // library's (a string, an integer, a bool): a text type and a type with a JSON form, the only other keys a
        // map can have (core's key text calls a to_text where the type has one)
        bool key_runs_code(const ValueOps* k) noexcept {
            switch (k->kind) {
                case ValueKind::string: case ValueKind::signed_integer: case ValueKind::unsigned_integer: case ValueKind::boolean:
                    return false;
                default:
                    return true;
            }
        }

        // A map's key whose text the walk makes itself from the key's place (held_walk): a string's characters, an
        // integer's and a bool's text, a text type's to_text; a type with a JSON form has its text from core alone
        bool held_key(const ValueOps* k) noexcept {
            switch (k->kind) {
                case ValueKind::string: case ValueKind::signed_integer: case ValueKind::unsigned_integer: case ValueKind::boolean:
                case ValueKind::text:
                    return true;
                default:
                    return false;
            }
        }

        // The program's code changed what a walk was inside (DESIGN 1514): the walk ends, nothing of it read again
        [[noreturn]] SGCL_NOINLINE void changed(const char* walk) {
            throw std::logic_error(std::string(walk) + ": the program's code changed the value while it was walked (a container one of whose "
                                   "elements was open changed its count or moved, or an optional whose value was open was emptied)");
        }

        // A place of a walk that the program's code may take away while the walk is inside it: an optional whose
        // value is open (first null), a container of elements by index one of which is open, with its count and
        // its first element's place as they were when it opened, or a container of nodes (a list, a set, a map of
        // the library's) one of whose elements is open, first its node, held by the walk (count HeldNode)
        constexpr size_t HeldNode = SIZE_MAX;

        struct Mark {
            const void* place;
            const ValueOps* ops;
            const void* first;
            size_t count;
        };

        // The open places of a walk, from the program's range or value down (DESIGN 1514, 1520). Every call of the
        // program's code the walk makes raises ran (a getter, a text type's text, a per-object describe, a setter,
        // a from_text); a kept place is read only after again(), which finds every open place where it was, from
        // the program's range down, or throws std::logic_error: a node container's open element is asked whether
        // its node is still linked (core's held_in, DESIGN 1511). A place inside an element of a container core
        // gives no hold for (a list, a set or a map of the program's own type, or of std, whose elements run none
        // of the program's code) is core's iteration's, not marked
        struct Places {
            const RowsHeld* rows = nullptr;   // the program's range (record_batch::of), or none
            const char* walk = "";
            sgcl::detail::SmallVector<Mark, 8> marks;
            uint64_t ran = 0;
            uint64_t seen = 0;

            void code() noexcept {
                ++ran;
            }

            void again() {
                if (ran != seen) [[unlikely]] {
                    found();
                }
            }

            SGCL_NOINLINE void found() {
                if (rows) {
                    rows->check();
                }
                for (const Mark& m : marks) {
                    if (!m.first && m.ops->kind == ValueKind::optional) {
                        if (!m.ops->has_value(m.place)) changed(walk);
                        continue;
                    }
                    if (m.count == HeldNode) {
                        if (m.first && !m.ops->held_in(m.place, m.first)) changed(walk);   // its node held by the walk's word; null: between elements
                        continue;
                    }
                    const size_t n = m.ops->count(m.place);
                    const ValueOps* eo = nullptr;
                    if (n != m.count || (n && m.ops->element_of(m.place, 0, &eo) != m.first)) changed(walk);   // rules-lint: ok P6: the check itself: marks read outer first, each place read only after the marks above it were found as they were
                }
                seen = ran;
            }

            // The marks back to n when a level ends, a throw included
            struct Back {
                Places& p;
                size_t n;

                ~Back() {
                    if (p.marks.size() != n) p.marks.resize(n);
                }
            };
        };

        struct Builder {
            CallView call;
            std::vector<const ValueOps*> open;   // the records being made: one met again inside itself is refused
            sgcl::detail::FieldFrames frames;   // the walk's lists, a depth each (scratch_at)
            Places places;                       // the open places of the values written (add)
            // The elements of the node containers being walked held (held_walk): a level's appended at the end and
            // cut back when it ends, the levels below an element after it. An entry's node by a word of words (a
            // library vector on the walk's frame, the words the collector reads), a key's text copied into texts
            // at the gathering: the node holds its key, not the characters a key had when it was gathered (a node
            // taken out, given another key and put back is the same node). Room of the largest nesting of node
            // containers, 40 B and a word an element and a map's keys' texts, freed with the walk
            struct HeldEntry {
                const void* key;     // a map's key's place, null for a list's or a set's element
                const void* value;   // the value's or the element's place; null: erased before its key's text was made
                const void* node;    // its node, held by its word in words
                uint32_t at;         // its key's text in texts (past 2 GB refused)
                uint32_t size;
                uint32_t hold;       // the order it was gathered in: equal texts keep it
            };
            std::vector<HeldEntry> held;   // plain: one call's working memory, cut back as each level ends
            vector<tracked_ptr<const void>> words;
            std::string texts;             // plain: the same, the keys' texts that are no view of their key

            std::string_view text_of(const HeldEntry& e) const noexcept {
                return std::string_view(texts.data() + e.at, e.size);
            }

            // Whether a held entry's key is still the one its text was made from: read again from the key's place,
            // which runs no code of the program for a string, an integer or a bool. A text type's key is not read
            // again (its to_text is the program's code): its text is the one made at the gathering
            bool key_as_gathered(const ValueOps* ko, const HeldEntry& e) const {
                switch (ko->kind) {
                    case ValueKind::string:
                        return ko->count(e.key) == e.size &&
                               std::string_view(reinterpret_cast<const char*>(ko->byte_data(e.key)), e.size) == text_of(e);   // rules-lint: ok P6: read only after held_in answered true, its node held by the walk's word; a string key's byte_data and count run no code of the program
                    case ValueKind::signed_integer: case ValueKind::unsigned_integer: {
                        char buf[24];
                        return std::string_view(buf, ko->number_text(e.key, buf)) == text_of(e);
                    }
                    case ValueKind::boolean:
                        return std::string_view(ko->get_bool(e.key) ? "true" : "false") == text_of(e);
                    default:
                        return true;
                }
            }

            // The column of a value of these operations, its field filled; p a probe of the value
            void shape(Col& c, void* p, const ValueOps* o, const MapperTable* t, const MapperEntry* e, const MapperTable* view, uint32_t depth) {
                if (depth > MaxDepth) {
                    throw Fail{"types nested past 32 levels"};
                }
                arrow_field& f = *c.field;
                while (o->kind == ValueKind::optional || o->kind == ValueKind::pointer) {
                    f.nullable = true;
                    if (o->kind == ValueKind::pointer) {
                        throw Fail{std::string(f.name.as_string_view()) + ": a pointer (a graph) has no column"};
                    }
                    p = p ? o->emplace(p) : nullptr;
                    o = o->inner();
                }
                c.ops = o;
                c.t = t;
                c.e = e;
                c.view = view;
                c.quiet = !o->calls_program;   // a scalar's, a string's, bytes'; a container's and a record's are refined below
                if (is_datetime(o)) {
                    f.type = arrow_type::timestamp;
                    f.unit = string("us");
                    f.timezone = string("UTC");
                    return;
                }
                switch (o->kind) {
                    case ValueKind::boolean: f.type = arrow_type::boolean; return;
                    case ValueKind::signed_integer:
                        f.type = o->size == 1 ? arrow_type::int8 : o->size == 2 ? arrow_type::int16 : o->size == 4 ? arrow_type::int32 : arrow_type::int64;
                        return;
                    case ValueKind::unsigned_integer:
                        f.type = o->size == 1 ? arrow_type::uint8 : o->size == 2 ? arrow_type::uint16 : o->size == 4 ? arrow_type::uint32 : arrow_type::uint64;
                        return;
                    case ValueKind::floating: f.type = o->size == 4 ? arrow_type::float32 : arrow_type::float64; return;
                    case ValueKind::string: case ValueKind::text: f.type = arrow_type::utf8; return;
                    case ValueKind::enumeration:
                        if (e && e->names_count) {
                            f.type = arrow_type::utf8;
                            c.text_enum = true;
                        } else {
                            f.type = arrow_type::int64;
                        }
                        return;
                    case ValueKind::sequence: case ValueKind::set: case ValueKind::fixed: {
                        if (o->bytes) {
                            f.type = o->kind == ValueKind::fixed ? arrow_type::fixed_size_binary : arrow_type::binary;
                            f.byte_width = o->kind == ValueKind::fixed ? int32_t(o->fixed_count) : 0;
                            return;
                        }
                        f.type = o->kind == ValueKind::fixed ? arrow_type::fixed_size_list : arrow_type::list;
                        f.list_size = o->kind == ValueKind::fixed ? int32_t(o->fixed_count) : 0;
                        f.children = vector<arrow_field>(1);
                        f.children[0].name = string("item");
                        f.children[0].nullable = false;
                        c.children.resize(1);
                        c.children[0].field = &f.children[0];
                        // a container's element is shaped inside read_elements' call, where it lives (it is
                        // moved into the container after it); a fixed array's first element where it lies (an
                        // array has no read_elements); an array of none has no element to probe: its element
                        // type is shaped without one (null)
                        if (o->kind != ValueKind::fixed) {
                            no_probe(p, f);
                            shape_element(c.children[0], p, o, depth + 1);
                            c.quiet = c.quiet && c.children[0].quiet;
                            return;
                        }
                        const ValueOps* eo = o->inner();
                        void* e0 = p && o->fixed_count ? o->element(p, 0, &eo) : nullptr;
                        shape(c.children[0], e0, eo, nullptr, nullptr, nullptr, depth + 1);   // rules-lint: ok depth <= MaxDepth: the type's levels, 32 at most
                        c.quiet = c.quiet && c.children[0].quiet;
                        return;
                    }
                    case ValueKind::map: {
                        f.type = arrow_type::map;
                        f.children = vector<arrow_field>(1);
                        arrow_field& entries = f.children[0];
                        entries.name = string("entries");
                        entries.type = arrow_type::struct_;
                        entries.nullable = false;
                        entries.children = vector<arrow_field>(2);
                        entries.children[0].name = string("key");
                        entries.children[0].type = arrow_type::utf8;
                        entries.children[0].nullable = false;
                        entries.children[1].name = string("value");
                        c.children.resize(1);
                        c.children[0].field = &entries;
                        c.children[0].children.resize(2);
                        c.children[0].children[0].field = &entries.children[0];
                        c.children[0].children[1].field = &entries.children[1];
                        no_probe(p, f);
                        shape_value(c.children[0].children[1], o, depth + 1);   // rules-lint: ok depth <= MaxDepth: the type's levels, 32 at most
                        c.quiet = c.quiet && !key_runs_code(o->key()) && c.children[0].children[1].quiet;
                        return;
                    }
                    case ValueKind::record: {
                        for (auto* r : open) {
                            if (sgcl::detail::same_ops(r, o)) throw Fail{std::string(f.name.as_string_view()) + ": a type that holds itself"};
                        }
                        no_probe(p, f);
                        const MapperTable* table = table_for(p, o, view, call, scratch_at(frames, o, depth));
                        if (!table) throw Fail{std::string("a type with no view: ") + o->type};
                        f.type = arrow_type::struct_;
                        size_t n = 0;
                        for (const auto& en : *table) n += !(en.flags & sgcl::detail::NoGet);
                        f.children = vector<arrow_field>(n);
                        c.children.resize(n);
                        open.push_back(o);
                        c.quiet = c.quiet && table->plain;
                        size_t k = 0;
                        for (const auto& en : *table) {
                            if (en.flags & sgcl::detail::NoGet) continue;
                            f.children[k].name = string(en.name);
                            f.children[k].nullable = false;
                            c.children[k].field = &f.children[k];
                            Col& child = c.children[k];
                            sgcl::detail::emit_entry(*table, en, p, [&](const void* v, const ValueOps* eo) {   // rules-lint: ok depth <= MaxDepth: the type's levels, 32 at most
                                // a getter's value is a temporary: its shape is read here
                                shape(child, const_cast<void*>(v), eo, table, &en, view_of(table, &en), depth + 1);   // rules-lint: ok depth <= MaxDepth: the type's levels, 32 at most
                                return true;
                            });
                            c.quiet = c.quiet && child.quiet;
                            ++k;
                        }
                        open.pop_back();
                        return;
                    }
                    default:
                        throw Fail{std::string(f.name.as_string_view()) + ": " + o->name + " has no column (a variant, a tuple, a json)"};
                }
            }

            // A container's or record's shape is read from a value: none inside an array of no elements
            static void no_probe(const void* p, const arrow_field& f) {
                if (!p) throw Fail{std::string(f.name.as_string_view()) + ": an array of no elements whose element holds containers or records"};
            }

            // A container's probe: one default element made by the container's own read, and shaped inside that
            // call, where it lives (read_elements moves what it read into the container after the call: a pointer
            // to it kept past the call is left to a moved-from object, and the stack it lay on)
            struct InRead {
                Builder* self;
                Col* child;
                const ValueOps* eo;
                uint32_t depth;
                bool done = false;
                optional<Fail> failure;

                // the element's shape: a Fail kept, not thrown through the container's call
                static bool shape(void* c, void* e) {
                    auto& x = *static_cast<InRead*>(c);
                    x.done = true;
                    try {
                        // a level of the type: shape refuses past MaxDepth (32 levels)
                        x.self->shape(*x.child, e, x.eo, nullptr, nullptr, nullptr, x.depth);
                        return true;
                    } catch (const Fail& f) {
                        x.failure = f;
                        return false;
                    }
                }
            };

            void shape_element(Col& child, void* p, const ValueOps* o, uint32_t depth) {
                InRead x{this, &child, o->inner(), depth};
                o->read_elements(p, &x, [](void* c) -> bool { return !static_cast<InRead*>(c)->done; }, &InRead::shape, nullptr /* no test: the shape's own scratch value, made for this probe alone, no place of the program's held across the call (DESIGN 1568) */);
                if (x.failure) throw *x.failure;
                if (!x.done) throw Fail{"a container whose elements cannot be made"};
            }

            // A map's probe: one default value staged by the map's own table (ValueOps::stage), in a managed block
            // the call holds, so that no key is made: a key made from a probe text refused every map whose key
            // does not read it (an integer's, a bool's, a text type's whose from_text refuses it; DESIGN 1559)
            void shape_value(Col& child, const ValueOps* o, uint32_t depth) {
                tracked_ptr<const void> owner;
                void* v = o->stage(1, owner);
                shape(child, v, o->inner(), nullptr, nullptr, nullptr, depth);   // rules-lint: ok depth <= MaxDepth: the type's levels, 32 at most
            }

            // A null appended: the column and, for a struct, its children too (their lengths the struct's)
            void add_null(Col& c) {
                uint64_t i = c.length++;
                ++c.nulls;
                put_bit(c.validity, i, false);
                const arrow_field& f = *c.field;
                uint32_t w = arrow_width(f);
                switch (f.type) {
                    case arrow_type::boolean: put_bit(c.data, i, false); break;
                    case arrow_type::utf8: case arrow_type::binary: case arrow_type::list: case arrow_type::map: {
                        if (c.offsets.empty()) put<int32_t>(c.offsets, 0);
                        int32_t last;
                        std::memcpy(&last, c.offsets.data() + c.offsets.size() - 4, 4);
                        put<int32_t>(c.offsets, last);
                        break;
                    }
                    case arrow_type::fixed_size_list:
                        for (int32_t k = 0; k < f.list_size; ++k) add_null(c.children[0]);   // rules-lint: ok depth <= MaxDepth: the column's levels, which shape made, 32 at most
                        break;
                    case arrow_type::struct_:
                        for (auto& ch : c.children) add_null(ch);   // rules-lint: ok depth <= MaxDepth: the column's levels, which shape made, 32 at most
                        break;
                    default:
                        c.data.resize(c.data.size() + w, 0);
                        break;
                }
            }

            // A record's entries, a column each: the record found where it was before each entry (a getter of an
            // earlier one, or the walk below it, ran the program's code), a getter's value checked the same way
            // before it is written (it may be a reference into the record)
            void entries(std::vector<Col>& cols, const void* p, const MapperTable& table, uint32_t depth) {
                size_t k = 0;
                for (const auto& en : table) {
                    if (en.flags & sgcl::detail::NoGet) continue;
                    if (k >= cols.size()) throw Fail{"an object of more entries than its type's probe"};
                    Col& child = cols[k++];
                    places.again();
                    const bool through = en.flags & sgcl::detail::GetsThrough;
                    sgcl::detail::emit_entry(table, en, p, [&](const void* v, const ValueOps* eo) {   // depth <= MaxDepth: the value's levels, 32 at most
                        if (through) {
                            places.code();
                            places.again();
                        }
                        add(child, v, eo, depth);   // depth <= MaxDepth: the value's levels, 32 at most
                        return true;
                    });
                    if (through) {
                        places.code();   // the getter's value, destroyed after the callback: its destructor is the program's code
                    }
                }
            }

            // A value appended to its column. p is found where it was by the caller (Places::again); every place
            // inside it kept past the program's code is found again before it is read
            SGCL_INLINE_HOT void add(Col& c, const void* p, const ValueOps* o, uint32_t depth) {
                if (depth > MaxDepth) throw Fail{"values nested past 32 levels"};
                if (o->kind == ValueKind::optional || o->kind == ValueKind::pointer) {
                    add_held(c, p, o, depth);   // depth <= MaxDepth: the value's levels, 32 at most
                    return;
                }
                add_value(c, p, o, depth);   // rules-lint: ok depth <= MaxDepth: the value's levels, 32 at most
            }

            // A program's own sequence of bytes (its count, its data and its iteration the program's code,
            // pitfall 35): each counted, the open places found where they were after its count and after its
            // data, before a byte is read from the block data() gave (DESIGN 1515, round 5); a type core gives
            // no data for (one without resize) through its iteration, inside which what its begin() and iterator
            // do to what holds it is core's limit, as for a program's own sequence's elements
            SGCL_NOINLINE void foreign_bytes(const void* p, const ValueOps* o, std::string& text) {
                if (o->byte_data_checked) {
                    // one block (DESIGN 1564): core's checked read, data() and then size(), the places found again
                    // after each, the bytes copied before the program's code runs again
                    size_t m = 0;
                    const std::byte* d = o->byte_data_checked(p, &m, &places, [](void* c) {
                        auto& x = *static_cast<Places*>(c);
                        x.code();
                        x.again();   // gone: std::logic_error
                        return true;
                    });
                    text.assign(reinterpret_cast<const char*>(d), m);
                    return;
                }
                places.code();
                const size_t n = o->count(p);
                places.again();
                if (n == 0) {
                    return;
                }
                places.code();
                if (o->byte_data) {
                    const char* d = reinterpret_cast<const char*>(o->byte_data(p));
                    places.again();
                    text.assign(d, n);
                    return;
                }
                o->for_each(p, &text, [](void* ctx, const void* e) -> bool {
                    static_cast<std::string*>(ctx)->push_back(char(*static_cast<const std::byte*>(e)));
                    return true;
                });
            }

            // A map's entry's key appended to the entries' column
            void add_key(Col& en, std::string_view key) {
                Col& kc = en.children[0];
                if (kc.data.size() + key.size() > uint64_t(INT32_MAX)) throw Fail{"keys past 2 GB in a column"};
                put_bit(en.validity, en.length++, true);
                put_bit(kc.validity, kc.length++, true);
                if (kc.offsets.empty()) put<int32_t>(kc.offsets, 0);
                kc.data.insert(kc.data.end(), key.begin(), key.end());
                put<int32_t>(kc.offsets, int32_t(kc.data.size()));
            }

            // A list, a set or a map of the library's nodes whose elements may run the program's code (DESIGN 1511,
            // 1514): every element's node held from core's gathering, which runs none of it; a map's keys' texts
            // made after it and its entries put in their order (key_texts); each node asked again, after the
            // places above it are found, before its element is written: one erased meanwhile is passed over, one
            // added is not given; a map's entry whose key is no longer the one gathered (its node taken out, given
            // another key and put back) is passed over as one erased and added again, the order being the gathered
            // keys'; the element being written a mark whose node is asked after the program's code ran, so that one
            // erased by its own code ends the walk before it is read again. Each element costs 40 B of held and a
            // word, a map's entry its key's text too, reserved at once and cut back when the container ends
            SGCL_NOINLINE void held_walk(Col& c, const void* p, const ValueOps* o, uint32_t depth) {
                const size_t base = held.size();
                const size_t wbase = words.size();
                const size_t tbase = texts.size();
                const bool map = o->kind == ValueKind::map;
                const size_t n = o->count(p);   // the library's: no code of the program; room exact, used again by the levels after
                held.reserve(base + n);
                words.reserve(wbase + n);
                if (map) {
                    o->for_each_held_entry(p, this, [](void* x, const void* key, const void* value, const tracked_ptr<const void>& owner) -> bool {   // rules-lint: ok P6: p the container's place, found as it was by the marks above it before each element (places.again); count and the gathering are the library's own, no code of the program
                        auto& b = *static_cast<Builder*>(x);
                        b.held.push_back(HeldEntry{key, value, owner.get(), 0, 0, uint32_t(b.held.size())});
                        b.words.push_back(owner);
                        return true;
                    });
                    key_texts(p, o, base);
                } else {
                    o->for_each_held(p, this, [](void* x, const void* e, const tracked_ptr<const void>& owner) -> bool {
                        auto& b = *static_cast<Builder*>(x);
                        b.held.push_back(HeldEntry{nullptr, e, owner.get(), 0, 0, uint32_t(b.held.size())});
                        b.words.push_back(owner);
                        return true;
                    });
                }
                const ValueOps* vo = o->inner();
                const ValueOps* ko = map ? o->key() : nullptr;
                Col& out = map ? c.children[0].children[1] : c.children[0];
                const size_t end = held.size();
                // one mark for the container, its node the element being written's (null between elements)
                const size_t mark = places.marks.size();
                places.marks.push_back(Mark{p, o, nullptr, HeldNode});
                for (size_t i = base; i < end; ++i) {
                    places.again();
                    const HeldEntry e = held[i];   // a copy: the levels below append to held
                    if (!e.value || !o->held_in(p, e.node)) {
                        continue;   // erased by the program's code meanwhile
                    }
                    if (map) {
                        if (!key_as_gathered(ko, e)) {
                            continue;   // given another key meanwhile: erased and added again
                        }
                        add_key(c.children[0], text_of(e));
                    }
                    places.marks[mark].first = e.node;
                    add(out, e.value, vo, depth + 1);   // depth <= MaxDepth: the value's levels, 32 at most
                    places.marks[mark].first = nullptr;   // a throw above ends the walk with its marks
                }
                places.marks.resize(mark);
                held.resize(base);
                words.resize(wbase);
                texts.resize(tbase);
            }

            // The texts of a map's keys gathered from base on, and its entries put in their order, equal texts in
            // the map's: a string key's characters copied into texts (nothing of the program's runs between the
            // gathering and the copy), an integer's and a bool's text made into texts, a text type's by its
            // to_text, the program's code, each node asked first (an entry an earlier key's to_text erased gets no
            // text and is passed over); already in that order (a sorted map of strings), nothing is moved
            void key_texts(const void* p, const ValueOps* o, size_t base) {
                const ValueOps* ko = o->key();
                // a key's text and the texts made lie under 2 GB, as the key column's offsets do (int32)
                auto fits = [](size_t n) {
                    if (n > size_t(INT32_MAX)) throw Fail{"keys past 2 GB in a column"};
                    return uint32_t(n);
                };
                for (size_t i = base; i < held.size(); ++i) {
                    HeldEntry& e = held[i];
                    switch (ko->kind) {
                        case ValueKind::string: {
                            const size_t n = ko->count(e.key);
                            e.at = fits(texts.size());
                            e.size = fits(n);
                            texts.append(reinterpret_cast<const char*>(ko->byte_data(e.key)), n);   // rules-lint: ok P6: a key of the library's string kind: byte_data and count run no code of the program; its node held by the walk's word
                            break;
                        }
                        case ValueKind::signed_integer: case ValueKind::unsigned_integer: {
                            char buf[24];
                            const size_t n = ko->number_text(e.key, buf);
                            e.at = fits(texts.size());
                            e.size = uint32_t(n);
                            texts.append(buf, n);
                            break;
                        }
                        case ValueKind::boolean: {
                            const std::string_view t = ko->get_bool(e.key) ? "true" : "false";   // as core's key text writes one
                            e.at = fits(texts.size());
                            e.size = uint32_t(t.size());
                            texts.append(t);
                            break;
                        }
                        default: {
                            places.again();
                            if (!o->held_in(p, e.node)) {
                                e.value = nullptr;
                                break;
                            }
                            places.code();   // the key's to_text
                            const string t = ko->get_text(e.key);
                            e.at = fits(texts.size());
                            e.size = fits(t.size());
                            texts.append(t.as_string_view());
                            break;
                        }
                    }
                }
                auto before = [this](const HeldEntry& a, const HeldEntry& b) {
                    const int c = text_of(a).compare(text_of(b));
                    return c < 0 || (c == 0 && a.hold < b.hold);
                };
                const auto first = held.begin() + ptrdiff_t(base);
                if (!std::is_sorted(first, held.end(), before)) {
                    std::sort(first, held.end(), before);
                }
            }

            // A value behind optionals: each one's mark held while its value is written. A walk that throws
            // leaves its marks: it ends there
            void add_held(Col& c, const void* p, const ValueOps* o, uint32_t depth) {
                Places::Back back{places, places.marks.size()};
                while (o->kind == ValueKind::optional || o->kind == ValueKind::pointer) {
                    if (o->kind == ValueKind::pointer) {
                        throw Fail{std::string(c.field->name.as_string_view()) + ": a pointer (a graph) has no column"};   // shape refused it before
                    }
                    if (!o->has_value(p)) {
                        add_null(c);
                        return;
                    }
                    places.marks.push_back(Mark{p, o, nullptr, 0});
                    p = o->value(p);
                    o = o->inner();
                }
                add_value(c, p, o, depth);   // depth <= MaxDepth: the value's levels, 32 at most
            }

            // An immutable list's or set's elements inside its own iteration, its version held whole for the walk,
            // so that what the program's code assigns over it leaves the elements walked alive (the version words,
            // named objects with a destructor, out of add_value's frame)
            SGCL_NOINLINE void version_walk(Col& c, const void* p, const ValueOps* o, uint32_t depth) {
                tracked_ptr<const void> version[sgcl::detail::VersionWords];
                (void)o->hold_version(p, version);
                own_walk(c, p, o, depth);   // depth <= MaxDepth: the value's levels, 32 at most
            }

            // A list's or a set's elements inside the container's own iteration, the places above found again
            // before each element: values that run none of the program's code (quiet), an immutable one's held
            // whole (version_walk); a program's own container's iteration is its code (what it does to the
            // container is the type's), a container of std holds plain values alone
            SGCL_NOINLINE void own_walk(Col& c, const void* p, const ValueOps* o, uint32_t depth) {
                struct Ctx {
                    Builder* self;
                    Col* child;
                    const ValueOps* eo;
                    uint32_t depth;
                } ctx{this, &c.children[0], o->inner(), depth};
                // rules-lint: ok P6: the elements run none of the program's code (the column quiet), or are held whole (an immutable container's version), or the container is the program's own, whose iteration is its code (the page's stated limit); a list's or a set's of the library's whose elements run it takes held_walk (add_value)
                o->for_each(p, &ctx, [](void* x, const void* e) -> bool {   // depth <= MaxDepth: the value's levels, 32 at most
                    auto& k = *static_cast<Ctx*>(x);
                    k.self->places.again();
                    k.self->add(*k.child, e, k.eo, k.depth + 1);   // depth <= MaxDepth: the value's levels, 32 at most
                    return true;
                });
            }

            // A value that is present, appended to its column
            void add_value(Col& c, const void* p, const ValueOps* o, uint32_t depth) {
                uint64_t i = c.length++;
                put_bit(c.validity, i, true);
                const arrow_field& f = *c.field;
                if (is_datetime(o)) {
                    put<int64_t>(c.data, static_cast<const time::datetime*>(p)->unix_micro());
                    return;
                }
                switch (f.type) {
                    case arrow_type::boolean: put_bit(c.data, i, o->get_bool(p)); return;
                    case arrow_type::int8: put<int8_t>(c.data, int8_t(o->get_int(p))); return;
                    case arrow_type::int16: put<int16_t>(c.data, int16_t(o->get_int(p))); return;
                    case arrow_type::int32: put<int32_t>(c.data, int32_t(o->get_int(p))); return;
                    case arrow_type::int64: put<int64_t>(c.data, o->get_int(p)); return;
                    case arrow_type::uint8: put<uint8_t>(c.data, uint8_t(o->get_uint(p))); return;
                    case arrow_type::uint16: put<uint16_t>(c.data, uint16_t(o->get_uint(p))); return;
                    case arrow_type::uint32: put<uint32_t>(c.data, uint32_t(o->get_uint(p))); return;
                    case arrow_type::uint64: put<uint64_t>(c.data, o->get_uint(p)); return;
                    case arrow_type::float32: put<float>(c.data, float(o->get_double(p))); return;
                    case arrow_type::float64: put<double>(c.data, o->get_double(p)); return;
                    case arrow_type::utf8: case arrow_type::binary: {
                        std::string text;
                        if (o->bytes && !o->own_iteration) [[unlikely]] {
                            foreign_bytes(p, o, text);   // a program's own byte sequence: its code
                        } else if (o->bytes && o->byte_data) {
                            text.assign(reinterpret_cast<const char*>(o->byte_data(p)), o->count(p));   // the library's or std's block: no code of the program (DESIGN 1564)
                        } else if (o->bytes) {
                            o->for_each(p, &text, [](void* ctx, const void* e) -> bool {
                                static_cast<std::string*>(ctx)->push_back(char(*static_cast<const std::byte*>(e)));
                                return true;
                            });
                        } else if (o->kind == ValueKind::string) {
                            text = std::string(o->get_text(p).as_string_view());
                        } else {
                            // a text type's to_text is the program's code; nothing of p is read after it
                            const int status = sgcl::detail::value_text(p, o, c.t, c.e, text, false, c.view);
                            places.code();
                            if (status != sgcl::detail::TextDone) {
                                throw Fail{std::string(f.name.as_string_view()) + ": a value with no text"};
                            }
                        }
                        if (c.offsets.empty()) put<int32_t>(c.offsets, 0);
                        if (c.data.size() + text.size() > uint64_t(INT32_MAX)) throw Fail{std::string(f.name.as_string_view()) + ": texts past 2 GB in a column"};
                        c.data.insert(c.data.end(), text.begin(), text.end());
                        put<int32_t>(c.offsets, int32_t(c.data.size()));
                        return;
                    }
                    case arrow_type::fixed_size_binary: {
                        const ValueOps* eo = nullptr;
                        for (size_t k = 0; k < o->fixed_count; ++k) {
                            c.data.push_back(uint8_t(*static_cast<const std::byte*>(o->element_of(p, k, &eo))));
                        }
                        return;
                    }
                    case arrow_type::list: case arrow_type::fixed_size_list: {
                        if (f.type == arrow_type::list && c.offsets.empty()) put<int32_t>(c.offsets, 0);
                        if (o->element_of) {
                            // a fixed array's, a vector's or a deque's elements by their index, each found after the
                            // program's code below the one before it ran; a container that changed its count or
                            // moved its elements meanwhile ends the walk (DESIGN 1514). A fixed array lies in its
                            // holder: found where it is when the holder is
                            const size_t n = o->kind == ValueKind::fixed ? o->fixed_count : o->count(p);
                            const bool marked = o->kind != ValueKind::fixed && n;
                            if (marked) {
                                const ValueOps* eo = nullptr;
                                places.marks.push_back(Mark{p, o, o->element_of(p, 0, &eo), n});
                            }
                            for (size_t k = 0; k < n; ++k) {   // rules-lint: ok P6: n and the first element are the container's mark, checked by places.again after the program's code ran (DESIGN 1514)
                                places.again();
                                const ValueOps* eo = nullptr;
                                const void* e = o->element_of(p, k, &eo);
                                add(c.children[0], e, eo, depth + 1);   // rules-lint: ok depth <= MaxDepth: the value's levels, 32 at most
                            }
                            if (marked) {
                                places.marks.resize(places.marks.size() - 1);   // a throw above ends the walk with its marks
                            }
                        } else if (!c.children[0].quiet && o->element_hold == ElementHold::node && o->for_each_held) {
                            // a list's or a set's of the library's whose elements may run the program's code: each
                            // element's node held (held_walk)
                            held_walk(c, p, o, depth);   // depth <= MaxDepth: the value's levels, 32 at most
                        } else if (o->element_hold == ElementHold::version) {
                            version_walk(c, p, o, depth);   // depth <= MaxDepth: the value's levels, 32 at most
                        } else {
                            own_walk(c, p, o, depth);   // depth <= MaxDepth: the value's levels, 32 at most
                        }
                        if (f.type == arrow_type::list) {
                            if (c.children[0].length > uint64_t(INT32_MAX)) throw Fail{std::string(f.name.as_string_view()) + ": items past 2^31 in a list column"};
                            put<int32_t>(c.offsets, int32_t(c.children[0].length));
                        }
                        return;
                    }
                    case arrow_type::map: {
                        // the entries in the order of their keys' texts (equal texts in the map's order). A map whose
                        // keys and values run none of the program's code by core's sorted_plain iteration (DESIGN
                        // 1511): its places are kept across fn, which is safe only because this branch's condition
                        // holds (a key that runs no code, a plain value or a quiet column). A map of the library's nodes whose key's
                        // text the walk can make (a string, an integer, a bool, a text type) by held_walk: each
                        // entry's node held, the entry being written found erased after the program's code ran.
                        // Every other map by core's key order, EntryOrder::sorted (package 1511): an immutable map's
                        // version held whole, a program's own map found again by its keys (or its entries copied),
                        // a map of the library's whose key has a JSON form held entry by entry; there the entry
                        // being written, erased by its own value's code, is not seen (core gives the walk no
                        // hold of it)
                        if (c.offsets.empty()) put<int32_t>(c.offsets, 0);
                        Col& entries = c.children[0];
                        const bool key_code = o->key && key_runs_code(o->key());
                        if (!key_code && (plain_value(o->inner()) || entries.children[1].quiet)) {
                            struct Plain {
                                Builder* self;
                                Col* entries;
                                const ValueOps* vo;
                                uint32_t depth;
                            } pc{this, &entries, o->inner(), depth};
                            o->for_each_entry_in(p, &pc, [](void* x, std::string_view key, const void* v) -> bool {   // depth <= MaxDepth: the value's levels, 32 at most
                                auto& k = *static_cast<Plain*>(x);
                                k.self->add_key(*k.entries, key);
                                k.self->add(k.entries->children[1], v, k.vo, k.depth + 1);   // depth <= MaxDepth: the value's levels, 32 at most
                                return true;
                            }, sgcl::detail::EntryOrder::sorted_plain);
                            put<int32_t>(c.offsets, int32_t(entries.length));
                            return;
                        }
                        if (o->element_hold == ElementHold::node && o->for_each_held_entry && held_key(o->key())) {
                            held_walk(c, p, o, depth);   // depth <= MaxDepth: the value's levels, 32 at most
                            put<int32_t>(c.offsets, int32_t(entries.length));
                            return;
                        }
                        struct Ctx {
                            Builder* self;
                            Col* entries;
                            const ValueOps* vo;
                            uint32_t depth;
                            bool key_code;   // a key whose text is the program's code: every key's made before the first entry
                        } ctx{this, &entries, o->inner(), depth, key_code};
                        o->for_each_entry_in(p, &ctx, [](void* x, std::string_view key, const void* v) -> bool {   // depth <= MaxDepth: the value's levels, 32 at most
                            auto& k = *static_cast<Ctx*>(x);
                            if (k.key_code) {
                                k.self->places.code();
                            }
                            k.self->places.again();
                            k.self->add_key(*k.entries, key);
                            k.self->add(k.entries->children[1], v, k.vo, k.depth + 1);   // depth <= MaxDepth: the value's levels, 32 at most
                            return true;
                        }, sgcl::detail::EntryOrder::sorted);
                        put<int32_t>(c.offsets, int32_t(entries.length));
                        return;
                    }
                    case arrow_type::struct_: {
                        const MapperTable* table = table_for(p, o, c.view, call, scratch_at(frames, o, depth));
                        if (o->per_object) {
                            // its describe is the program's code, run on this object
                            places.code();
                            places.again();
                        }
                        entries(c.children, p, *table, depth + 1);   // rules-lint: ok P6: a describe of this object counted as the program's code and the marks checked (places.again) before p is read
                        return;
                    }
                    default:
                        throw Fail{std::string(f.name.as_string_view()) + ": a value this column does not hold"};
                }
            }
        };

        // A column made into nodes of the batch, depth first
        void finish(Col& c, BatchData& d, int64_t parent) {
            struct Item {
                Col* col;
                int64_t parent;
            };
            std::vector<Item> stack{{&c, parent}};
            while (!stack.empty()) {
                Item it = stack.back();
                stack.pop_back();
                Col& col = *it.col;
                ArrowNode n;
                n.field = col.field;
                n.length = col.length;
                n.nulls = col.nulls;
                auto own = [&](std::vector<uint8_t>& v) {
                    ArrowBuf b = arrow_keep(d, v.data(), v.size());
                    std::vector<uint8_t>().swap(v);
                    return b;
                };
                if (col.nulls) {
                    n.validity = own(col.validity);
                }
                const arrow_field& f = *col.field;
                if (f.type == arrow_type::utf8 || f.type == arrow_type::binary) {
                    if (col.offsets.empty()) put<int32_t>(col.offsets, 0);
                    n.b1 = own(col.offsets);
                    n.b2 = own(col.data);
                } else if (f.type == arrow_type::list || f.type == arrow_type::map) {
                    if (col.offsets.empty()) put<int32_t>(col.offsets, 0);
                    n.b1 = own(col.offsets);
                } else if (f.type != arrow_type::struct_ && f.type != arrow_type::fixed_size_list) {
                    n.b1 = own(col.data);
                }
                uint32_t index = uint32_t(d.nodes.size());
                d.nodes.push_back(std::move(n));
                if (it.parent < 0) {
                    d.roots.push_back(index);
                } else {
                    d.nodes[size_t(it.parent)].children.push_back(index);
                }
                for (size_t k = col.children.size(); k-- > 0;) {
                    stack.push_back({&col.children[k], int64_t(index)});
                }
            }
        }
    }

    expected<record_batch, error> arrow_batch_of(const RowsHeld& rows, size_t stride, const ValueOps* ops, CallView view, const void* probe) {
        tracked_ptr<SchemaData> schema = make_tracked<SchemaData>();
        tracked_ptr<BatchData> batch = ArrowAccess::new_batch();
        const size_t count = rows.size;
        try {
            if (ops->kind != ValueKind::record) {
                throw Fail{"a batch of values that are no records"};
            }
            Builder b{view, {}, {}, {}, {}, {}, {}};
            b.places.rows = &rows;
            b.places.walk = rows.walk;
            field_list scratch;
            const MapperTable* table = table_for(probe, ops, nullptr, view, &scratch);
            if (!table) {
                throw Fail{std::string("a type with no view: ") + ops->type};
            }
            size_t n = 0;
            for (const auto& en : *table) n += !(en.flags & sgcl::detail::NoGet);
            schema->fields = vector<arrow_field>(n);
            std::vector<Col> cols(n);
            b.open.push_back(ops);
            size_t k = 0;
            for (const auto& en : *table) {
                if (en.flags & sgcl::detail::NoGet) continue;
                schema->fields[k].name = string(en.name);
                schema->fields[k].nullable = false;
                cols[k].field = &schema->fields[k];
                Col& col = cols[k];
                sgcl::detail::emit_entry(*table, en, probe, [&](const void* v, const ValueOps* eo) {
                    b.shape(col, const_cast<void*>(v), eo, table, &en, view_of(table, &en), 1);
                    return true;
                });
                ++k;
            }
            // the program's range is the walk's open container: its data and its size read again before the first
            // row (the probe's getters are the program's code too) and after each row, and wherever the walk finds
            // its places again; a change throws std::logic_error (DESIGN 1514, 1520)
            rows.check();
            for (size_t r = 0; r < count; ++r) {
                const void* row = static_cast<const char*>(rows.data) + r * stride;   // rules-lint: ok P6: the program's range read again (rows.check) before the first row and after each, a change throws (DESIGN 1514, 1520)
                field_list rs;
                const MapperTable* t = table_for(row, ops, nullptr, view, &rs);
                if (ops->per_object) {
                    b.places.code();
                    b.places.again();
                }
                b.entries(cols, row, *t, 1);
                b.places.again();   // the range read again where the row ran the program's code
            }
            batch->schema = static_pointer_cast<const SchemaData>(schema);
            batch->rows = count;
            for (auto& c : cols) {
                finish(c, *batch, -1);
            }
            for (const auto& o : batch->owned) {
                batch->held_bytes += o.size();   // the buffers made of the values (nothing compressed)
            }
        } catch (const Fail& f) {
            return unexpected<error>(make_error(error::reason::type_mismatch, {}, {}, f.why));
        }
        return ArrowAccess::batch(batch);
    }

    namespace {
        struct Filler {
            const BatchData& d;
            CallView call;
            tracked_ptr<const BatchData> batch;
            ArrowRowPlan& plan;
            // the open optionals of the value filled: a setter or a from_text that empties one whose value is being
            // filled ends the row (DESIGN 1514, 1520). An object a pointer leads to lies where it was made; the
            // value filled is a local of the caller's
            Places places;

            [[noreturn]] void wrong(const ArrowNode& n, const char* why) {
                throw Fail{std::string(n.field->name.as_string_view()) + ": " + why};
            }

            // A bytes column into the program's own block of bytes (its resize, data() and size() its code): core's
            // checked one-call copy, set at once, the places above found again after each of its three calls and
            // before the copy (DESIGN 1564); a resize that leaves fewer bytes than the column's is refused, nothing
            // copied
            SGCL_NOINLINE void own_bytes_checked(const ArrowNode& n, void* p, const ValueOps* o, std::string_view raw) {
                places.code();
                const bool ok = o->assign_bytes_checked(p, reinterpret_cast<const uint8_t*>(raw.data()), raw.size(), this, [](void* c) {
                    auto& x = *static_cast<Filler*>(c);
                    x.places.code();
                    x.places.again();   // gone: std::logic_error
                    return true;
                });
                places.code();
                if (!ok) [[unlikely]] {
                    wrong(n, "bytes past what the field's type holds (its resize left fewer)");
                }
            }

            // A bytes column into a sequence of bytes of the program's own that core sets by no checked copy: core's
            // read_elements, the program's clear and then its push_back a byte at a time, the places above found again
            // in each call of core's more (after the clear, after each byte, the last before a container not filled in
            // place is assigned; DESIGN 1515, round 3)
            SGCL_NOINLINE void own_bytes(void* p, const ValueOps* o, std::string_view raw) {
                struct Ctx {
                    Filler* self;
                    const char* at;   // the column's bytes of the row, read for this call alone
                    size_t left;
                } ctx{this, raw.data(), raw.size()};
                places.code();
                (void)o->read_elements(p, &ctx, [](void* c) -> bool {
                    auto& x = *static_cast<Ctx*>(c);
                    x.self->places.code();
                    x.self->places.again();
                    return x.left > 0;
                }, [](void* c, void* e) -> bool {
                    auto& x = *static_cast<Ctx*>(c);
                    *static_cast<std::byte*>(e) = std::byte(*x.at++);
                    --x.left;
                    return true;
                }, [](void* c) -> bool {
                    // core's test after the program's code no more() follows (its
                    // sequence built apart or gathered; DESIGN 1568)
                    auto& x = *static_cast<Ctx*>(c);
                    x.self->places.code();
                    x.self->places.again();
                    return true;
                });
                places.code();
            }

            SGCL_INLINE_HOT void value(void* p, const ValueOps* o, const MapperTable* t, const MapperEntry* e, const MapperTable* view, uint32_t node, uint64_t row, uint32_t depth) {
                if (depth > MaxDepth) throw Fail{"values nested past 32 levels"};
                const ArrowNode& n = d.nodes[node];
                bool valid = row < n.length && (!n.validity.n || ((n.validity.p[row / 8] >> (row % 8)) & 1));
                if (o->kind == ValueKind::optional || o->kind == ValueKind::pointer) {
                    value_held(p, o, t, e, view, node, row, depth, valid);   // depth <= MaxDepth: the type's levels the batch fills, 32 at most
                    return;
                }
                value_present(p, o, t, e, view, node, row, depth, valid);   // rules-lint: ok depth <= MaxDepth: the type's levels the batch fills, 32 at most
            }

            // A value behind optionals or pointers: each optional's mark held while its value is filled. A fill
            // that throws leaves its marks: the row ends there
            void value_held(void* p, const ValueOps* o, const MapperTable* t, const MapperEntry* e, const MapperTable* view, uint32_t node, uint64_t row, uint32_t depth,
                            bool valid) {
                Places::Back back{places, places.marks.size()};
                while (o->kind == ValueKind::optional || o->kind == ValueKind::pointer) {
                    if (!valid) {
                        o->reset(p);
                        return;
                    }
                    void* inner = o->emplace(p);
                    if (o->kind == ValueKind::optional) {
                        places.marks.push_back(Mark{p, o, nullptr, 0});
                    }
                    p = inner;
                    o = o->inner();
                }
                value_present(p, o, t, e, view, node, row, depth, valid);   // depth <= MaxDepth: the type's levels the batch fills, 32 at most
            }

            // A value that is no optional or pointer, filled from its column
            void value_present(void* p, const ValueOps* o, const MapperTable* t, const MapperEntry* e, const MapperTable* view, uint32_t node, uint64_t row, uint32_t depth,
                          bool valid) {
                const ArrowNode& n = d.nodes[node];
                const arrow_field& f = *n.field;
                if (!valid) {
                    return;   // a null into a value that has none: its default stays
                }
                auto ints = [&]() -> int64_t {
                    auto get = [&](auto tag) {
                        using T = decltype(tag);
                        T v;
                        std::memcpy(&v, n.b1.p + row * sizeof(T), sizeof(T));
                        return int64_t(v);
                    };
                    switch (f.dictionary ? arrow_type::null : f.type) {
                        case arrow_type::int8: return get(int8_t());
                        case arrow_type::uint8: return get(uint8_t());
                        case arrow_type::int16: return get(int16_t());
                        case arrow_type::uint16: return get(uint16_t());
                        case arrow_type::int32: case arrow_type::date32: case arrow_type::time32: return get(int32_t());
                        case arrow_type::uint32: return get(uint32_t());
                        case arrow_type::int64: case arrow_type::uint64: case arrow_type::date64: case arrow_type::time64: case arrow_type::timestamp:
                        case arrow_type::duration: return get(int64_t());
                        default: wrong(n, "an integer column expected");
                    }
                };
                if (is_datetime(o)) {
                    int64_t v = ints();
                    auto& dt = *static_cast<time::datetime*>(p);
                    if (f.type == arrow_type::date32) {
                        dt = time::datetime::from_unix(v * 86400, time::zone::utc());
                    } else if (f.type == arrow_type::date64) {
                        dt = time::datetime::from_unix_milli(v, time::zone::utc());
                    } else if (f.type == arrow_type::timestamp) {
                        std::string_view u = f.unit.as_string_view();
                        dt = u == "s" ? time::datetime::from_unix(v, time::zone::utc()) : u == "ms" ? time::datetime::from_unix_milli(v, time::zone::utc())
                           : u == "ns" ? time::datetime::from_unix_nano(v, time::zone::utc()) : time::datetime::from_unix_micro(v, time::zone::utc());
                    } else {
                        wrong(n, "a timestamp or date column expected");
                    }
                    return;
                }
                switch (o->kind) {
                    case ValueKind::boolean:
                        if (f.type != arrow_type::boolean) wrong(n, "a boolean column expected");
                        o->set_bool(p, (n.b1.p[row / 8] >> (row % 8)) & 1);
                        return;
                    case ValueKind::signed_integer: case ValueKind::unsigned_integer: case ValueKind::enumeration: {
                        if (f.type == arrow_type::utf8 && o->kind == ValueKind::enumeration) break;
                        int64_t v = ints();
                        bool ok = o->kind == ValueKind::unsigned_integer ? (v >= 0 && o->set_uint(p, uint64_t(v))) : o->set_int(p, v);
                        if (!ok) wrong(n, "a value past the field's range");
                        return;
                    }
                    case ValueKind::floating: {
                        double v;
                        if (f.type == arrow_type::float64) std::memcpy(&v, n.b1.p + row * 8, 8);
                        else if (f.type == arrow_type::float32) {
                            float x;
                            std::memcpy(&x, n.b1.p + row * 4, 4);
                            v = x;
                        } else v = double(ints());
                        o->set_double(p, v);
                        return;
                    }
                    default: break;
                }
                switch (o->kind) {
                    case ValueKind::string: case ValueKind::text: case ValueKind::enumeration: {
                        if (f.type != arrow_type::utf8 && f.type != arrow_type::large_utf8 && f.type != arrow_type::utf8_view) wrong(n, "a text column expected");
                        auto text = text_at(n, row);
                        const int status = sgcl::detail::set_value_text(p, o, t, e, text, view);
                        if (o->kind == ValueKind::text) {
                            places.code();   // its from_text, the program's code
                        }
                        if (status != sgcl::detail::TextDone) wrong(n, "a text the field does not take");
                        return;
                    }
                    case ValueKind::sequence: case ValueKind::set: case ValueKind::fixed: {
                        if (o->bytes) {
                            auto raw = text_at(n, row);
                            if (o->kind == ValueKind::fixed) {
                                if (raw.size() != o->fixed_count) wrong(n, "bytes of another count than the field's array");
                                for (size_t k = 0; k < raw.size(); ++k) {
                                    const ValueOps* eo = nullptr;
                                    *static_cast<std::byte*>(o->element(p, k, &eo)) = std::byte(raw[k]);
                                }
                            } else if (o->assign_bytes && o->own_iteration) {
                                // a library's or std's block: at once, no code of the program; a program's own one by
                                // core's checked copy below (DESIGN 1564)
                                o->assign_bytes(p, reinterpret_cast<const uint8_t*>(raw.data()), raw.size());
                            } else if (o->assign_bytes_checked) {
                                own_bytes_checked(n, p, o, raw);
                            } else if (o->assign_bytes) {
                                own_bytes(p, o, raw);
                            } else {
                                wrong(n, "bytes into a container that takes none");
                            }
                            return;
                        }
                        auto [a, b] = range_of(n, row);
                        uint32_t child = n.children.empty() ? UINT32_MAX : n.children[0];
                        if (child == UINT32_MAX) wrong(n, "a list column expected");
                        if (o->kind == ValueKind::fixed) {
                            if (b - a != o->fixed_count) wrong(n, "a list of another count than the field's array");
                            for (uint64_t k = a; k < b; ++k) {
                                places.again();
                                const ValueOps* eo = nullptr;
                                value(o->element(p, size_t(k - a), &eo), eo, nullptr, nullptr, nullptr, child, k, depth + 1);   // rules-lint: ok depth <= MaxDepth: the type's levels the batch fills, 32 at most
                            }
                            return;
                        }
                        struct Ctx {
                            Filler* self;
                            const ValueOps* eo;
                            uint32_t child;
                            uint64_t at, end;
                            uint32_t depth;
                            optional<Fail> failure;
                            bool program;   // a program's own container: its clear and adds its code
                        } ctx{this, o->inner(), child, a, b, depth, nullopt, !o->own_iteration};
                        o->read_elements(p, &ctx, [](void* c) -> bool {
                            auto& x = *static_cast<Ctx*>(c);
                            if (x.program) [[unlikely]] {
                                // in place, core's more() follows the program's
                                // clear and each of its adds: the places above
                                // found again before core touches the container
                                // (gone: logic_error; DESIGN 1568)
                                x.self->places.code();
                                x.self->places.again();
                            }
                            return !x.failure && x.at < x.end;
                        }, [](void* c, void* el) -> bool {   // depth <= MaxDepth: the type's levels the batch fills, 32 at most
                            auto& x = *static_cast<Ctx*>(c);
                            try {
                                x.self->value(el, x.eo, nullptr, nullptr, nullptr, x.child, x.at++, x.depth + 1);   // depth <= MaxDepth: the type's levels the batch fills, 32 at most
                            } catch (const Fail& f) {
                                x.failure = f;
                                return false;
                            }
                            // core appends the element to the container next: the places above it found again
                            // first (the element's code may have emptied the container's holder)
                            x.self->places.again();
                            return true;
                        }, o->own_iteration ? nullptr : +[](void* c) -> bool {
                            // a program's own container: core's test after its code
                            // that no more() follows (built apart or gathered; DESIGN
                            // 1568), the places above found again (gone: logic_error)
                            auto& x = *static_cast<Ctx*>(c);
                            x.self->places.code();
                            x.self->places.again();
                            return true;
                        });
                        if (ctx.failure) throw *ctx.failure;
                        return;
                    }
                    case ValueKind::map: {
                        if (f.type != arrow_type::map) wrong(n, "a map column expected");
                        auto [a, b] = range_of(n, row);
                        const ArrowNode& entries = d.nodes[n.children[0]];
                        struct Ctx {
                            Filler* self;
                            const ArrowNode* keys;
                            uint32_t values;
                            const ValueOps* vo;
                            uint64_t at, end;
                            uint32_t depth;
                            std::string key;
                            optional<Fail> failure;
                            bool key_code;   // the key made from its text by the program's code (from_text), before its value
                        } ctx{this, &d.nodes[entries.children[0]], entries.children[1], o->inner(), a, b, depth, {}, nullopt, o->key && key_runs_code(o->key())};
                        auto status = o->read_entries(p, &ctx, [](void* c, std::string_view& key) -> bool {
                            auto& x = *static_cast<Ctx*>(c);
                            if (x.failure || x.at >= x.end) return false;
                            try {
                                x.key = std::string(x.self->text_at(*x.keys, x.at));
                            } catch (const Fail& f) {
                                x.failure = f;
                                return false;
                            }
                            key = x.key;
                            return true;
                        }, [](void* c, void* v) -> bool {   // depth <= MaxDepth: the type's levels the batch fills, 32 at most
                            auto& x = *static_cast<Ctx*>(c);
                            if (x.key_code) {
                                x.self->places.code();
                            }
                            try {
                                x.self->value(v, x.vo, nullptr, nullptr, nullptr, x.values, x.at++, x.depth + 1);   // depth <= MaxDepth: the type's levels the batch fills, 32 at most
                            } catch (const Fail& f) {
                                x.failure = f;
                                return false;
                            }
                            // core puts the entry into its map and assigns the map at the end: the places above it
                            // found again first (the key's or the value's code may have emptied the map's holder)
                            x.self->places.again();
                            return true;
                        });
                        if (ctx.failure) throw *ctx.failure;
                        if (status != sgcl::detail::EntryStatus::done) wrong(n, "a key the map's key type does not take");
                        return;
                    }
                    case ValueKind::record: {
                        if (f.type != arrow_type::struct_) wrong(n, "a struct column expected");
                        const MapperTable* table = table_for(p, o, view, call, plan_scratch(plan, o, depth));
                        if (!table) wrong(n, "a type with no view");
                        if (o->per_object) {
                            places.code();   // its describe, run on this object
                            places.again();
                        }
                        fill(*table, p, node, n.children, row, depth + 1);   // rules-lint: ok P6: a describe of this object counted as the program's code and the marks checked (places.again) before p is read
                        return;
                    }
                    case ValueKind::json: {
                        auto j = ArrowAccess::column(batch, node).to_json(row);
                        if (!j) throw Fail{std::string(f.name.as_string_view()) + ": " + std::string(j.error().message().as_string_view())};
                        *static_cast<encoding::json*>(p) = std::move(*j);
                        return;
                    }
                    default:
                        wrong(n, "a field no column fills");
                }
            }

            // The level of a struct node's children (node UINT32_MAX: the batch's columns), made the first time
            size_t level(uint32_t node, span<const uint32_t> columns) {
                if (plan.level_of.empty()) {
                    plan.level_of.assign(d.nodes.size() + 1, -1);
                }
                int32_t& at = plan.level_of[node == UINT32_MAX ? 0 : size_t(node) + 1];
                if (at < 0) {
                    ArrowRowPlan::Level l;
                    l.names.reserve(columns.size());
                    for (uint32_t c : columns) {
                        l.names.emplace_back(d.nodes[c].field->name.as_string_view(), c);
                    }
                    std::stable_sort(l.names.begin(), l.names.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
                    at = int32_t(plan.levels.size());
                    plan.levels.push_back(std::move(l));
                }
                return size_t(at);
            }

            // The column of a level's k-th entry: the one matched for an earlier row when the name is
            // the same, else found among the level's names (the last of a name, as the batch lists them)
            uint32_t column_of(size_t li, size_t k, std::string_view name) {
                ArrowRowPlan::Level& l = plan.levels[li];
                if (k >= l.matches.size()) {
                    l.matches.resize(k + 1);
                }
                ArrowRowPlan::Match& m = l.matches[k];
                if (m.known && (m.column != UINT32_MAX ? d.nodes[m.column].field->name.as_string_view() == name : m.missing == name)) {
                    return m.column;
                }
                auto it = std::upper_bound(l.names.begin(), l.names.end(), name, [](std::string_view a, const auto& b) { return a < b.first; });
                m.column = it != l.names.begin() && std::prev(it)->first == name ? std::prev(it)->second : UINT32_MAX;
                m.missing = m.column == UINT32_MAX ? std::string(name) : std::string();
                m.known = true;
                return m.column;
            }

            // A record's entries from the columns of their names (the level's: node's children, or the batch's columns)
            void fill(const MapperTable& table, void* object, uint32_t node, span<const uint32_t> columns, uint64_t row, uint32_t depth) {
                size_t li = level(node, columns);
                size_t k = 0;
                for (const auto& en : table) {
                    size_t entry = k++;
                    if (en.flags & sgcl::detail::NoSet) continue;
                    uint32_t found = column_of(li, entry, en.name);   // the level's reference not held across value()
                    if (found == UINT32_MAX) continue;
                    std::string refused;
                    optional<Fail> failure;
                    places.again();
                    const bool through = en.flags & sgcl::detail::SetsThrough;
                    int r = sgcl::detail::fill_entry(table, en, object, [&](void* v, const ValueOps* eo) -> bool {
                        try {
                            value(v, eo, &table, &en, view_of(&table, &en), found, row, depth);
                        } catch (const Fail& f) {
                            failure = f;
                            return false;
                        }
                        if (through) {
                            places.again();   // the setter is called on object next
                        }
                        return true;
                    }, refused);
                    if (through) {
                        places.code();   // the setter
                    }
                    if (failure) throw *failure;
                    if (r == sgcl::detail::SetRefused) throw Fail{std::string(en.name) + ": " + (refused.empty() ? std::string("the value was refused") : refused)};
                }
            }

            std::string_view text_at(const ArrowNode& n, uint64_t row) {
                const arrow_field& f = *n.field;
                auto off = [&](uint64_t i) -> int64_t {
                    if (f.type == arrow_type::large_utf8 || f.type == arrow_type::large_binary) {
                        int64_t v;
                        std::memcpy(&v, n.b1.p + i * 8, 8);
                        return v;
                    }
                    int32_t v;
                    std::memcpy(&v, n.b1.p + i * 4, 4);
                    return v;
                };
                switch (f.type) {
                    case arrow_type::utf8: case arrow_type::binary: case arrow_type::large_utf8: case arrow_type::large_binary: {
                        int64_t a = off(row), b = off(row + 1);
                        if (a < 0 || b < a || uint64_t(b) > n.b2.n) wrong(n, "an offset past its data");
                        return std::string_view(reinterpret_cast<const char*>(n.b2.p) + a, size_t(b - a));
                    }
                    case arrow_type::fixed_size_binary:
                        return std::string_view(reinterpret_cast<const char*>(n.b1.p) + row * uint64_t(f.byte_width), size_t(f.byte_width));
                    case arrow_type::utf8_view: case arrow_type::binary_view: {
                        int32_t len;
                        std::memcpy(&len, n.b1.p + row * 16, 4);
                        if (len <= 12) return std::string_view(reinterpret_cast<const char*>(n.b1.p) + row * 16 + 4, size_t(std::max(len, 0)));
                        int32_t buf, at;
                        std::memcpy(&buf, n.b1.p + row * 16 + 8, 4);
                        std::memcpy(&at, n.b1.p + row * 16 + 12, 4);
                        return std::string_view(reinterpret_cast<const char*>(n.variadic[size_t(buf)].p) + at, size_t(len));
                    }
                    default: wrong(n, "a text or binary column expected");
                }
            }

            pair<uint64_t, uint64_t> range_of(const ArrowNode& n, uint64_t row) {
                const arrow_field& f = *n.field;
                uint64_t limit = n.children.empty() ? 0 : d.nodes[n.children[0]].length;
                int64_t a = 0, b = 0;
                auto i32 = [&](const ArrowBuf& x, uint64_t i) { int32_t v; std::memcpy(&v, x.p + i * 4, 4); return int64_t(v); };
                auto i64 = [&](const ArrowBuf& x, uint64_t i) { int64_t v; std::memcpy(&v, x.p + i * 8, 8); return v; };
                switch (f.type) {
                    case arrow_type::list: case arrow_type::map: a = i32(n.b1, row); b = i32(n.b1, row + 1); break;
                    case arrow_type::large_list: a = i64(n.b1, row); b = i64(n.b1, row + 1); break;
                    case arrow_type::list_view: a = i32(n.b1, row); b = a + i32(n.b2, row); break;
                    case arrow_type::large_list_view: {
                        // valid rows alone come here, checked by the column check; the sum taken only
                        // when it fits all the same (as arrow_column::range), else refused below
                        a = i64(n.b1, row);
                        int64_t size = i64(n.b2, row);
                        b = a >= 0 && size >= 0 && size <= INT64_MAX - a ? a + size : -1;
                        break;
                    }
                    case arrow_type::fixed_size_list: a = int64_t(row) * f.list_size; b = a + f.list_size; break;
                    default: wrong(n, "a list column expected");
                }
                if (a < 0 || b < a || uint64_t(b) > limit) wrong(n, "a list's offsets past its items");
                return {uint64_t(a), uint64_t(b)};
            }
        };
    }

    expected<tracked_ptr<ArrowRowPlan>, error> arrow_check_rows(const record_batch& b) {
        if (auto e = arrow_check_all(*ArrowAccess::state(b))) {   // the columns' values, each checked once (record_batch::column)
            return unexpected<error>(*e);
        }
        return make_tracked<ArrowRowPlan>();
    }

    expected<void, error> arrow_fill_row(const record_batch& b, uint64_t row, void* object, const ValueOps* ops, CallView view, const tracked_ptr<ArrowRowPlan>& plan) {
        tracked_ptr<const BatchData> held = ArrowAccess::state(b);
        const BatchData& d = *held;
        // the columns' values checked by arrow_check_rows, once a batch (record_batch::rows_as)
        try {
            if (row >= d.rows) {
                throw Fail{"a row past the batch"};
            }
            field_list scratch;
            const MapperTable* table = table_for(object, ops, nullptr, view, &scratch);
            if (!table) {
                throw Fail{std::string("a type with no view: ") + ops->type};
            }
            Filler f{d, view, held, *plan, {}};
            f.places.walk = "office::record_batch::rows_as";
            f.fill(*table, object, UINT32_MAX, d.roots, row, 1);
        } catch (const Fail& f) {
            return unexpected<error>(make_error(error::reason::type_mismatch, {}, {}, "row " + std::to_string(row) + ": " + f.why));
        }
        return {};
    }
}
