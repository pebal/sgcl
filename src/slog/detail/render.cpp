//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/slog/detail/render.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/value_ops.h>
#include <sgcl/core/field_list.h>
#include <sgcl/core/mapper.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/slog/detail/render.h>
#include <sgcl/core/detail/small_vector.h>
#include <sgcl/encoding/json.h>
#include <sgcl/slog/detail/text.h>
#include <sgcl/slog/detail/value.h>
#include <src/core/detail/stack_guard.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::slog::detail {
    namespace {
        // The thread's two chains, one thread_local so that WalkChains reads
        // both by one look-up: kept, the optionals on the way to the Records
        // being written that are kept at them (render.h), read only by the
        // walks of such Records and by go_text's and json_any's after the
        // program's code ran in them; held, the copies the Record walk is
        // writing (render.h: HeldNode), read only by path_below of a Record
        // marked Held. constinit, two words, trivially destructible
        struct Chains {
            const KeptNode* kept = nullptr;
            const HeldNode* held = nullptr;
        };
        constinit thread_local Chains thread_chains;

        // A value found through an optional (after the last pointer), the
        // optional at base: a Record or an Any kept at it; false: written
        // as any other (a datum, a text)
        SGCL_NOINLINE bool kept_through(Value& v, const ValueOps* ops, const void* base, const ValueOps* base_ops, const ViewLink* views) {
            const MapperTable* t = views ? sgcl::detail::find_view(views, ops) : nullptr;
            if (t && sgcl::detail::writes_value_form(*t)) {
                return false;   // its text, made now
            }
            const bool record = (t && t->count) || (ops->kind == ValueKind::record && (ops->default_view || t));
            if (record) {
                v.kind = Kind::Record;
                v.count = KeptThrough;
            } else {
                switch (ops->kind) {
                    case ValueKind::boolean:
                    case ValueKind::signed_integer:
                    case ValueKind::unsigned_integer:
                    case ValueKind::floating:
                    case ValueKind::string:
                    case ValueKind::text:
                    case ValueKind::enumeration:
                    case ValueKind::record:
                        return false;   // a datum or a text, made now
                    default:
                        v.kind = Kind::Any;   // the walk follows the optional itself
                        v.count = 0;
                }
            }
            v.view = views;
            v.obj.p = base;
            v.obj.ops = base_ops;
            return true;
        }
    }

    bool kept_value(const void* holder, const ValueOps* ops, const void*& p, const ValueOps*& o) noexcept {
        while (ops->kind == ValueKind::optional) {
            if (!ops->has_value(holder)) {
                return false;
            }
            holder = ops->value(holder);
            ops = ops->inner();
        }
        p = holder;
        o = ops;
        return true;
    }

    void kept_push(KeptNode& n) noexcept {
        n.up = thread_chains.kept;
        thread_chains.kept = &n;
    }

    void kept_pop(const KeptNode& n) noexcept {
        thread_chains.kept = n.up;
    }

    bool kept_intact() noexcept {
        // the outermost first: an inner optional lies in what an outer one
        // holds, and is not read once that is gone (the chain is as deep as
        // the program's type nests optionals under Records, at most
        // MaxDepth; the first sixteen on the stack)
        const KeptNode* k = thread_chains.kept;
        if (!k) [[likely]] {
            return true;
        }
        sgcl::detail::SmallVector<const KeptNode*, 16> way;
        for (; k; k = k->up) {
            way.push_back(k);
        }
        for (size_t i = way.size(); i-- > 0;) {
            const void* p = nullptr;
            const ValueOps* o = nullptr;
            if (!kept_value(way[i]->holder, way[i]->ops, p, o) || p != way[i]->data) {
                return false;
            }
        }
        return true;
    }

    void held_push(HeldNode& n) noexcept {
        n.up = thread_chains.held;
        thread_chains.held = &n;
    }

    void held_pop(const HeldNode& n) noexcept {
        thread_chains.held = n.up;
    }

    void held_alias(const void* copy, RecordPath& here) noexcept {
        // the innermost first: a copy is on the chain while its attribute
        // is written, and its Record is the one being entered (the chain is
        // as deep as copies nest, at most MaxDepth)
        for (const HeldNode* n = thread_chains.held; n; n = n->up) {
            if (n->copy == copy) {
                here.alt = n->place;
                here.alt_ops = n->ops;
                return;
            }
        }
    }

    // Empty chains (no walk on the thread, the common record) are left as
    // they are, nothing written on entry or on exit
    WalkChains::WalkChains(bool keep) noexcept {
        Chains& c = thread_chains;
        _kept = c.kept;
        _held = c.held;
        _cleared = !keep && (_kept || _held);
        if (_cleared) [[unlikely]] {
            c = Chains{};
        }
    }

    WalkChains::~WalkChains() {
        if (_cleared) [[unlikely]] {
            thread_chains = Chains{static_cast<const KeptNode*>(_kept), static_cast<const HeldNode*>(_held)};
        }
    }

    namespace {
        // A record's view in force (the call's, an entry's above), or null
        const MapperTable* view_in_force(const ValueOps* ops, const ViewLink* views) noexcept {
            for (const ViewLink* l = views; l; l = l->up) {
                if (sgcl::detail::same_ops(l->of, ops)) {
                    return l->table;   // null: the type's own form here
                }
            }
            return nullptr;
        }
    }

    const MapperTable* record_table_for(const void* p, const ValueOps* ops, const ViewLink* views, std::unique_ptr<field_list>& list) {
        if (views) [[unlikely]] {
            if (const MapperTable* t = view_in_force(ops, views)) {
                return t;
            }
        }
        if (!ops->default_view) {
            return nullptr;
        }
        if (ops->per_object && !list) {
            list = std::make_unique<field_list>();
        }
        return ops->default_view(const_cast<void*>(p), ops->per_object ? list.get() : nullptr);
    }

    namespace {
        // The same in go_text's and json_any's walks: a type described
        // object by object makes its list in the walk's list of its depth
        SGCL_INLINE_HOT const MapperTable* record_table_at(const void* p, const ValueOps* ops, const ViewLink* views, sgcl::detail::FieldFrames& frames,
                                                           int depth) {
            if (views) [[unlikely]] {
                if (const MapperTable* t = view_in_force(ops, views)) {
                    return t;
                }
            }
            if (!ops->default_view) {
                return nullptr;
            }
            return ops->default_view(const_cast<void*>(p), ops->per_object ? &frames.at(uint32_t(depth)) : nullptr);
        }
    }

    void field_value(Value& v, const void* p, const ValueOps* ops, const MapperTable* l, const MapperEntry* f, string& keep, const ViewLink* views) {
        // an optional's or a pointer's value, a level at a time; the
        // optional after the last pointer noted (base): a Record or an
        // Any is kept at it (render.h, DESIGN 1522)
        const void* base = p;
        const ValueOps* base_ops = ops;
        bool through = false;
        while (ops->kind == ValueKind::optional || ops->kind == ValueKind::pointer) {
            if (!ops->has_value(p)) {
                v.kind = Kind::Null;
                return;
            }
            const bool pointer = ops->kind == ValueKind::pointer;
            p = ops->value(p);
            ops = ops->inner();
            if (pointer) {
                base = p;
                base_ops = ops;
                through = false;
            } else {
                through = true;
            }
        }
        if (through) [[unlikely]] {
            if (kept_through(v, ops, base, base_ops, views)) {
                return;
            }
        }
        if (views) [[unlikely]] {
            if (const MapperTable* t = sgcl::detail::find_view(views, ops)) {
                if (sgcl::detail::writes_value_form(*t)) {
                    // one value: its text
                    std::string text;
                    sgcl::detail::value_text(p, ops, nullptr, nullptr, text, true, t);
                    keep = string(std::string_view(text));
                    set_string(v, keep.data(), keep.size());
                    return;
                }
                if (t->count) {
                    // a record's entries, a scalar's representations: a group of them
                    v.kind = Kind::Record;
                    v.count = 0;
                    v.view = views;
                    v.obj.p = p;
                    v.obj.ops = ops;
                    return;
                }
            }
        }
        switch (ops->kind) {
            case ValueKind::boolean:
                v.kind = Kind::Bool;
                v.b = ops->get_bool(p);
                return;
            case ValueKind::signed_integer:
                v.kind = Kind::Int;
                v.i = ops->get_int(p);
                return;
            case ValueKind::unsigned_integer:
                v.kind = Kind::Uint;
                v.u = ops->get_uint(p);
                return;
            case ValueKind::floating:
                v.kind = Kind::Float;
                v.d = ops->get_double(p);
                return;
            case ValueKind::string:
            case ValueKind::text: {
                auto t = chars_of(p, ops, keep);
                set_string(v, t.data(), t.size());
                return;
            }
            case ValueKind::enumeration: {
                std::string_view name;
                if (enum_name(p, ops, l, f, name)) {
                    set_string(v, name.data(), name.size());
                } else {
                    v.kind = Kind::Int;
                    v.i = ops->get_int(p);
                }
                return;
            }
            case ValueKind::record: {
                if (!ops->default_view && !sgcl::detail::find_view(views, ops)) {
                    // no view reaches it: its text (a conversion to a string, else its type's name)
                    std::string text;
                    sgcl::detail::value_text(p, ops, nullptr, nullptr, text, true);
                    keep = string(std::string_view(text));
                    set_string(v, keep.data(), keep.size());
                    return;
                }
                v.kind = Kind::Record;
                v.count = 0;
                v.view = views;
                v.obj.p = p;
                v.obj.ops = ops;
                return;
            }
            default:
                v.kind = Kind::Any;
                v.view = views;
                v.obj.p = p;
                v.obj.ops = ops;
                return;
        }
    }
}

namespace sgcl::inline v1::slog::detail {
    bool RecordPath::holds(const void* q, const void* o) const noexcept {
        for (const RecordPath* r = this; r; r = r->up) {
            if ((r->p == q && r->ops == o) || (r->alt == q && r->alt_ops == o)) {
                return true;
            }
        }
        return false;
    }

    std::string_view chars_of(const void* p, const ValueOps* ops, string& keep) {
        // the program's tables of the two string types are not the
        // library's in a shared build: compared as types (DESIGN 589)
        if (sgcl::detail::same_ops(ops, sgcl::detail::value_ops<string>())) {
            const string& s = *static_cast<const string*>(p);
            return std::string_view(s.data(), s.size());
        }
        if (sgcl::detail::same_ops(ops, sgcl::detail::value_ops<std::string>())) {
            const std::string& s = *static_cast<const std::string*>(p);
            return std::string_view(s.data(), s.size());
        }
        keep = ops->get_text(p);
        return std::string_view(keep.data(), keep.size());
    }

    namespace {
        // The net under the walks of a value (DESIGN 546, 1622): MaxDepth
        // bounds the levels, and a level takes about 2 KB of the stack
        // without optimisation, so the count alone does not keep 64 levels
        // inside a small stack. A described type the attributes' walks
        // would enter where the stack the thread has left is under the
        // library's reserve (src/core/detail/stack_guard.h) is left out, as
        // one past MaxDepth is. The outermost level, an attribute of the
        // record, asks nothing: its frames are the call's own, and the
        // levels below it ask
        SGCL_INLINE_HOT bool record_cut(const Value& v, int depth) noexcept {
            return v.kind == Kind::Record && (depth > MaxDepth || (depth > 0 && sgcl::detail::stack_low()));
        }

        // The lowest frame address at which a level may still go deeper:
        // the thread's floor and the library's reserve (stack_low() at a
        // frame below it answers true); 1 where the thread's bounds are
        // unknown or the frame lies outside them (stack_low() never
        // answers true there)
        SGCL_NOINLINE uintptr_t net_floor() noexcept {
            const size_t left = sgcl::detail::stack_left();
            if (left == SIZE_MAX) {
                return 1;
            }
            return sgcl::detail::stack_here() - left + sgcl::detail::StackReserve;
        }
    }

    bool group_empty(const Value& v, const Tail& t, int depth, const RecordPath* path) {
        const int d = child_depth(v, depth);
        RecordPath here;
        const RecordPath* below = path_below(v, path, here);
        bool empty = true;
        for_each_child(v, t, below, [&](const Attr& a) {
            if (empty && !(is_groupish(a.value) && !on_path(a.value, below) && (record_cut(a.value, d) || group_empty(a.value, t, d, below)))) {
                empty = false;
            }
        });
        return empty;
    }

    namespace {
        // Whether a key of a value of the program (a map's key, a field's
        // name inside a container, a document's member) is on the list:
        // the value under it is written as the mark (one look a key, none
        // without a list)
        SGCL_INLINE_HOT bool redacted_key(const Redact* redact, std::string_view key) noexcept {
            return redact && redact->hit(key.data(), key.size());
        }

        // A document with every member whose name is on the list holding
        // the mark instead of its value: one look at each member's name, on
        // an explicit stack (a document from outside may nest as deep as it
        // likes: no recursion). A first walk only looks; a document with no
        // such name is returned as it is (no copy). Otherwise a second walk
        // makes the copy from the leaves up: an object or array with nothing
        // changed under it is the original node (shared), one with a change
        // is made again of its children (encoding's builders, the keys as
        // they were, each different). O(n) in time and in memory either way:
        // no path is built per hit. The frames' raw words point into doc's
        // tree, which doc keeps for the whole walk (RULES 3.5)
        SGCL_NOINLINE encoding::json redacted_document(const encoding::json& doc, const Redact& redact) {
            using Json = encoding::json;
            if (!doc.is_object() && !doc.is_array()) {
                return doc;
            }
            struct Frame {
                const Json* node;
                const Json::member* members;   // an object's, or null for an array
                const Json* elements;          // an array's
                uint32_t count;
                uint32_t next;
                size_t base;                   // where its children's copies start (the second walk)
                bool changed;
            };
            auto frame_of = [](const Json& n, size_t base) noexcept -> Frame {
                if (n.is_object()) {
                    auto m = n.members();
                    return Frame{&n, m.data(), nullptr, uint32_t(m.size()), 0, base, false};
                }
                auto e = n.elements();
                return Frame{&n, nullptr, e.data(), uint32_t(e.size()), 0, base, false};
            };
            sgcl::detail::SmallVector<Frame, 16> stack;
            // the first walk: is a name on the list anywhere?
            bool found = false;
            stack.push_back(frame_of(doc, 0));
            while (stack.size() && !found) {
                Frame& f = stack[stack.size() - 1];
                if (f.next == f.count) {
                    stack.resize(stack.size() - 1);
                    continue;
                }
                const uint32_t i = f.next++;
                const Json* child;
                if (f.members) {
                    const Json::member& m = f.members[i];
                    if (redact.hit(m.key.data(), m.key.size())) [[unlikely]] {
                        found = true;
                        break;
                    }
                    child = &m.value;
                } else {
                    child = &f.elements[i];
                }
                if (child->is_object() || child->is_array()) {
                    stack.push_back(frame_of(*child, 0));   // f may move: not used after this
                }
            }
            if (!found) [[likely]] {
                return doc;
            }
            // the second walk: each frame's children copied into `members`
            // or `elements` from its base; a finished frame gives its parent
            // the original node, or the node made again of them
            stack.resize(0);
            vector<Json::member> members;   // managed: the values hold tracked words (RULES 3.1)
            vector<Json> elements;
            const Json mark{string(Redacted)};
            Json result;
            auto give = [&](Json v, bool changed) {
                if (!stack.size()) {
                    result = std::move(v);
                    return;
                }
                Frame& up = stack[stack.size() - 1];
                if (up.members) {
                    const Json::member& m = up.members[up.next - 1];
                    members.push_back(Json::member{m.key, std::move(v)});
                } else {
                    elements.push_back(std::move(v));
                }
                up.changed = up.changed || changed;
            };
            // room for a frame's children at once, doubling (a chain of
            // nested one-member objects grows the list log n times, not n)
            auto room = [](auto& list, size_t more) {
                const size_t need = list.size() + more;
                if (need > list.capacity()) {
                    list.reserve(std::max(need, list.capacity() * 2));
                }
            };
            auto open = [&](const Json& n) {
                const Frame f = frame_of(n, n.is_object() ? members.size() : elements.size());
                if (f.members) {
                    room(members, f.count);
                } else {
                    room(elements, f.count);
                }
                stack.push_back(f);
            };
            open(doc);
            while (stack.size()) {
                Frame& f = stack[stack.size() - 1];
                if (f.next == f.count) {
                    const Frame done = f;
                    stack.resize(stack.size() - 1);
                    if (!done.changed) {
                        if (done.members) {
                            members.resize(done.base);
                        } else {
                            elements.resize(done.base);
                        }
                        give(*done.node, false);
                    } else if (done.members) {
                        Json made = encoding::detail::JsonAccess::object_of(members.data() + done.base, members.size() - done.base);
                        members.resize(done.base);
                        give(std::move(made), true);
                    } else {
                        Json made = encoding::detail::JsonAccess::array_of(elements.data() + done.base, elements.size() - done.base);
                        elements.resize(done.base);
                        give(std::move(made), true);
                    }
                    continue;
                }
                const uint32_t i = f.next++;
                const Json* child;
                if (f.members) {
                    const Json::member& m = f.members[i];
                    if (redact.hit(m.key.data(), m.key.size())) [[unlikely]] {
                        give(mark, true);   // its value never looked at
                        continue;
                    }
                    child = &m.value;
                } else {
                    child = &f.elements[i];
                }
                if (child->is_object() || child->is_array()) {
                    open(*child);   // f may move: not used after this
                } else {
                    give(*child, false);
                }
            }
            return result;
        }
    }

    namespace {
        // The walks over a value of the program (DESIGN 1522): go_text's
        // and json_any's. The program's own code runs inside them — a
        // getter, a value form, a representation, a text form, an
        // emptiness test of its own, a describe run object by object, a
        // key's text — and may change what holds the place a walk stands in:
        // a vector growing or shifting the element being written, an
        // optional emptied, a variant given another alternative. A walk
        // notes, for each element it is inside, where its holder kept it
        // (Open), counts the calls of the program's code it makes (ran) and,
        // before it reads a place again after one ran, checks that every
        // holder on the way still keeps it there, the outermost first. One
        // that does not is the program's mistake: the walk stops without
        // reading the place (Changed, answered where the walk began). A
        // vector's, a deque's or a fixed array's elements are written by
        // index, the count read again at each; a list's, a set's or a map's
        // inside the container's own iteration, which is left (false)
        // before it steps on when a holder above moved; a map written in
        // the order of its keys' texts whose values may run the program's
        // code is written in its own order and put in that order after
        // (core's sorted gather keeps every value's place across the
        // values written before it)
        // A list's, a set's or a map's element whose values may run the
        // program's code is held by its node (core's for_each_held,
        // DESIGN 1511, 1544): Node, its holder the container and its data
        // the node's word, which the walk keeps; held_in says whether the
        // element is still linked, never true for a destroyed one
        struct Open {
            enum Kind : uint8_t { Element, Optional, Variant, Node };
            const void* holder;      // the container, the optional, the variant
            const ValueOps* ops;
            const void* data;        // Element: its first element; Optional: its value; Node: the node's word
            size_t count;            // Element: its count; Variant: the alternative's index
            Kind kind;
        };

        // A walk's holder found changed: thrown inside it, answered at its
        // entry (go_text, json_any)
        struct Changed {};

        // Whether a map's key's text is the program's code: any key but a
        // string, an integer or a truth (a type with to_text, one with to_json
        // too, an enum: core makes its text through the type)
        SGCL_INLINE_HOT bool key_runs_code(const ValueOps* k) noexcept {
            switch (k->kind) {
                case ValueKind::string:
                case ValueKind::signed_integer:
                case ValueKind::unsigned_integer:
                case ValueKind::boolean:
                    return false;
                default:
                    return true;
            }
        }

        // Whether writing or reading a value of o runs none of the
        // program's code, decided by core's marks (DESIGN 1511) and never by
        // a list of kinds of slog's own (DESIGN 1533, 1544; RULES 14,
        // pitfall 35): the type's calls_program, which answers for a
        // scalar, a string, the library's and std's containers (their own
        // iteration, own_iteration) of such elements and a map of the
        // library's keys; a record by the table the walk reads it by (the
        // view in force, else its default view made once: one described
        // object by object is the program's describe), plain (no getter, no
        // value form, every entry's type without the program's code), each
        // entry such a value below the views in force under it, and an
        // omit_empty entry's emptiness core's own test (empty_plain); a
        // view in force for any other type, its value form or
        // representations, is the program's code; a tuple and a variant,
        // whose elements a type's table does not name, are answered as the
        // program's code. The type's own answer, read from the tables and
        // no value: the same for every element of a container, asked once
        // a container. Bounded: MaxPlainDepth levels of the type, MaxPlainSteps
        // entries in all (a type holding itself, a wide one: answered as
        // the program's code, which the walks then check)
        constexpr int MaxPlainDepth = 8;
        constexpr int MaxPlainSteps = 64;

        bool writes_plain_at(const ValueOps* o, const ViewLink* views, int depth, int& steps) {
            if (depth > MaxPlainDepth) {
                return false;
            }
            if (o->kind != ValueKind::record && views && sgcl::detail::find_view(views, o)) {
                return false;   // a view of a scalar or a container: its value form or representations
            }
            // a record answers by the table the walk reads it by: its own
            // calls_program speaks of its text conversion, which slog never
            // calls, and stays true for a type with no describe that a view
            // gives fields
            if (o->kind != ValueKind::record && o->calls_program) {
                return false;
            }
            switch (o->kind) {
                case ValueKind::boolean:
                case ValueKind::signed_integer:
                case ValueKind::unsigned_integer:
                case ValueKind::floating:
                case ValueKind::string:
                case ValueKind::enumeration:
                case ValueKind::json:
                    return true;
                case ValueKind::optional:
                case ValueKind::pointer:
                case ValueKind::sequence:
                case ValueKind::set:
                case ValueKind::fixed:
                case ValueKind::map:
                    return writes_plain_at(o->inner(), views, depth + 1, steps);
                case ValueKind::record: {
                    if (o->per_object) {
                        return false;   // its describe
                    }
                    const MapperTable* t = views ? view_in_force(o, views) : nullptr;
                    if (!t) {
                        if (!o->default_view) {
                            return false;
                        }
                        t = o->default_view(nullptr, nullptr);   // described once: the type's table, no object asked
                    }
                    // the table's own marks, as table_plain reads them but
                    // for a setter, which no write runs, and for a record
                    // an entry reaches, which answers by its table here
                    // (table_plain takes such a record's calls_program,
                    // true for a type with no describe that a view gives
                    // fields: core's point, DESIGN 1544)
                    if (!t || t->value_form) {
                        return false;
                    }
                    for (const MapperEntry& e : *t) {
                        if (e.flags & sgcl::detail::NoGet) {
                            continue;
                        }
                        if (!e.ops || (e.flags & sgcl::detail::GetsThrough) || ++steps > MaxPlainSteps ||
                            ((e.flags & sgcl::detail::OmitEmpty) && !empty_plain(e.ops))) {
                            return false;
                        }
                        if (!(e.flags & sgcl::detail::Viewed) && plain_value(e.ops, views)) [[likely]] {
                            continue;   // a leaf with no view of its own: answered here
                        }
                        ViewLink here;
                        const ViewLink* below = sgcl::detail::entry_views(views, *t, e, here);
                        if (!writes_plain_at(e.ops, below, depth + 1, steps)) {
                            return false;
                        }
                    }
                    return true;
                }
                default:
                    return false;
            }
        }

        SGCL_INLINE_HOT bool writes_plain(const ValueOps* o, const ViewLink* views) {
            if (plain_value(o, views)) [[likely]] {
                return true;
            }
            int steps = 0;
            return writes_plain_at(o, views, 0, steps);
        }

        struct Way {
            uint64_t ran = 0;                                  // the calls of the program's code so far
            sgcl::detail::SmallVector<Open, 16> open;          // the elements the walk is inside, the outermost first
            // the lists of the types described object by object, one a
            // depth, made on first use and kept for the walk: never one on
            // a level's frame (about 2 KB each: a value MaxDepth levels deep
            // on a small stack)
            sgcl::detail::FieldFrames frames;

            // Whether every holder on the way still keeps its element where
            // it was (the program's container observers read, assumed to
            // change nothing): the optionals of the Records above the walk
            // first (the thread's chain), then the walk's own
            SGCL_NOINLINE bool intact() const {
                if (!kept_intact()) {
                    return false;
                }
                for (const Open& o : open) {
                    switch (o.kind) {
                        case Open::Element: {
                            const ValueOps* eo = nullptr;
                            if (o.ops->count(o.holder) != o.count || o.ops->element_of(o.holder, 0, &eo) != o.data) {
                                return false;
                            }
                            break;
                        }
                        case Open::Optional:
                            if (!o.ops->has_value(o.holder) || o.ops->value(o.holder) != o.data) {
                                return false;
                            }
                            break;
                        case Open::Variant:
                            if (o.ops->index(o.holder) != o.count) {
                                return false;
                            }
                            break;
                        case Open::Node:
                            if (!o.ops->held_in(o.holder, o.data)) {
                                return false;   // erased by the program's code while it was written
                            }
                            break;
                    }
                }
                return true;
            }

            // Before a place noted at mark is read: checked when the
            // program's code ran since
            SGCL_INLINE_HOT void sure(uint64_t& mark) {
                if (ran != mark) [[unlikely]] {
                    if (!intact()) {
                        throw Changed{};
                    }
                    mark = ran;
                }
            }

            // Whether writing a value of o runs none of the program's code
            // (writes_plain, by core's marks)
            SGCL_INLINE_HOT static bool plain(const ValueOps* o, const ViewLink* views) {
                return writes_plain(o, views);
            }

            // A value below the walk's place: the program's code it may run
            // counted, so that the place is checked before it is read again;
            // the mark the value's own walk starts from. A leaf's answer
            // alone (plain_value), asked per value: a record or a container
            // counted as code, which costs a check of the way at most,
            // never writes_plain's look at its type per value
            SGCL_INLINE_HOT uint64_t below(const ValueOps* o, const ViewLink* views) noexcept {
                if (!plain_value(o, views)) {
                    ++ran;
                }
                return ran;
            }

            // The net of the walk (DESIGN 1622): past MaxDepth, or a level
            // that goes deeper (a container, a record, an optional, a
            // pointer, a variant, a view's representations) where the stack
            // left is under the library's reserve, as stack_low() answers;
            // the thread's bounds read once a walk (stack_low() reads three
            // of the thread's words, about 6 ns, at every record of a
            // container), a number or a text, written where it lies, asking
            // nothing, nor the walk's outermost level (its frames are the
            // call's own, and the levels below it ask)
            SGCL_INLINE_HOT bool cut(const ValueOps* ops, int depth, const ViewLink* views) noexcept {
                if (depth > MaxDepth) {
                    return true;
                }
                if (depth == 0 || (!views && (ops->kind <= ValueKind::enumeration || ops->kind >= ValueKind::json))) {
                    return false;
                }
                if (!floor) [[unlikely]] {
                    floor = net_floor();
                }
                return sgcl::detail::stack_here() < floor;
            }

            uintptr_t floor = 0;   // net_floor(), 0 until the walk's first look
        };

        // An element the walk is inside, for the scope
        class Inside {
        public:
            SGCL_INLINE_HOT Inside(Way& w, const Open& o) : _w(w) {
                w.open.push_back(o);
            }

            Inside(const Inside&) = delete;
            Inside& operator=(const Inside&) = delete;

            SGCL_INLINE_HOT ~Inside() {
                _w.open.resize(_w.open.size() - 1);
            }

        private:
            Way& _w;
        };

        // An entry of a map written in its own order, to be put in the order
        // of the keys' texts: where its key's text lies in the keys
        // gathered, where its bytes lie in the buffer (after the separator)
        struct Staged {
            size_t key;
            size_t key_n;
            size_t at;
            size_t n;
        };

        // The entries staged from base on put in the order of their keys'
        // texts, sep between them; nothing moved when they came in it
        using StagedList = sgcl::detail::SmallVector<Staged, 8>;
        using StagedKeys = sgcl::detail::SmallVector<char, 128>;

        void in_key_order(Buf& b, size_t base, const StagedList& list, const StagedKeys& keys, char sep) {
            auto key = [&](const Staged& s) {
                return std::string_view(keys.data() + s.key, s.key_n);
            };
            bool sorted = true;
            for (size_t i = 1; i < list.size() && sorted; ++i) {
                sorted = !(key(list[i]) < key(list[i - 1]));
            }
            if (sorted) {
                return;
            }
            std::vector<uint32_t> order(list.size());   // plain: one call's working memory (RULES 3.6 d)
            for (size_t i = 0; i < order.size(); ++i) {
                order[i] = uint32_t(i);
            }
            // equal keys (a multimap's) in the map's own order
            std::sort(order.begin(), order.end(), [&](uint32_t x, uint32_t y) {
                const std::string_view kx = key(list[x]);
                const std::string_view ky = key(list[y]);
                return kx < ky || (kx == ky && x < y);
            });
            std::string bytes(b.data() + base, b.size() - base);   // plain: one call's working memory (RULES 3.6 d)
            b.resize_down(base);
            for (size_t i = 0; i < order.size(); ++i) {
                if (i) {
                    b.put(sep);
                }
                const Staged& s = list[order[i]];
                b.put(bytes.data() + (s.at - base), s.n);
            }
        }

        void go_walk(Way& w, uint64_t mark, Buf& b, const void* p, const ValueOps* ops, const MapperTable* l, const MapperEntry* f, int depth,
                     const RecordPath* path, const ViewLink* views, const Redact* redact);

        bool json_walk(Way& w, uint64_t mark, Buf& b, const void* p, const ValueOps* ops, const MapperTable* l, const MapperEntry* f, int depth,
                       JsonFail& fail, const RecordPath* path, const ViewLink* views, const Redact* redact);

        // A map whose values may run the program's code, in %+v: written in
        // the map's own order inside its iteration, then put in the order of
        // the keys' texts (core's sorted gather would keep every value's place
        // across the values written before it). Out of go_walk's frame: its
        // buffers are paid for by a map's level alone
        SGCL_NOINLINE void go_map(Way& w, Buf& b, const void* p, const ValueOps* ops, const ValueOps* in, bool key_code, int depth,
                                  const RecordPath* path, const ViewLink* views, const Redact* redact) {
            tracked_ptr<const void> version[sgcl::detail::VersionWords];   // an immutable map's version, held whole while it is written
            if (ops->element_hold == sgcl::detail::ElementHold::version && ops->hold_version) {
                (void)ops->hold_version(p, version);
            }
            // in the map's own order, then put in the order of the
            // keys' texts
            StagedList list;   // the first eight entries on the frame, more in plain memory (RULES 3.6 d)
            StagedKeys keys;   // the same, the first 128 bytes of the keys
            struct Ctx {
                Way* w;
                Buf* b;
                StagedList* list;
                StagedKeys* keys;
                const ValueOps* in;
                const ValueOps* ops;
                const void* p;
                size_t count;
                int depth;
                bool key_code;
                bool gone;
                const RecordPath* path;
                const ViewLink* views;
                const Redact* redact;

                // a hashed map whose count changed: an insert may have
                // rehashed it, its order then visiting entries again or
                // passing them over (an immutable one's version is held
                // whole: the walk reads that version, whatever the field
                // holds now)
                bool changed() const noexcept {
                    return ops->hashed && ops->element_hold != sgcl::detail::ElementHold::version && ops->count(p) != count;
                }
            } c{&w, &b, &list, &keys, in, ops, p, ops->hashed ? ops->count(p) : 0, depth + 1, key_code, false, path, views, redact};
            const size_t base = b.size();
            ops->for_each_entry(p, &c, [](void* ctx, std::string_view key, const void* v) {
                auto& k = *static_cast<Ctx*>(ctx);
                if (k.key_code) {   // the key's text, the program's code, made before its entry
                    ++k.w->ran;
                    if (k.changed() || !k.w->intact()) {
                        k.gone = true;
                        return false;
                    }
                }
                if (!k.list->empty()) {
                    k.b->put(' ');
                }
                Staged s{k.keys->size(), key.size(), k.b->size(), 0};
                k.keys->append(key.data(), key.size());
                k.b->put(key);
                k.b->put(':');
                if (redacted_key(k.redact, key)) [[unlikely]] {
                    k.b->put(Redacted);
                } else {
                    const uint64_t before = k.w->ran;   // a value's own code (its text form) counted from here
                    const uint64_t m = k.w->below(k.in, k.views);
                    go_walk(*k.w, m, *k.b, v, k.in, nullptr, nullptr, k.depth, k.path, k.views, k.redact);
                    if (k.w->ran != before && (k.changed() || !k.w->intact())) {
                        k.gone = true;
                        return false;
                    }
                }
                s.n = k.b->size() - s.at;
                k.list->push_back(s);
                return true;
            }, false);
            if (c.gone) {
                throw Changed{};
            }
            in_key_order(b, base, list, keys, ' ');
            b.put(']');
        }

        // The same in JSON: a hashed map put in the order of its keys' texts
        // after (sorted), any other map in its own order
        SGCL_NOINLINE bool json_map(Way& w, Buf& b, const void* p, const ValueOps* ops, const ValueOps* in, bool key_code, bool sorted, int depth,
                                    JsonFail& fail, const RecordPath* path, const ViewLink* views, const Redact* redact) {
            tracked_ptr<const void> version[sgcl::detail::VersionWords];   // an immutable map's version, held whole while it is written
            if (ops->element_hold == sgcl::detail::ElementHold::version && ops->hold_version) {
                (void)ops->hold_version(p, version);
            }
            // in the map's own order (put in the order of the keys'
            // texts after, when it is hashed)
            StagedList list;   // the first eight entries on the frame, more in plain memory (RULES 3.6 d)
            StagedKeys keys;   // the same, the first 128 bytes of the keys
            struct Ctx {
                Way* w;
                Buf* b;
                StagedList* list;
                StagedKeys* keys;
                const ValueOps* in;
                int depth;
                bool key_code;
                bool sorted;
                bool gone;
                size_t written;
                const ValueOps* ops;
                const void* p;
                size_t count;
                JsonFail* fail;
                const RecordPath* path;
                const ViewLink* views;
                const Redact* redact;

                // a hashed map whose count changed: an insert may have
                // rehashed it (go_walk's map says so)
                bool changed() const noexcept {
                    return ops->hashed && ops->element_hold != sgcl::detail::ElementHold::version && ops->count(p) != count;
                }
            } c{&w, &b, &list, &keys, in, depth + 1, key_code, sorted, false, 0, ops, p, ops->hashed ? ops->count(p) : 0, &fail, path, views, redact};
            const size_t base = b.size();
            ops->for_each_entry(p, &c, [](void* ctx, std::string_view key, const void* v) {
                auto& k = *static_cast<Ctx*>(ctx);
                if (k.key_code) {   // the key's text, the program's code, made before its entry
                    ++k.w->ran;
                    if (k.changed() || !k.w->intact()) {
                        k.gone = true;
                        return false;
                    }
                }
                if (k.written++) {
                    k.b->put(',');
                }
                Staged s{k.keys->size(), key.size(), k.b->size(), 0};
                if (k.sorted) {
                    k.keys->append(key.data(), key.size());
                }
                json_string(*k.b, key.data(), key.size(), true);
                k.b->put(':');
                if (redacted_key(k.redact, key)) [[unlikely]] {
                    json_string(*k.b, Redacted.data(), Redacted.size());
                } else {
                    const uint64_t before = k.w->ran;   // a value's own code (its text form) counted from here
                    const uint64_t m = k.w->below(k.in, k.views);
                    if (!json_walk(*k.w, m, *k.b, v, k.in, nullptr, nullptr, k.depth, *k.fail, k.path, k.views, k.redact)) {
                        return false;
                    }
                    if (k.w->ran != before && (k.changed() || !k.w->intact())) {
                        k.gone = true;
                        return false;
                    }
                }
                if (k.sorted) {
                    s.n = k.b->size() - s.at;
                    k.list->push_back(s);
                }
                return true;
            }, false);
            if (c.gone) {
                throw Changed{};
            }
            if (fail.failed) {
                return false;
            }
            if (sorted) {
                in_key_order(b, base, list, keys, ',');
            }
            b.put('}');
            return true;
        }

        // A list's or a set's elements (ElementHold::node) whose values
        // may run the program's code, held (DESIGN 1511, 1544): core's
        // for_each_held gives each with the word of its node, all gathered
        // first (no code of the program runs in it), then each written
        // outside core's iteration, held by its node while it is written
        // (Open::Node). An element the program's code erased meanwhile is
        // passed over, never read; one it added is not given; the element
        // being written erased by its own code ends the value (Changed: the
        // error's text, DESIGN 1529). The words as HeldWords keeps them
        // (RULES 3.1), the places plain memory of the call past sixteen
        // (3.6 d); out of the walks' frames
        //
        // The nodes' words a held walk keeps while it writes: tracked words
        // on the walk's frame (RULES 3.6 a), the first sixteen there, more
        // in one managed vector, so that a container of up to sixteen
        // elements allocates nothing managed
        class HeldWords {
        public:
            void reserve(size_t n) {
                if (n > Inline) {
                    _more.reserve(n - Inline);
                }
            }
            void push_back(const tracked_ptr<const void>& w) {
                if (_n < Inline) {
                    _first[_n] = w;
                } else {
                    _more.push_back(w);
                }
                ++_n;
            }
            const void* operator[](size_t i) const noexcept {
                return i < Inline ? _first[i].get() : _more[i - Inline].get();
            }

        private:
            static constexpr size_t Inline = 16;
            tracked_ptr<const void> _first[Inline];
            vector<tracked_ptr<const void>> _more;
            size_t _n = 0;
        };

        struct HeldElements {
            sgcl::detail::SmallVector<const void*, 16> places;
            HeldWords words;
        };

        template<class F>
        bool held_elements(Way& w, uint64_t mark, const void* p, const ValueOps* ops, F&& f) {
            HeldElements h;
            const size_t n = ops->count(p);   // the library's own count: a hint, the gathering takes what it finds
            h.places.reserve(n);
            h.words.reserve(n);
            ops->for_each_held(p, &h, [](void* ctx, const void* e, const tracked_ptr<const void>& owner) {
                auto& k = *static_cast<HeldElements*>(ctx);
                k.places.push_back(e);
                k.words.push_back(owner);
                return true;
            });
            const uint64_t at = w.ran;
            for (size_t i = 0; i < h.places.size(); ++i) {
                if (w.ran != at) {   // the program's code ran since the gathering
                    w.sure(mark);    // the holders above first: the container still where it was
                    if (!ops->held_in(p, h.words[i])) {
                        continue;    // erased meanwhile: passed over
                    }
                }
                Inside inside(w, Open{p, ops, h.words[i], 0, Open::Node});
                if (!f(h.places[i])) {
                    return false;
                }
            }
            return true;
        }

        // A map's entries (ElementHold::node) whose values or keys may run
        // the program's code, held the same way: core's
        // for_each_held_entry gives each entry's key, value and node,
        // gathered first; the keys' texts made next, in the map's order (a
        // key whose text is the program's code counted, an entry an earlier
        // key's text erased passed over); then, in the order of the keys'
        // texts when sorted (equal keys, a multimap's, in the map's order),
        // else in the map's own, each entry still linked written held by its
        // node, f(key's text, value)
        struct HeldEntry {
            const void* key;
            const void* value;
            size_t text;
            size_t text_n;
        };
        struct HeldEntries {
            sgcl::detail::SmallVector<HeldEntry, 16> es;
            HeldWords words;
            StagedKeys texts;
        };

        // A key's text: a string's characters, an integer's or a truth's
        // as core's key_text writes them, a text type's to_text (the
        // program's code, made into keep)
        std::string_view key_text(const void* k, const ValueOps* ko, char (&num)[24], string& keep) {
            switch (ko->kind) {
                case ValueKind::boolean:
                    return ko->get_bool(k) ? std::string_view("true") : std::string_view("false");
                case ValueKind::signed_integer:
                    return std::string_view(num, size_t(std::to_chars(num, num + sizeof num, ko->get_int(k)).ptr - num));
                case ValueKind::unsigned_integer:
                    return std::string_view(num, size_t(std::to_chars(num, num + sizeof num, ko->get_uint(k)).ptr - num));
                default:
                    return chars_of(k, ko, keep);
            }
        }

        void put_key_text(StagedKeys& out, const void* k, const ValueOps* ko) {
            char num[24];
            string keep;
            const std::string_view t = key_text(k, ko, num, keep);
            out.append(t.data(), t.size());
        }

        // Whether a map's entries are walked held: a node map of the
        // library whose keys' texts the walk can make from the key's table
        // (a string, an integer, a truth, a text type's get_text). A key of
        // kind custom_json (to_text and to_json) has no text operation in
        // its table (core's key_text calls its to_text where the type is
        // known): such a map stays in core's own iteration, as on the base
        SGCL_INLINE_HOT bool held_keys(const ValueOps* ops) noexcept {
            return ops->element_hold == sgcl::detail::ElementHold::node && ops->for_each_held_entry && ops->key()->kind != ValueKind::custom_json;
        }

        template<class F>
        bool held_entries(Way& w, uint64_t mark, const void* p, const ValueOps* ops, bool key_code, bool sorted, F&& f) {
            HeldEntries h;
            const size_t n = ops->count(p);   // the library's own count: a hint, the gathering takes what it finds
            h.es.reserve(n);
            h.words.reserve(n);
            ops->for_each_held_entry(p, &h, [](void* ctx, const void* key, const void* value, const tracked_ptr<const void>& owner) {
                auto& k = *static_cast<HeldEntries*>(ctx);
                k.es.push_back(HeldEntry{key, value, 0, 0});
                k.words.push_back(owner);
                return true;
            });
            const ValueOps* ko = ops->key();
            const uint64_t at = w.ran;
            if (!sorted && !key_code) {
                // in the map's own order, keys whose text runs nothing of
                // the program's: each key's text made where its entry is
                // written, read from the held node before any code runs,
                // nothing staged
                char num[24];
                string keep;
                for (size_t i = 0; i < h.es.size(); ++i) {
                    if (w.ran != at) {
                        w.sure(mark);
                        if (!ops->held_in(p, h.words[i])) {
                            continue;   // erased meanwhile: passed over
                        }
                    }
                    Inside inside(w, Open{p, ops, h.words[i], 0, Open::Node});
                    if (!f(key_text(h.es[i].key, ko, num, keep), h.es[i].value)) {
                        return false;
                    }
                }
                return true;
            }
            constexpr size_t Gone = size_t(-1);
            for (size_t i = 0; i < h.es.size(); ++i) {
                if (w.ran != at) {
                    w.sure(mark);
                    if (!ops->held_in(p, h.words[i])) {
                        h.es[i].text = Gone;   // erased by an earlier key's text
                        continue;
                    }
                }
                if (key_code) {
                    ++w.ran;   // its to_text, the program's code
                }
                h.es[i].text = h.texts.size();
                put_key_text(h.texts, h.es[i].key, ko);
                h.es[i].text_n = h.texts.size() - h.es[i].text;
            }
            sgcl::detail::SmallVector<uint32_t, 16> order;   // plain: one call's working memory (RULES 3.6 d)
            order.reserve(h.es.size());
            for (size_t i = 0; i < h.es.size(); ++i) {
                if (h.es[i].text != Gone) {
                    order.push_back(uint32_t(i));
                }
            }
            auto text = [&](uint32_t i) {
                return std::string_view(h.texts.data() + h.es[i].text, h.es[i].text_n);
            };
            if (sorted) {
                auto before = [&](uint32_t x, uint32_t y) {
                    const int c = text(x).compare(text(y));   // one comparison of the texts a pair
                    return c < 0 || (c == 0 && x < y);
                };
                // a map whose own order is its keys' texts' (a sorted map
                // of strings) sorts nothing: one comparison an entry
                if (!std::is_sorted(order.data(), order.data() + order.size(), before)) {
                    std::sort(order.data(), order.data() + order.size(), before);
                }
            }
            for (size_t j = 0; j < order.size(); ++j) {
                const uint32_t i = order[j];
                if (w.ran != at) {
                    w.sure(mark);
                    if (!ops->held_in(p, h.words[i])) {
                        continue;   // erased meanwhile: passed over
                    }
                }
                Inside inside(w, Open{p, ops, h.words[i], 0, Open::Node});
                if (!f(text(i), h.es[i].value)) {
                    return false;
                }
            }
            return true;
        }

        // The node containers' writers, out of go_walk's and json_walk's
        // frames
        SGCL_NOINLINE void go_held_elements(Way& w, uint64_t mark, Buf& b, const void* p, const ValueOps* ops, const ValueOps* in, int depth,
                                            const RecordPath* path, const ViewLink* views, const Redact* redact) {
            bool first = true;
            held_elements(w, mark, p, ops, [&](const void* e) {
                if (!first) {
                    b.put(' ');
                }
                first = false;
                const uint64_t m = w.below(in, views);
                go_walk(w, m, b, e, in, nullptr, nullptr, depth + 1, path, views, redact);
                return true;
            });
            b.put(']');
        }

        SGCL_NOINLINE bool json_held_elements(Way& w, uint64_t mark, Buf& b, const void* p, const ValueOps* ops, const ValueOps* in, int depth,
                                              JsonFail& fail, const RecordPath* path, const ViewLink* views, const Redact* redact) {
            bool first = true;
            if (!held_elements(w, mark, p, ops, [&](const void* e) {
                    if (!first) {
                        b.put(',');
                    }
                    first = false;
                    const uint64_t m = w.below(in, views);
                    return json_walk(w, m, b, e, in, nullptr, nullptr, depth + 1, fail, path, views, redact);
                })) {
                return false;
            }
            b.put(']');
            return true;
        }

        SGCL_NOINLINE void go_held_map(Way& w, uint64_t mark, Buf& b, const void* p, const ValueOps* ops, const ValueOps* in, bool key_code, int depth,
                                       const RecordPath* path, const ViewLink* views, const Redact* redact) {
            bool first = true;
            held_entries(w, mark, p, ops, key_code, true, [&](std::string_view key, const void* v) {   // %v: in the keys' order
                if (!first) {
                    b.put(' ');
                }
                first = false;
                b.put(key);
                b.put(':');
                if (redacted_key(redact, key)) [[unlikely]] {
                    b.put(Redacted);
                    return true;
                }
                const uint64_t m = w.below(in, views);
                go_walk(w, m, b, v, in, nullptr, nullptr, depth + 1, path, views, redact);
                return true;
            });
            b.put(']');
        }

        SGCL_NOINLINE bool json_held_map(Way& w, uint64_t mark, Buf& b, const void* p, const ValueOps* ops, const ValueOps* in, bool key_code, bool sorted,
                                         int depth, JsonFail& fail, const RecordPath* path, const ViewLink* views, const Redact* redact) {
            bool first = true;
            if (!held_entries(w, mark, p, ops, key_code, sorted, [&](std::string_view key, const void* v) {
                    if (!first) {
                        b.put(',');
                    }
                    first = false;
                    json_string(b, key.data(), key.size(), true);
                    b.put(':');
                    if (redacted_key(redact, key)) [[unlikely]] {
                        json_string(b, Redacted.data(), Redacted.size());
                        return true;
                    }
                    const uint64_t m = w.below(in, views);
                    return json_walk(w, m, b, v, in, nullptr, nullptr, depth + 1, fail, path, views, redact);
                })) {
                return false;
            }
            b.put('}');
            return true;
        }

        // A list's or a set's elements whose values may run the program's
        // code, of a container core holds no node of (a program's own, read
        // by calls; an immutable one, its version held whole while it is
        // written): inside its own iteration, left before it steps on when a
        // holder above moved; out of go_walk's frame (the version's words)
        SGCL_NOINLINE void go_own_elements(Way& w, Buf& b, const void* p, const ValueOps* ops, const ValueOps* in, int depth, const RecordPath* path,
                                           const ViewLink* views, const Redact* redact) {
            tracked_ptr<const void> version[sgcl::detail::VersionWords];
            if (ops->element_hold == sgcl::detail::ElementHold::version && ops->hold_version) {
                (void)ops->hold_version(p, version);
            }
            struct Ctx {
                Way* w;
                Buf* b;
                const ValueOps* in;
                const ValueOps* ops;
                const void* p;
                size_t count;
                int depth;
                bool first;
                bool gone;
                const RecordPath* path;
                const ViewLink* views;
                const Redact* redact;

                // a hashed set whose count changed (as a hashed map's)
                bool changed() const noexcept {
                    return ops->hashed && ops->element_hold != sgcl::detail::ElementHold::version && ops->count(p) != count;
                }
            } c{&w, &b, in, ops, p, ops->hashed ? ops->count(p) : 0, depth + 1, true, false, path, views, redact};
            ops->for_each(p, &c, [](void* ctx, const void* e) {
                auto& k = *static_cast<Ctx*>(ctx);
                if (!k.first) {
                    k.b->put(' ');
                }
                k.first = false;
                const uint64_t before = k.w->ran;   // a value's own code (its text form) counted from here
                const uint64_t m = k.w->below(k.in, k.views);
                go_walk(*k.w, m, *k.b, e, k.in, nullptr, nullptr, k.depth, k.path, k.views, k.redact);
                if (k.w->ran != before && (k.changed() || !k.w->intact())) {
                    k.gone = true;
                    return false;
                }
                return true;
            });
            if (c.gone) {
                throw Changed{};
            }
            b.put(']');
        }

        SGCL_NOINLINE bool json_own_elements(Way& w, Buf& b, const void* p, const ValueOps* ops, const ValueOps* in, int depth, JsonFail& fail,
                                             const RecordPath* path, const ViewLink* views, const Redact* redact) {
            tracked_ptr<const void> version[sgcl::detail::VersionWords];
            if (ops->element_hold == sgcl::detail::ElementHold::version && ops->hold_version) {
                (void)ops->hold_version(p, version);
            }
            struct Ctx {
                Way* w;
                Buf* b;
                const ValueOps* in;
                const ValueOps* ops;
                const void* p;
                size_t count;
                int depth;
                bool first;
                bool gone;
                JsonFail* fail;
                const RecordPath* path;
                const ViewLink* views;
                const Redact* redact;

                // a hashed set whose count changed (as a hashed map's)
                bool changed() const noexcept {
                    return ops->hashed && ops->element_hold != sgcl::detail::ElementHold::version && ops->count(p) != count;
                }
            } c{&w, &b, in, ops, p, ops->hashed ? ops->count(p) : 0, depth + 1, true, false, &fail, path, views, redact};
            ops->for_each(p, &c, [](void* ctx, const void* e) {
                auto& k = *static_cast<Ctx*>(ctx);
                if (!k.first) {
                    k.b->put(',');
                }
                k.first = false;
                const uint64_t before = k.w->ran;   // a value's own code (its text form) counted from here
                const uint64_t m = k.w->below(k.in, k.views);
                if (!json_walk(*k.w, m, *k.b, e, k.in, nullptr, nullptr, k.depth, *k.fail, k.path, k.views, k.redact)) {
                    return false;
                }
                if (k.w->ran != before && (k.changed() || !k.w->intact())) {
                    k.gone = true;
                    return false;
                }
                return true;
            });
            if (c.gone) {
                throw Changed{};
            }
            if (fail.failed) {
                return false;
            }
            b.put(']');
            return true;
        }

        // A getter's value that is not plain (render.h: with_held), in
        // go_entries: a value the getter made walked where it lies, a place
        // on the way a cycle ("..."), a place the program keeps walked from
        // the walk's copy, the place on the way beside the copy, so that a
        // getter giving it again is seen before anything is copied (the
        // re-review of package 1522, N1); the place itself where it cannot
        // be copied
        SGCL_NOINLINE void go_held(Way& w, uint64_t from, Buf& b, const void* p, const MapperTable& t, const MapperEntry& info, int depth,
                                   const RecordPath* path, const ViewLink* below, const Redact* redact) {
            with_held(t, info, p, path, [&] {
                uint64_t m = from;
                w.sure(m);   // the getter ran: the record it is called on again looked at first
                return true;
            }, [&](const void* v, const ValueOps* o, HeldFrom held, const void* place) {
                if (held == HeldFrom::Cycle) {
                    b.put("...", 3);
                    return true;
                }
                RecordPath here{place, o, path};
                if (held == HeldFrom::Copy) {
                    ++w.ran;   // the getter's second value let go of in the copy
                    here.alt = v;
                    here.alt_ops = o;
                }
                go_walk(w, from, b, v, o, &t, &info, depth + 1, &here, below, redact);
                return true;
            });
        }

        // The same in json_entries, emit(v, o, way) writing the entry: a
        // cycle json.Marshal's
        template<class Emit>
        SGCL_NOINLINE void json_held(Way& w, uint64_t from, const void* p, const MapperTable& t, const MapperEntry& info, const RecordPath* path,
                                     Emit& emit, bool& ok, JsonFail& fail) {
            with_held(t, info, p, path, [&] {
                uint64_t m = from;
                w.sure(m);   // the getter ran: the record it is called on again looked at first
                return true;
            }, [&](const void* v, const ValueOps* o, HeldFrom held, const void* place) {
                if (held == HeldFrom::Cycle) {
                    fail.failed = true;
                    fail.cycle = true;
                    ok = false;
                    return false;
                }
                RecordPath here{place, o, path};
                if (held == HeldFrom::Copy) {
                    ++w.ran;   // the getter's second value let go of in the copy
                    here.alt = v;
                    here.alt_ops = o;
                }
                return emit(v, o, &here);
            });
        }

        // A table's entries in %+v: {name:value ...}, each entry's view in
        // force over its value
        void go_entries(Way& w, uint64_t mark, Buf& b, const void* p, const MapperTable& t, int depth, const RecordPath* path, const ViewLink* views,
                        const Redact* redact) {
            b.put('{');
            bool first = true;
            for (const MapperEntry& info : t) {
                if (info.flags & sgcl::detail::NoGet) {
                    continue;
                }
                if (!first) {
                    b.put(' ');
                }
                first = false;
                b.put(info.name);
                b.put(':');
                if (redacted_key(redact, info.name)) [[unlikely]] {
                    b.put(Redacted);
                    continue;
                }
                ViewLink here;
                const ViewLink* below = sgcl::detail::entry_views(views, t, info, here);
                w.sure(mark);
                if (!(info.flags & sgcl::detail::GetsThrough)) [[likely]] {
                    const uint64_t m = w.below(info.ops, below);
                    go_walk(w, m, b, info.at(p), info.ops, &t, &info, depth + 1, path, below, redact);
                    continue;
                }
                const uint64_t from = mark;
                ++w.ran;   // its getter
                if (held_entry(info, below)) {
                    go_held(w, from, b, p, t, info, depth, path, below, redact);
                    ++w.ran;   // the getter's value let go of: its destructor may be the program's code
                    continue;
                }
                auto emit = [&](const void* v, const ValueOps* o) -> bool {
                    go_walk(w, from, b, v, o, &t, &info, depth + 1, path, below, redact);
                    return true;
                };
                sgcl::detail::emit_entry(t, info, p, emit);
                ++w.ran;   // the getter's value let go of: its destructor may be the program's code
            }
            b.put('}');
        }

        // A table's entries as a JSON object (empty and omit_empty: left out)
        bool json_entries(Way& w, uint64_t mark, Buf& b, const void* p, const MapperTable& t, int depth, JsonFail& fail, const RecordPath* path,
                          const ViewLink* views, const Redact* redact) {
            b.put('{');
            bool first = true;
            for (const MapperEntry& info : t) {
                if (info.flags & sgcl::detail::NoGet) {
                    continue;
                }
                ViewLink here;
                const ViewLink* below = sgcl::detail::entry_views(views, t, info, here);
                bool ok = true;
                const bool hit = redacted_key(redact, info.name);
                const bool got = info.flags & sgcl::detail::GetsThrough;
                w.sure(mark);
                const uint64_t from = mark;
                if (got) {
                    ++w.ran;   // its getter
                }
                auto emit = [&](const void* v, const ValueOps* o, const RecordPath* way) -> bool {
                    const uint64_t m = got ? from : w.below(o, below);
                    if (info.flags & sgcl::detail::OmitEmpty) {
                        if (!empty_plain(o)) {
                            ++w.ran;   // the type's own empty() or == T{}: v checked again before it is read
                        }
                        if (o->is_empty(v)) {
                            return true;
                        }
                    }
                    if (!first) {
                        b.put(',');
                    }
                    first = false;
                    json_string(b, info.name.data(), info.name.size(), true);
                    b.put(':');
                    if (hit) [[unlikely]] {
                        json_string(b, Redacted.data(), Redacted.size());
                        return true;
                    }
                    ok = json_walk(w, m, b, v, o, &t, &info, depth + 1, fail, way, below, redact);
                    return ok;
                };
                if (!got) [[likely]] {
                    emit(info.at(p), info.ops, path);
                } else if (held_entry(info, below)) {
                    json_held(w, from, p, t, info, path, emit, ok, fail);
                    ++w.ran;   // the getter's value let go of: its destructor may be the program's code
                } else {
                    sgcl::detail::emit_entry(t, info, p, [&](const void* v, const ValueOps* o) { return emit(v, o, path); });
                    ++w.ran;   // the getter's value let go of: its destructor may be the program's code
                }
                if (!ok) {
                    return false;
                }
            }
            b.put('}');
            return true;
        }

        void go_walk(Way& w, uint64_t mark, Buf& b, const void* p, const ValueOps* ops, const MapperTable* l, const MapperEntry* f, int depth,
                     const RecordPath* path, const ViewLink* views, const Redact* redact) {
            if (w.cut(ops, depth, views)) {
                b.put("...", 3);
                return;
            }
            w.sure(mark);
            if (views && ops->kind != ValueKind::optional && ops->kind != ValueKind::pointer && ops->kind != ValueKind::record) [[unlikely]] {
                if (const MapperTable* t = sgcl::detail::find_view(views, ops)) {
                    if (sgcl::detail::writes_value_form(*t)) {
                        std::string text;
                        sgcl::detail::value_text(p, ops, nullptr, nullptr, text, true, t);
                        b.put(text);
                        return;
                    }
                    if (t->count) {
                        go_entries(w, mark, b, p, *t, depth, path, views, redact);   // a scalar's representations
                        return;
                    }
                }
            }
            switch (ops->kind) {
                case ValueKind::boolean:
                    b.put(ops->get_bool(p) ? std::string_view("true") : std::string_view("false"));
                    return;
                case ValueKind::signed_integer:
                    put_int(b, ops->get_int(p));
                    return;
                case ValueKind::unsigned_integer:
                    put_uint(b, ops->get_uint(p));
                    return;
                case ValueKind::floating: {
                    char* o = b.reserve(FloatTextSize);
                    b.commit(float_text(o, ops->get_double(p)));
                    return;
                }
                case ValueKind::string:
                case ValueKind::text: {
                    string keep;
                    b.put(chars_of(p, ops, keep));
                    return;
                }
                case ValueKind::enumeration: {
                    std::string_view name;
                    if (enum_name(p, ops, l, f, name)) {
                        b.put(name);
                    } else {
                        put_int(b, ops->get_int(p));
                    }
                    return;
                }
                case ValueKind::optional:
                case ValueKind::pointer: {
                    if (!ops->has_value(p)) {
                        b.put("<nil>", 5);
                        return;
                    }
                    const void* q = ops->value(p);
                    if (ops->kind == ValueKind::pointer) {   // a pointer back to a value on the way: a cycle
                        if (path && path->holds(q, ops->inner())) {
                            b.put("...", 3);
                            return;
                        }
                        const tracked_ptr<const void> held = ops->pointer_of(p);   // the program's code may let go of it
                        const RecordPath here{q, ops->inner(), path};
                        go_walk(w, mark, b, q, ops->inner(), l, f, depth + 1, &here, views, redact);
                        return;
                    }
                    Inside in(w, Open{p, ops, q, 0, Open::Optional});
                    go_walk(w, mark, b, q, ops->inner(), l, f, depth + 1, path, views, redact);
                    return;
                }
                case ValueKind::record: {
                    if (ops->per_object) {
                        ++w.ran;   // its describe
                    }
                    const MapperTable* t = record_table_at(p, ops, views, w.frames, depth);
                    w.sure(mark);
                    if (!t || sgcl::detail::writes_value_form(*t)) {
                        // no view, or one of one value: its text
                        std::string text;
                        sgcl::detail::value_text(p, ops, nullptr, nullptr, text, true, t);
                        b.put(text);
                        return;
                    }
                    go_entries(w, mark, b, p, *t, depth, path, views, redact);
                    return;
                }
                case ValueKind::sequence:
                case ValueKind::set:
                case ValueKind::fixed: {
                    b.put('[');
                    const ValueOps* in = ops->inner();
                    if (Way::plain(in, views)) {
                        // elements that run none of the program's code: the
                        // container's own iteration, nothing runs inside it
                        struct Ctx {
                            Way* w;
                            Buf* b;
                            const ValueOps* in;
                            uint64_t mark;
                            int depth;
                            bool first;
                            const RecordPath* path;
                            const ViewLink* views;
                            const Redact* redact;
                        } c{&w, &b, in, mark, depth + 1, true, path, views, redact};
                        // rules-lint: ok P6: elements that write plain (writes_plain): the callback runs nothing of the program
                        ops->for_each(p, &c, [](void* ctx, const void* e) {
                            auto& k = *static_cast<Ctx*>(ctx);
                            if (!k.first) {
                                k.b->put(' ');
                            }
                            k.first = false;
                            go_walk(*k.w, k.mark, *k.b, e, k.in, nullptr, nullptr, k.depth, k.path, k.views, k.redact);
                            return true;
                        });
                        b.put(']');
                        return;
                    }
                    if (ops->element_of) {
                        // by index, the count read again at each element, the
                        // element noted while it is written
                        for (size_t i = 0;; ++i) {
                            w.sure(mark);
                            const size_t n = ops->count(p);
                            if (i >= n) {
                                break;
                            }
                            if (i) {
                                b.put(' ');
                            }
                            const ValueOps* eo = nullptr;
                            const void* first = ops->element_of(p, 0, &eo);
                            const void* e = i ? ops->element_of(p, i, &eo) : first;
                            Inside inside(w, Open{p, ops, first, n, Open::Element});
                            const uint64_t m = w.below(eo, views);
                            go_walk(w, m, b, e, eo, nullptr, nullptr, depth + 1, path, views, redact);
                        }
                        b.put(']');
                        return;
                    }
                    if (ops->element_hold == sgcl::detail::ElementHold::node && ops->for_each_held) {
                        go_held_elements(w, mark, b, p, ops, in, depth, path, views, redact);
                        return;
                    }
                    // a program's own container (by calls), an immutable one (its version held)
                    go_own_elements(w, b, p, ops, in, depth, path, views, redact);
                    return;
                }
                case ValueKind::tuple: {
                    b.put('[');
                    for (size_t i = 0; i < ops->fixed_count; ++i) {
                        if (i) {
                            b.put(' ');
                        }
                        w.sure(mark);
                        const ValueOps* e = nullptr;
                        const void* q = ops->element_of(p, i, &e);
                        const uint64_t m = w.below(e, views);
                        go_walk(w, m, b, q, e, nullptr, nullptr, depth + 1, path, views, redact);
                    }
                    b.put(']');
                    return;
                }
                case ValueKind::map: {
                    b.put("map[", 4);
                    const ValueOps* in = ops->inner();
                    const bool key_code = key_runs_code(ops->key());
                    if (!key_code && Way::plain(in, views)) {   // the type's answer: no key's text made before the map's form is chosen
                        // values that run none of the program's code, keys of
                        // the library's kinds (a string, an integer, a truth):
                        // core's sorted_plain iteration, nothing runs across
                        // the places it gathers (DESIGN 1550: the held form,
                        // EntryOrder::sorted, would refuse a program's map
                        // without find whose entries cannot be copied)
                        GoTextCtx c{&b, in, depth + 1, true, path, views, redact};
                        ops->for_each_entry_in(p, &c, [](void* ctx, std::string_view key, const void* v) {
                            auto& k = *static_cast<GoTextCtx*>(ctx);
                            if (!k.first) {
                                k.b->put(' ');
                            }
                            k.first = false;
                            k.b->put(key);
                            k.b->put(':');
                            if (redacted_key(k.redact, key)) [[unlikely]] {
                                k.b->put(Redacted);
                                return true;
                            }
                            Way none;   // a plain value: no place of the walk read below it
                            go_walk(none, 0, *k.b, v, k.ops, nullptr, nullptr, k.depth, k.path, k.views, k.redact);
                            return true;
                        }, sgcl::detail::EntryOrder::sorted_plain);
                        b.put(']');
                        return;
                    }
                    if (held_keys(ops)) {
                        go_held_map(w, mark, b, p, ops, in, key_code, depth, path, views, redact);   // the library's node maps: each entry held (DESIGN 1544)
                        return;
                    }
                    // a program's own map, std's, a flat or an immutable one; a key with JSON of its own
                    go_map(w, b, p, ops, in, key_code, depth, path, views, redact);
                    return;
                }
                case ValueKind::variant: {
                    const ValueOps* e = nullptr;
                    const void* q = ops->alternative(p, &e);
                    if (!q) {   // valueless by an exception: no alternative to write
                        b.put("<valueless>", 11);
                        return;
                    }
                    Inside in(w, Open{p, ops, q, ops->index(p), Open::Variant});
                    go_walk(w, mark, b, q, e, nullptr, nullptr, depth + 1, path, views, redact);
                    return;
                }
                case ValueKind::json:
                case ValueKind::custom_json: {
                    auto t = encoding::json::stringify(redact ? redacted_document(ops->to_json(p), *redact) : ops->to_json(p));
                    if (t) {
                        b.put(t->data(), t->size());
                    }
                    return;
                }
            }
        }

        bool json_walk(Way& w, uint64_t mark, Buf& b, const void* p, const ValueOps* ops, const MapperTable* l, const MapperEntry* f, int depth,
                       JsonFail& fail, const RecordPath* path, const ViewLink* views, const Redact* redact) {
            if (w.cut(ops, depth, views)) {
                fail.failed = true;
                fail.cycle = true;
                return false;
            }
            w.sure(mark);
            if (views && ops->kind != ValueKind::optional && ops->kind != ValueKind::pointer && ops->kind != ValueKind::record) [[unlikely]] {
                if (const MapperTable* t = sgcl::detail::find_view(views, ops)) {
                    if (sgcl::detail::writes_value_form(*t)) {
                        std::string text;
                        sgcl::detail::value_text(p, ops, nullptr, nullptr, text, true, t);
                        json_string(b, text.data(), text.size(), true);
                        return true;
                    }
                    if (t->count) {
                        return json_entries(w, mark, b, p, *t, depth, fail, path, views, redact);   // a scalar's representations
                    }
                }
            }
            switch (ops->kind) {
                case ValueKind::boolean:
                    b.put(ops->get_bool(p) ? std::string_view("true") : std::string_view("false"));
                    return true;
                case ValueKind::signed_integer:
                    put_int(b, ops->get_int(p));
                    return true;
                case ValueKind::unsigned_integer:
                    put_uint(b, ops->get_uint(p));
                    return true;
                case ValueKind::floating: {
                    double d = ops->get_double(p);
                    if (!std::isfinite(d)) {
                        fail.failed = true;
                        fail.value = d;
                        return false;
                    }
                    char* o = b.reserve(FloatTextSize);
                    b.commit(float_json(o, d));
                    return true;
                }
                case ValueKind::string:
                case ValueKind::text: {
                    string keep;
                    auto t = chars_of(p, ops, keep);
                    json_string(b, t.data(), t.size(), true);
                    return true;
                }
                case ValueKind::enumeration: {
                    std::string_view name;
                    if (enum_name(p, ops, l, f, name)) {
                        json_string(b, name.data(), name.size(), true);
                    } else {
                        put_int(b, ops->get_int(p));
                    }
                    return true;
                }
                case ValueKind::optional:
                case ValueKind::pointer: {
                    if (!ops->has_value(p)) {
                        b.put("null", 4);
                        return true;
                    }
                    const void* q = ops->value(p);
                    if (ops->kind == ValueKind::pointer) {   // a pointer back to a value on the way: json.Marshal's cycle
                        if (path && path->holds(q, ops->inner())) {
                            fail.failed = true;
                            fail.cycle = true;
                            return false;
                        }
                        const tracked_ptr<const void> held = ops->pointer_of(p);   // the program's code may let go of it
                        const RecordPath here{q, ops->inner(), path};
                        return json_walk(w, mark, b, q, ops->inner(), l, f, depth + 1, fail, &here, views, redact);
                    }
                    Inside in(w, Open{p, ops, q, 0, Open::Optional});
                    return json_walk(w, mark, b, q, ops->inner(), l, f, depth + 1, fail, path, views, redact);
                }
                case ValueKind::record: {
                    if (ops->per_object) {
                        ++w.ran;   // its describe
                    }
                    const MapperTable* t = record_table_at(p, ops, views, w.frames, depth);
                    w.sure(mark);
                    if (!t || sgcl::detail::writes_value_form(*t)) {
                        // no view, or one of one value: its text
                        std::string text;
                        sgcl::detail::value_text(p, ops, nullptr, nullptr, text, true, t);
                        json_string(b, text.data(), text.size(), true);
                        return true;
                    }
                    return json_entries(w, mark, b, p, *t, depth, fail, path, views, redact);
                }
                case ValueKind::sequence:
                case ValueKind::set:
                case ValueKind::fixed: {
                    b.put('[');
                    const ValueOps* in = ops->inner();
                    if (Way::plain(in, views)) {
                        // elements that run none of the program's code: the
                        // container's own iteration, nothing runs inside it
                        struct Ctx {
                            Way* w;
                            Buf* b;
                            const ValueOps* in;
                            uint64_t mark;
                            int depth;
                            bool first;
                            JsonFail* fail;
                            const RecordPath* path;
                            const ViewLink* views;
                            const Redact* redact;
                        } c{&w, &b, in, mark, depth + 1, true, &fail, path, views, redact};
                        // rules-lint: ok P6: elements that write plain (writes_plain): the callback runs nothing of the program
                        ops->for_each(p, &c, [](void* ctx, const void* e) {
                            auto& k = *static_cast<Ctx*>(ctx);
                            if (!k.first) {
                                k.b->put(',');
                            }
                            k.first = false;
                            return json_walk(*k.w, k.mark, *k.b, e, k.in, nullptr, nullptr, k.depth, *k.fail, k.path, k.views, k.redact);
                        });
                        if (fail.failed) {
                            return false;
                        }
                        b.put(']');
                        return true;
                    }
                    if (ops->element_of) {
                        // by index, the count read again at each element, the
                        // element noted while it is written
                        for (size_t i = 0;; ++i) {
                            w.sure(mark);
                            const size_t n = ops->count(p);
                            if (i >= n) {
                                break;
                            }
                            if (i) {
                                b.put(',');
                            }
                            const ValueOps* eo = nullptr;
                            const void* first = ops->element_of(p, 0, &eo);
                            const void* e = i ? ops->element_of(p, i, &eo) : first;
                            Inside inside(w, Open{p, ops, first, n, Open::Element});
                            const uint64_t m = w.below(eo, views);
                            if (!json_walk(w, m, b, e, eo, nullptr, nullptr, depth + 1, fail, path, views, redact)) {
                                return false;
                            }
                        }
                        b.put(']');
                        return true;
                    }
                    if (ops->element_hold == sgcl::detail::ElementHold::node && ops->for_each_held) {
                        return json_held_elements(w, mark, b, p, ops, in, depth, fail, path, views, redact);
                    }
                    // a program's own container (by calls), an immutable one (its version held)
                    return json_own_elements(w, b, p, ops, in, depth, fail, path, views, redact);
                }
                case ValueKind::tuple: {
                    b.put('[');
                    for (size_t i = 0; i < ops->fixed_count; ++i) {
                        if (i) {
                            b.put(',');
                        }
                        w.sure(mark);
                        const ValueOps* e = nullptr;
                        const void* q = ops->element_of(p, i, &e);
                        const uint64_t m = w.below(e, views);
                        if (!json_walk(w, m, b, q, e, nullptr, nullptr, depth + 1, fail, path, views, redact)) {
                            return false;
                        }
                    }
                    b.put(']');
                    return true;
                }
                case ValueKind::map: {
                    b.put('{');
                    const ValueOps* in = ops->inner();
                    const bool key_code = key_runs_code(ops->key());
                    const bool sorted = ops->hashed;   // a hashed map in the order of its keys' texts, as json.Marshal writes it
                    if (!key_code && Way::plain(in, views)) {   // the type's answer: no key's text made before the map's form is chosen
                        // values that run none of the program's code, keys of
                        // the library's kinds: core's iteration, sorted_plain
                        // for a hashed map, nothing runs across the places it
                        // gathers (DESIGN 1550, as in go_walk)
                        JsonAnyCtx c{&b, in, depth + 1, true, &fail, path, views, redact};
                        ops->for_each_entry_in(p, &c, [](void* ctx, std::string_view key, const void* v) {
                            auto& k = *static_cast<JsonAnyCtx*>(ctx);
                            if (!k.first) {
                                k.b->put(',');
                            }
                            k.first = false;
                            json_string(*k.b, key.data(), key.size(), true);
                            k.b->put(':');
                            if (redacted_key(k.redact, key)) [[unlikely]] {
                                json_string(*k.b, Redacted.data(), Redacted.size());
                                return true;
                            }
                            Way none;   // a plain value: no place of the walk read below it
                            return json_walk(none, 0, *k.b, v, k.ops, nullptr, nullptr, k.depth, *k.fail, k.path, k.views, k.redact);
                        }, sorted ? sgcl::detail::EntryOrder::sorted_plain : sgcl::detail::EntryOrder::unsorted);
                        if (fail.failed) {
                            return false;
                        }
                        b.put('}');
                        return true;
                    }
                    if (held_keys(ops)) {
                        // the library's node maps: each entry held (DESIGN 1544)
                        return json_held_map(w, mark, b, p, ops, in, key_code, sorted, depth, fail, path, views, redact);
                    }
                    // a program's own map, std's, a flat or an immutable one; a key with JSON of its own
                    return json_map(w, b, p, ops, in, key_code, sorted, depth, fail, path, views, redact);
                }
                case ValueKind::variant: {
                    const ValueOps* e = nullptr;
                    const void* q = ops->alternative(p, &e);
                    if (!q) {   // valueless by an exception: refused, as cbor's encode refuses it
                        fail.failed = true;
                        fail.valueless = true;
                        return false;
                    }
                    Inside in(w, Open{p, ops, q, ops->index(p), Open::Variant});
                    return json_walk(w, mark, b, q, e, nullptr, nullptr, depth + 1, fail, path, views, redact);
                }
                case ValueKind::json:
                case ValueKind::custom_json: {
                    auto t = encoding::json::stringify(redact ? redacted_document(ops->to_json(p), *redact) : ops->to_json(p));
                    if (t) {
                        b.put(t->data(), t->size());
                    } else {
                        b.put("null", 4);
                    }
                    return true;
                }
            }
            return true;
        }
    }

    // What a walk does when it finds that the program's code changed the
    // value under it (DESIGN 1522, the owner's choice of entry 1529): the
    // value written as this text from where it begins, a described type's
    // group in its place by its writer (changed_mark), nothing thrown
    namespace {
        constexpr std::string_view ChangedText = "!ERROR:slog: the program's code changed the value while it was written";
    }

    constinit const char ChangedKey[7] = "!ERROR";

    void changed_value(Value& v) noexcept {
        set_string(v, ChangedText.data(), ChangedText.size());
    }

    void changed_attr(Attr& a) noexcept {
        a.key = ChangedKey;
        a.key_n = 6;
        changed_value(a.value);
    }

    void go_text(Buf& b, const void* p, const ValueOps* ops, const MapperTable* l, const MapperEntry* f, int depth, const RecordPath* path, const ViewLink* views,
                 const Redact* redact) {
        const size_t at = b.size();
        if (!kept_intact()) [[unlikely]] {   // a value under a kept Record whose optional the program's code emptied (a hook, a getter)
            b.put(ChangedText);
            return;
        }
        Way w;
        try {
            go_walk(w, 0, b, p, ops, l, f, depth, path, views, redact);
        } catch (const Changed&) {
            b.resize_down(at);   // the value's whole text: what was written of it taken back
            b.put(ChangedText);
        }
    }

    bool json_any(Buf& b, const void* p, const ValueOps* ops, const MapperTable* l, const MapperEntry* f, int depth, JsonFail& fail,
                  const RecordPath* path, const ViewLink* views, const Redact* redact) {
        if (!kept_intact()) [[unlikely]] {   // a value under a kept Record whose optional the program's code emptied (a hook, a getter)
            fail.failed = true;
            fail.changed = true;
            return false;
        }
        Way w;
        try {
            return json_walk(w, 0, b, p, ops, l, f, depth, fail, path, views, redact);
        } catch (const Changed&) {
            fail.failed = true;   // the caller takes the value back and writes json_error's text
            fail.changed = true;
            return false;
        }
    }

    void json_error(Buf& b, const JsonFail& fail) noexcept {
        Buf& out = b;
        char text[64];
        size_t n;
        if (fail.cycle) {
            static constexpr std::string_view Cycle = "!ERROR:json: unsupported value: encountered a cycle";
            json_string(out, Cycle.data(), Cycle.size());
            return;
        }
        if (fail.valueless) {
            static constexpr std::string_view Valueless = "!ERROR:json: unsupported value: valueless variant";
            json_string(out, Valueless.data(), Valueless.size());
            return;
        }
        if (fail.changed) {
            json_string(out, ChangedText.data(), ChangedText.size());
            return;
        }
        static constexpr std::string_view Head = "!ERROR:json: unsupported value: ";
        sgcl::detail::copy_bytes(text, Head.data(), Head.size());
        n = Head.size() + float_text(text + Head.size(), fail.value);
        json_string(out, text, n);
    }

    string document_text(const Value& v, const Redact* redact) {
        const encoding::json& doc = *static_cast<const encoding::json*>(v.obj.p);   // only a json is a Document (value.h)
        return redact ? redacted_document(doc, *redact).to_string() : doc.to_string();
    }

    std::string_view formatted(Buf& tmp, const Value& v) {
        tmp.clear();
        constexpr size_t First = 128;
        char* at = tmp.reserve(First);
        size_t n = v.fmt.fn(v.fmt.p, at, First);
        if (n > First) {
            at = tmp.reserve(n);
            n = v.fmt.fn(v.fmt.p, at, n);
        }
        tmp.commit(n);
        return tmp.view();
    }

    void text_value(Lines& w, const Value& v) {
        Buf& b = w.line;
        switch (v.kind) {
            case Kind::Null:
                b.put("<nil>", 5);
                return;
            case Kind::Bool:
                b.put(v.b ? std::string_view("true") : std::string_view("false"));
                return;
            case Kind::Int:
                put_int(b, v.i);
                return;
            case Kind::Uint:
                put_uint(b, v.u);
                return;
            case Kind::Float: {
                char* o = b.reserve(FloatTextSize);
                b.commit(float_text(o, v.d));
                return;
            }
            case Kind::String:
                text_string(b, v.s.p, v.s.n);
                return;
            case Kind::Duration: {
                char* o = b.reserve(DurationTextSize);
                b.commit(duration_text(o, v.ns));
                return;
            }
            case Kind::Time: {
                char* o = b.reserve(TimeTextSize);
                b.commit(time_text(o, v.ns, v.offset));
                return;
            }
            case Kind::Formatted: {
                auto t = formatted(w.tmp, v);
                text_string(b, t.data(), t.size());
                return;
            }
            case Kind::Document: {
                string t = document_text(v, w.redact);
                text_string(b, t.data(), t.size());
                return;
            }
            case Kind::Any: {
                w.tmp.clear();
                go_text(w.tmp, v.obj.p, v.obj.ops, nullptr, nullptr, 0, nullptr, v.view, w.redact);
                text_string(b, w.tmp.data(), w.tmp.size());
                return;
            }
            case Kind::Owned:
                text_string(b, v.s.p + v.s.n, v.count);
                return;
            case Kind::Group:
            case Kind::Record:
            case Kind::Splice:
                return;
        }
    }

    void text_key(Buf& b, const Buf& prefix, const char* key, size_t n) noexcept {
        const bool quote = (prefix.size() == 0 && n == 0) || text_needs_quoting(key, n)
                        || (prefix.size() && text_needs_quoting(prefix.data(), prefix.size()));
        if (!quote) {
            b.put(prefix.data(), prefix.size());
            b.put(key, n);
            return;
        }
        b.put('"');
        text_escaped(b, prefix.data(), prefix.size());
        text_escaped(b, key, n);
        b.put('"');
    }

    bool text_attrs(Lines& w, const Attr* a, size_t n, const Tail& t) {
        const WalkChains chains;   // a log call inside another's walk looks at none of its optionals (DESIGN 1522, N2)
        bool any = false;
        for (size_t i = 0; i < n; ++i) {
            if (a[i].value.kind == Kind::Splice) {
                for (size_t k = 0; k < t.n; ++k) {
                    any |= text_attr(w, t.a[k], t);
                }
            } else {
                any |= text_attr(w, a[i], t);
            }
        }
        return any;
    }

    Attr changed_group(const Attr& a) noexcept {
        Attr r;
        r.key = a.key_n ? a.key : ChangedKey;
        r.key_n = a.key_n ? a.key_n : 6;
        changed_value(r.value);
        return r;
    }

    Attr redacted_group(const Attr& a) noexcept {
        Attr r;
        r.key = a.key;
        r.key_n = a.key_n;
        set_string(r.value, Redacted.data(), Redacted.size());
        return r;
    }

    namespace {
        // A leaf attribute through the hook (options::replace_attr): kept,
        // dropped, replaced by what the hook gave (written without the hook:
        // one pass, and redacted as any other), or kept with what the hook
        // threw beside it
        template<class Write>
        bool hooked_leaf(Lines& w, const Attr& leaf, const Tail& t, int depth, const RecordPath* path, Write&& write) {
            // after redaction: a key on the list shows the hook [REDACTED],
            // never the value
            Attr redacted;
            const bool hit = w.redact && w.redact->hit(leaf.key, leaf.key_n);
            if (hit) [[unlikely]] {
                redacted.key = leaf.key;
                redacted.key_n = leaf.key_n;
                set_string(redacted.value, Redacted.data(), Redacted.size());
            }
            const Attr& a = hit ? redacted : leaf;
            HookOutcome o = call_hook(w, a);
            if (!kept_intact()) [[unlikely]] {
                // the hook emptied an optional holding the group being
                // written: the leaf may lie in it; the group's walk puts the
                // error's text in the group's place at its next look
                return false;
            }
            switch (o.k) {
                case HookOutcome::kind::allow: {
                    const void* hook = w.hook;
                    w.hook = nullptr;   // the leaf as it is: not asked again
                    const bool any = write(a, t, depth, path);
                    w.hook = hook;
                    return any;
                }
                case HookOutcome::kind::deny:
                    return false;
                case HookOutcome::kind::replace: {
                    const void* hook = w.hook;
                    w.hook = nullptr;
                    const bool any = write(*o.replacement, Tail{}, depth, path);
                    w.hook = hook;
                    return any;
                }
                case HookOutcome::kind::threw: {
                    const void* hook = w.hook;
                    w.hook = nullptr;
                    bool any = write(a, t, depth, path);
                    Attr e;
                    e.key = "!replace_attr";
                    e.key_n = 13;
                    set_string(e.value, o.error.data(), o.error.size());
                    any |= write(e, Tail{}, depth, path);
                    w.hook = hook;
                    return any;
                }
            }
            return false;
        }

        // A group's name entered, for the hook's path, while a hook is set
        struct GroupEntered {
            Lines& w;
            bool pushed;

            GroupEntered(Lines& lines, const Attr& a) noexcept
            : w(lines)
            , pushed(lines.hook && lines.groups && a.key_n) {
                if (pushed) {
                    w.groups->push_back(GroupName{a.key, a.key_n});
                }
            }

            ~GroupEntered() {
                if (pushed) {
                    w.groups->pop_back();
                }
            }
        };
    }

    namespace {
        // The leaves through the hook, out of the writers' way (a record
        // without a hook pays one test of the pointer)
        SGCL_NOINLINE bool text_leaf_hooked(Lines& w, const Attr& a, const Tail& t, int depth, const RecordPath* path) {
            return hooked_leaf(w, a, t, depth, path, [&w](const Attr& x, const Tail& tx, int dx, const RecordPath* px) {
                return text_attr(w, x, tx, dx, px);
            });
        }

        // A named group while a hook is set: its name on the hook's path;
        // what the hook leaves of it decides whether it is written (all of
        // it dropped: no empty object); changed: the program's code changed
        // the group while it was written, its text left for the caller to
        // take back
        SGCL_NOINLINE bool json_group_hooked(Lines& w, const Attr& a, bool& first, const Tail& t, int d, const RecordPath* below, bool& changed) {
            Buf& b = w.line;
            GroupEntered entered(w, a);
            const size_t mark = b.size();
            const bool was_first = first;
            if (!first) {
                b.put(',');
            }
            first = false;
            json_string(b, a.key, a.key_n);
            b.put(":{", 2);
            bool inner = true;
            bool any = false;
            for_each_child(a.value, t, below, [&](const Attr& c) {
                if (changed_mark(c)) [[unlikely]] {
                    changed = true;
                    return;
                }
                any |= json_attr(w, c, inner, t, d, below);
            });
            if (changed) [[unlikely]] {
                return false;
            }
            if (!any) {
                b.resize_down(mark);
                first = was_first;
                return false;
            }
            b.put('}');
            return true;
        }

        SGCL_NOINLINE bool json_leaf_hooked(Lines& w, const Attr& a, bool& first, const Tail& t, int depth, const RecordPath* path) {
            return hooked_leaf(w, a, t, depth, path, [&w, &first](const Attr& x, const Tail& tx, int dx, const RecordPath* px) {
                return json_attr(w, x, first, tx, dx, px);
            });
        }

        // A group the program's code changed while it was written: what was
        // written of it taken back (from at), the error's text in its place;
        // out of the writers' frames, which then keep no Attr of their own
        SGCL_NOINLINE bool text_changed(Lines& w, const Attr& a, size_t at, const Tail& t, int depth, const RecordPath* path) {
            w.line.resize_down(at);
            return text_attr(w, changed_group(a), t, depth, path);
        }

        SGCL_NOINLINE bool json_changed(Lines& w, const Attr& a, bool& first, bool was_first, size_t at, const Tail& t, int depth,
                                        const RecordPath* path) {
            w.line.resize_down(at);
            first = was_first;
            return json_attr(w, changed_group(a), first, t, depth, path);
        }
    }

    bool text_attr(Lines& w, const Attr& a, const Tail& t, int depth, const RecordPath* path) {
        if (is_empty_attr(a)) {
            return false;
        }
        if (on_path(a.value, path)) {   // a cycle: "...", as go_text writes one
            w.line.put(' ');
            text_key(w.line, w.prefix, a.key, a.key_n);
            w.line.put("=...", 4);
            return true;
        }
        if (is_groupish(a.value)) {
            if (record_cut(a.value, depth) || group_empty(a.value, t, depth, path)) {
                return false;
            }
            if (a.key_n && w.redact && w.redact->hit(a.key, a.key_n)) [[unlikely]] {
                return text_attr(w, redacted_group(a), Tail{}, depth, path);   // the whole value, its fields never looked at
            }
            const size_t at = w.line.size();
            size_t mark = w.prefix.size();
            if (a.key_n) {
                w.prefix.put(a.key, a.key_n);
                w.prefix.put('.');
            }
            bool any = false;
            bool changed = false;
            {
                GroupEntered entered(w, a);
                const int d = child_depth(a.value, depth);
                RecordPath here;
                const RecordPath* below = path_below(a.value, path, here);
                for_each_child(a.value, t, below, [&](const Attr& c) {
                    if (changed_mark(c)) [[unlikely]] {
                        changed = true;
                        return;
                    }
                    any |= text_attr(w, c, t, d, below);
                });
            }
            w.prefix.resize_down(mark);
            if (changed) [[unlikely]] {
                return text_changed(w, a, at, t, depth, path);
            }
            return any;
        }
        if (w.hook) [[unlikely]] {
            return text_leaf_hooked(w, a, t, depth, path);
        }
        w.line.put(' ');
        text_key(w.line, w.prefix, a.key, a.key_n);
        w.line.put('=');
        if (w.redact && w.redact->hit(a.key, a.key_n)) [[unlikely]] {
            w.line.put(Redacted);
        } else {
            text_value(w, a.value);
        }
        return true;
    }

    void json_value(Lines& w, const Value& v) {
        Buf& b = w.line;
        switch (v.kind) {
            case Kind::Null:
                b.put("null", 4);
                return;
            case Kind::Bool:
                b.put(v.b ? std::string_view("true") : std::string_view("false"));
                return;
            case Kind::Int:
                put_int(b, v.i);
                return;
            case Kind::Uint:
                put_uint(b, v.u);
                return;
            case Kind::Float: {
                if (!std::isfinite(v.d)) {
                    JsonFail f;
                    f.failed = true;
                    f.value = v.d;
                    json_error(b, f);
                    return;
                }
                char* o = b.reserve(FloatTextSize);
                b.commit(float_json(o, v.d));
                return;
            }
            case Kind::String:
                json_string(b, v.s.p, v.s.n);
                return;
            case Kind::Duration:
                put_int(b, v.ns);
                return;
            case Kind::Time: {
                char* o = b.reserve(TimeTextSize + 2);
                o[0] = '"';
                size_t n = time_json(o + 1, v.ns, v.offset);
                o[n + 1] = '"';
                b.commit(n + 2);
                return;
            }
            case Kind::Formatted: {
                auto t = formatted(w.tmp, v);
                json_string(b, t.data(), t.size());
                return;
            }
            case Kind::Document: {   // a string, as its to_string() was
                string t = document_text(v, w.redact);
                json_string(b, t.data(), t.size());
                return;
            }
            case Kind::Any: {
                size_t mark = b.size();
                JsonFail fail;
                if (!json_any(b, v.obj.p, v.obj.ops, nullptr, nullptr, 0, fail, nullptr, v.view, w.redact)) {
                    b.resize_down(mark);
                    json_error(b, fail);
                }
                return;
            }
            case Kind::Owned:
                b.put(v.s.p, v.s.n);
                return;
            case Kind::Group:
            case Kind::Record:
            case Kind::Splice:
                return;
        }
    }

    bool json_attrs(Lines& w, const Attr* a, size_t n, bool& first, const Tail& t) {
        const WalkChains chains;   // a log call inside another's walk looks at none of its optionals (DESIGN 1522, N2)
        bool any = false;
        for (size_t i = 0; i < n; ++i) {
            if (a[i].value.kind == Kind::Splice) {
                for (size_t k = 0; k < t.n; ++k) {
                    any |= json_attr(w, t.a[k], first, t);
                }
            } else {
                any |= json_attr(w, a[i], first, t);
            }
        }
        return any;
    }

    bool json_attr(Lines& w, const Attr& a, bool& first, const Tail& t, int depth, const RecordPath* path) {
        if (is_empty_attr(a)) {
            return false;
        }
        Buf& b = w.line;
        if (on_path(a.value, path)) {   // a cycle: json.Marshal's error, as json_any writes it
            if (!first) {
                b.put(',');
            }
            first = false;
            json_string(b, a.key, a.key_n);
            b.put(':');
            JsonFail cycle;
            cycle.failed = true;
            cycle.cycle = true;
            json_error(b, cycle);
            return true;
        }
        if (is_groupish(a.value)) {
            if (record_cut(a.value, depth) || group_empty(a.value, t, depth, path)) {
                return false;
            }
            if (a.key_n && w.redact && w.redact->hit(a.key, a.key_n)) [[unlikely]] {
                return json_attr(w, redacted_group(a), first, Tail{}, depth, path);
            }
            const int d = child_depth(a.value, depth);
            RecordPath here;
            const RecordPath* below = path_below(a.value, path, here);
            const size_t at = b.size();
            const bool was_first = first;
            bool changed = false;
            if (!a.key_n) {
                bool any = false;
                for_each_child(a.value, t, below, [&](const Attr& c) {
                    if (changed_mark(c)) [[unlikely]] {
                        changed = true;
                        return;
                    }
                    any |= json_attr(w, c, first, t, d, below);
                });
                if (!changed) [[likely]] {
                    return any;
                }
            } else if (w.hook) [[unlikely]] {
                const bool any = json_group_hooked(w, a, first, t, d, below, changed);
                if (!changed) [[likely]] {
                    return any;
                }
            } else {
                if (!first) {
                    b.put(',');
                }
                first = false;
                json_string(b, a.key, a.key_n);
                b.put(":{", 2);
                bool inner = true;
                for_each_child(a.value, t, below, [&](const Attr& c) {
                    if (changed_mark(c)) [[unlikely]] {
                        changed = true;
                        return;
                    }
                    json_attr(w, c, inner, t, d, below);
                });
                if (!changed) [[likely]] {
                    b.put('}');
                    return true;
                }
            }
            return json_changed(w, a, first, was_first, at, t, depth, path);
        }
        if (w.hook) [[unlikely]] {
            return json_leaf_hooked(w, a, first, t, depth, path);
        }
        if (!first) {
            b.put(',');
        }
        first = false;
        json_string(b, a.key, a.key_n);
        b.put(':');
        if (w.redact && w.redact->hit(a.key, a.key_n)) [[unlikely]] {
            json_string(b, Redacted.data(), Redacted.size());
        } else {
            json_value(w, a.value);
        }
        return true;
    }

    bool reads_plain(const Value& v) {
        switch (v.kind) {
            case Kind::Record:
            case Kind::Any:
                return writes_plain(v.obj.ops, v.view);
            default:
                return false;
        }
    }

    namespace {
        // attrs_hold's look at one attribute that is no group: false once
        // the answer is known
        struct HoldLook {
            AttrsHold h;
            bool code_too;

            SGCL_INLINE_HOT bool look(const Attr& a) {
                switch (a.value.kind) {
                    case Kind::Record:
                    case Kind::Any:
                        h.values = true;
                        if (!code_too) {
                            return false;
                        }
                        if (!reads_plain(a.value)) {
                            h.code = true;
                            return false;
                        }
                        return true;
                    case Kind::Formatted:
                        if (code_too) {
                            h.code = true;
                            return false;
                        }
                        return true;
                    default:
                        return true;
                }
            }
        };

        // The groups inside a group, on an explicit stack: one call's
        // working memory (RULES 3.6 d), out of the common record's way
        SGCL_NOINLINE bool hold_nested(HoldLook& k, const Attr* g, size_t n) {
            struct Run {
                const Attr* a;
                size_t n;
            };
            sgcl::detail::SmallVector<Run, 16> todo;
            todo.push_back(Run{g, n});
            while (!todo.empty()) {
                const Run r = todo[todo.size() - 1];
                todo.resize(todo.size() - 1);
                for (size_t i = 0; i < r.n; ++i) {
                    if (r.a[i].value.kind == Kind::Group) {
                        todo.push_back(Run{r.a[i].value.g, r.a[i].value.count});
                    } else if (!k.look(r.a[i])) {
                        return false;
                    }
                }
            }
            return true;
        }

        // One list of attributes and its groups' own attributes, in place
        bool hold_level(HoldLook& k, const Attr* a, size_t n) {
            for (size_t i = 0; i < n; ++i) {
                if (a[i].value.kind != Kind::Group) {
                    if (!k.look(a[i])) {
                        return false;
                    }
                    continue;
                }
                const Attr* g = a[i].value.g;
                for (uint32_t j = 0; j < a[i].value.count; ++j) {
                    if (g[j].value.kind == Kind::Group) {
                        if (!hold_nested(k, g[j].value.g, g[j].value.count)) {
                            return false;
                        }
                    } else if (!k.look(g[j])) {
                        return false;
                    }
                }
            }
            return true;
        }
    }

    AttrsHold attrs_hold(const Attr* a, size_t n, const Tail& t, bool code_too) {
        HoldLook k{AttrsHold{}, code_too};
        if (hold_level(k, a, n) && t.n) {
            (void)hold_level(k, t.a, t.n);
        }
        return k.h;
    }
}
