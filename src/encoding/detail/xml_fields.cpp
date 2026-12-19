//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/encoding/detail/xml_fields.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/frame_stack.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/small_vector.h>
#include <sgcl/core/detail/value_ops.h>
#include <sgcl/core/field_list.h>
#include <sgcl/core/mapper.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/detail/anchors.h>
#include <sgcl/encoding/detail/typed_walks.h>
#include <sgcl/encoding/detail/xml_names.h>
#include <sgcl/encoding/error.h>
#include <sgcl/encoding/xml.h>   // xml_fields.h compiles after it
#include <sgcl/encoding/detail/xml_fields.h>
#include <src/core/detail/stack_guard.h>
#include <src/encoding/detail/held_entries.h>
#include <src/encoding/detail/kept_way.h>
#include <src/encoding/detail/plain_copies.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::encoding::detail {
    namespace {
        // The entries a view of a kind that is no record writes a value by
        // (DESIGN 1538, 1515): `first` the first readable entry; `only`
        // whether one alone is written, a scalar's representations: the
        // first readable one in the view's order that omit_empty does not
        // take out, the scalar's own text when it takes out every one
        // (_element_of decides, for the calls and the frames alike);
        // first == count: none readable, the value written as its kind
        // writes it without the view
        struct ViewedEntries {
            uint32_t first;
            bool only;
        };
        ViewedEntries viewed_entries(const MapperTable& t, ValueKind k) noexcept {
            uint32_t first = t.count;
            uint32_t readable = 0;
            for (uint32_t i = 0; i < t.count; ++i) {
                if (!(t.entries[i].flags & NoGet) && !readable++) {
                    first = i;
                }
            }
            return ViewedEntries{first, readable > 0 && xml_scalar(k)};
        }
    }

    // What a Same spot keeps: the place the getter gave (a value that cannot
    // be copied, of a value inside an element of a vector, a deque or a
    // fixed array), the address of the value it lies in and the counts of
    // the vectors and deques around that value before the getter ran; gone
    // once the address or a count is found changed, never back
    struct XmlMapper::SameKeep {
        const void* place = nullptr;
        uintptr_t address = 0;
        sgcl::detail::SmallVector<size_t, 8> counts;
        mutable bool gone = false;
    };

    namespace {
        // What a level by calls below CallLevels says where the thread's
        // stack runs short (the frames take every other level)
        constexpr const char* WriterNetWords =
            "nesting too deep for the thread's stack (written by calls: the elements of a container other than a vector, a deque or a fixed array, or a getter's or a value form's value that cannot be copied)";
        constexpr const char* ReaderNetWords =
            "nesting too deep for the thread's stack (read by calls: the elements of a vector, a deque or a list other than pointers, or a setter's or a value form's value with none of its own to make)";

        // A walk inside a part read or written by calls below CallLevels
        // (the writer: a container's own iteration, a getter's call; the
        // reader: the read_elements of a vector, a deque or a list of
        // anything but pointers), for a
        // scope: each level there asks for the stack left
        struct WithinCalls {
            bool& within;
            bool was;

            explicit WithinCalls(bool& w) noexcept
            : within(w), was(w) {
                within = true;
            }

            ~WithinCalls() {
                within = was;
            }

            WithinCalls(const WithinCalls&) = delete;
            WithinCalls& operator=(const WithinCalls&) = delete;
        };

        // A walk by frames open, for a scope: a failure below it says the
        // piece of its path below the frames' place (XmlMapper::_fail)
        struct FramedScope {
            uint32_t& framed;

            explicit FramedScope(uint32_t& f) noexcept
            : framed(f) {
                ++framed;
            }

            ~FramedScope() {
                --framed;
            }

            FramedScope(const FramedScope&) = delete;
            FramedScope& operator=(const FramedScope&) = delete;
        };

        // A vector's, a deque's or a list's pointers read by frames: its
        // read_elements makes n objects, each by the element it adds
        // (ValueOps makes a pointer's object only where a pointer lies),
        // which the walk holds and fills; at the end read_elements hands
        // the held objects to it again, in order — only pointers stored,
        // nothing of the program's run inside either call
        struct MadePointers {
            const ValueOps* element;                 // the pointer's operations
            vector<tracked_ptr<const void>>* held;   // the walk's holds
            size_t first;                            // handing in: the next object's entry in held
            size_t left;                             // the elements still to add
        };

        bool made_more(void* c) noexcept {
            MadePointers& m = *static_cast<MadePointers*>(c);
            if (!m.left) {
                return false;
            }
            --m.left;
            return true;
        }

        bool made_new(void* c, void* e) {
            MadePointers& m = *static_cast<MadePointers*>(c);
            m.element->emplace(e);
            m.held->push_back(m.element->pointer_of(e));
            return true;
        }

        bool made_handed_in(void* c, void* e) noexcept {
            MadePointers& m = *static_cast<MadePointers*>(c);
            m.element->adopt(e, (*m.held)[m.first++]);
            return true;
        }

        bool xml_list(const ValueOps* o) noexcept {
            return o->kind == ValueKind::sequence || o->kind == ValueKind::set || o->kind == ValueKind::fixed;
        }

        // Spot::Frames: the place of a value the walk by frames keeps (a
        // frame's, or the value under way of one), found again by that walk
        // for a call by calls inside it; null: gone
        struct FramesPlace {
            const void* (*find)(const FramesPlace& self);
            void (*counts)(const FramesPlace& self, XmlMapper::SameKeep& k);   // the vectors' and deques' around it, as _counts_around
        };

        // A getter's or a value form's value of a value lying inside an
        // element of a vector, a deque or a fixed array, copied into a
        // managed object and written from the copy, as the walk by frames
        // writes it: no place in the program's value is kept across the
        // program's code below it (DESIGN 1501). Out of line: the copy's word
        // lies in this frame alone
        template<class F>
        SGCL_NOINLINE bool emit_held(XmlMapper& m, const MapperAccessor& a, const void* v, F& emit) {
            m._ran();
            const tracked_ptr<const void> copy = a.hold(a.get_fn, v);
            m._ran();
            return emit(copy.get(), a.value_ops);
        }

        // A getter's or a value form's value that cannot be copied, of a v
        // inside an element of a vector, a deque or a fixed array (at): its
        // Same spot's keep (out, for emit), v's address and the counts
        // around it taken before the program's code runs, then the getter's
        // call (an entry's, or a value form's when e is null) with the
        // writing inside it. Out of line: the counts lie in this frame alone
        template<class F>
        SGCL_NOINLINE void with_same(XmlMapper& m, XmlMapper::Spot* at, const void* v, XmlMapper::SameKeep*& out, const MapperTable* t,
                                     const MapperEntry* e, const MapperAccessor* a, F& emit) {
            XmlMapper::SameKeep keep;
            keep.address = reinterpret_cast<uintptr_t>(v);
            m._counts_around(at, keep);
            out = &keep;
            m._ran();
            if (e) {
                emit_entry(*t, *e, v, emit);
            } else {
                emit_value_form(*a, v, emit);
            }
            m._ran();
            out = nullptr;
        }

        // A frame's piece of a failure's path: an element's name, a
        // position from 1
        void xml_piece(std::string& out, std::string_view name) {
            out += '/';
            out.append(name);
        }

        void xml_piece(std::string& out, size_t index) {
            char b[24];
            auto r = std::to_chars(b, b + sizeof b, index);
            out += '[';
            out.append(b, size_t(r.ptr - b));
            out += ']';
        }

        // The path of a failure below a walk by frames, made on the
        // failure's way alone: the walk's place, the pieces of its frames
        // with a value of their own under way, then what the failure said
        // below them; the root's "/" for an empty one where no walk by
        // frames is open around this one
        void xml_framed_failure(optional<XmlMapFailure>& failure, const XmlPath& base, const std::string& pieces, bool outermost) {
            if (!failure) {
                return;
            }
            std::string p = base.text();
            p += pieces;
            p += failure->path;
            if (outermost && p.empty()) {
                p = "/";
            }
            failure->path = std::move(p);
        }
    }

    XmlMapper::XmlMapper() noexcept
    : _calls(typed_walks_by_frames ? 0 : CallLevels) {   // the tests' hook, read once where the walk begins
    }

    bool xml_scalar(ValueKind k) noexcept {
        switch (k) {
            case ValueKind::boolean:
            case ValueKind::signed_integer:
            case ValueKind::unsigned_integer:
            case ValueKind::floating:
            case ValueKind::string:
            case ValueKind::text:
            case ValueKind::enumeration:
                return true;
            default:
                return false;
        }
    }

    std::string_view xml_trimmed(std::string_view t) noexcept {
        while (!t.empty() && xml_space(t.front())) {
            t.remove_prefix(1);
        }
        while (!t.empty() && xml_space(t.back())) {
            t.remove_suffix(1);
        }
        return t;
    }

    auto XmlMapper::element(const ValueOps* ops, const void* v, std::string_view name, const XmlPath& path, uint32_t depth,
                const MapperTable* of, const MapperEntry* field, Spot* at) -> xml {
        if (!at && ops->kind == ValueKind::optional && !xml_scalar(ops->inner()->kind)) [[unlikely]] {
            // rules-lint: ok one frame a value: called only without a spot, and _element_in_optional calls back with one, at the same depth (the levels counted in element below)
            return _element_in_optional(ops, v, name, path, depth, of, field);
        }
        if (depth >= _calls) [[unlikely]] {
            if (!_within) {
                return _write_by_frames(ops, v, name, path, depth, of, field, at);
            }
            if (sgcl::detail::stack_low()) {
                _fail(errc::unsupported_value, WriterNetWords, path);
                return xml();
            }
        }
        if (depth > MaxDepth) {
            _fail(errc::unsupported_value, "nested deeper than 512 elements: a cycle?", path);
            return xml();
        }
        if (!_element_name_ok(name, path)) {
            return xml();
        }
        // an optional or a pointer: its value's element, or none (an
        // object a pointer leads to keeps its place; an optional's value
        // is found again through it, by a spot of its own where the
        // optional keeps its place: _element_in_optional)
        const ValueOps* outer = ops;
        while (ops->kind == ValueKind::optional || ops->kind == ValueKind::pointer) {
            if (!ops->has_value(v)) {
                return xml();
            }
            if (ops->kind == ValueKind::pointer) {
                at = nullptr;
            }
            v = ops->value(v);
            ops = ops->inner();
        }
        if (at && outer != ops) [[unlikely]] {
            at->unwrap = outer;
            at->p = v;
        }
        if (xml_scalar(ops->kind) && views.empty()) [[likely]] {
            return _scalar_element(ops, v, name, path, of, field);
        }
        // the table found out of line: this frame, a level of the nesting,
        // holds nothing of the search
        xml made;
        const MapperTable* t = _element_table(ops, v, name, path, depth, of, field, made, at);
        if (!t) {
            return made;
        }
        // rules-lint: ok calls for the first CallLevels (32) levels, _write_by_frames below them, and in another container's own iteration or a getter's call (stack_low each level): 22.8 KB of a 128 KB stack at 512 levels, 43.4 KB through a mapper (EncodingRecursionRows.XmlTypedWalksAtTheirLimitOnASmallStack)
        return _element_of(*t, v, name, path, depth, at);
    }

    SGCL_NOINLINE auto XmlMapper::_element_in_optional(const ValueOps* ops, const void* v, std::string_view name, const XmlPath& path, uint32_t depth,
                                                       const MapperTable* of, const MapperEntry* field) -> xml {
        // the optional where it is (the walk's value, a member of a value
        // that keeps its place), its value found again through it after
        // the program's code ran (a getter, a value form, a text, a
        // describe that emptied it: gone, std::logic_error; DESIGN 1515)
        Spot holder{nullptr, nullptr, 0, nullptr, v, _epoch, Spot::Kept};
        Spot value{&holder, nullptr, 0, nullptr, v, _epoch, Spot::Value};
        // rules-lint: ok one frame a value: element called with a spot never calls back here; its levels counted there (CallLevels, then _write_by_frames)
        return element(ops, v, name, path, depth, of, field, &value);
    }

    void XmlMapper::_gone_writing() {
        throw std::logic_error(
            "xml::stringify, xml::from: the program's code (a getter, a value form, a text, a describe, a sequence of its own) emptied an optional or changed a "
            "container while it was written, and the value being written is gone");
    }

    void XmlMapper::_gone_reading() {
        throw std::logic_error(
            "xml::parse, xml::as: the program's code (a setter, a value form, a text, a describe, a sequence of its own) emptied an optional while its value "
            "was read, and the value being read is gone");
    }

    SGCL_NOINLINE const MapperTable* XmlMapper::_element_table(const ValueOps* ops, const void* v, std::string_view name, const XmlPath& path,
                                                               uint32_t depth, const MapperTable* of, const MapperEntry* field, xml& made, Spot* at) {
        if (!views.empty() && ops->kind != ValueKind::record) [[unlikely]] {
            if (const MapperTable* w = views.find(ops)) {
                made = _viewed_element(ops, v, w, name, path, depth, of, field, at);
                return nullptr;
            }
        }
        if (xml_scalar(ops->kind)) {
            made = _scalar_element(ops, v, name, path, of, field);
            return nullptr;
        }
        if (ops->kind != ValueKind::record) {
            _unsupported(ops, path);
            return nullptr;
        }
        // a type described object by object: its describe, the program's code
        if (ops->per_object) [[unlikely]] {
            _ran();
        }
        const MapperTable* t = record_table(v, ops, views, _frames, depth);
        if (ops->per_object) [[unlikely]] {
            _ran();
        }
        if (!t) {
            _fail(errc::unsupported_value, no_view_message(ops), path);
            return nullptr;
        }
        if (writes_value_form(*t)) [[unlikely]] {
            if (at && at->seen != _epoch && !(v = _refind(*at))) {
                _gone_writing();   // gone while the type described itself
            }
            made = _value_form_element(ops, v, t, name, path, depth, at);
            return nullptr;
        }
        return t;
    }

    SGCL_NOINLINE auto XmlMapper::_viewed_element(const ValueOps* ops, const void* v, const MapperTable* t, std::string_view name, const XmlPath& path,
                                                  uint32_t depth, const MapperTable* of, const MapperEntry* field, Spot* at) -> xml {
        if (!t->count && t->value_form && t->value_form->get) {
            return _value_form_element(ops, v, t, name, path, depth, at);
        }
        ViewScope plain(views, ops);
        const ViewedEntries w = viewed_entries(*t, ops->kind);
        if (w.first == t->count) {
            return element(ops, v, name, path, depth, of, field, at);   // none readable: the value as written without the view
        }
        // a child for each readable entry of a view of a kind that is no
        // scalar; a scalar's representations: the first readable one that
        // omit_empty does not take out, written alone
        if (!w.only) {
            return _element_of(*t, v, name, path, depth, at);
        }
        bool wrote = false;
        xml e = _element_of(*t, v, name, path, depth, at, w.first, &wrote);
        if (wrote || failure) {
            return e;
        }
        // every readable representation taken out as empty: the scalar as
        // its kind writes it without the view, v found again where the
        // program's code ran since (gone: std::logic_error)
        if (at && at->seen != _epoch && !(v = _refind(*at))) {
            _gone_writing();
        }
        return element(ops, v, name, path, depth, of, field, at);
    }

    SGCL_NOINLINE auto XmlMapper::_value_form_element(const ValueOps* ops, const void* v, const MapperTable* t, std::string_view name, const XmlPath& path,
                                                      uint32_t depth, Spot* at) -> xml {
        ViewScope plain(views, ops);
        const MapperAccessor& a = *t->value_form;
        xml made;
        // the value inside the getter's call: the getter's, which keeps it;
        // of a v inside an element of a vector, a deque or a fixed array
        // (at) a value that may lie in v (a reference) is copied where it
        // can be, as the frames copy it, and kept while v keeps its place
        // where it cannot (Same); a scalar is read before any more of the
        // program's code runs
        const bool inside = at && !_read_at_once(a.value_ops);
        SameKeep* keep = nullptr;
        auto emit = [&](const void* x, const ValueOps* o) -> bool {
            Spot same;
            Spot* s = nullptr;
            if (keep) [[unlikely]] {
                keep->place = x;
                same = Spot{at, keep, 0, nullptr, x, _epoch, Spot::Same};
                s = &same;
            }
            made = element(o, x, name, path, depth, nullptr, nullptr, s);
            return !failure;
        };
        if (inside) [[unlikely]] {
            if (a.hold) {
                emit_held(*this, a, v, emit);
                return made;
            }
            with_same(*this, at, v, keep, nullptr, nullptr, &a, emit);
            return made;
        }
        _ran();
        emit_value_form(a, v, emit);
        _ran();
        return made;
    }

    bool XmlMapper::_read_at_once(const ValueOps* o) const noexcept {
        // a scalar of the library's kinds, or an optional, a fixed array, a
        // vector or a deque of them at any depth of the type, none with a
        // view: written with none of the program's code run, the place
        // read whole before it runs again
        for (;;) {
            if (views.find(o)) {
                return false;
            }
            switch (o->kind) {
                case ValueKind::boolean:
                case ValueKind::signed_integer:
                case ValueKind::unsigned_integer:
                case ValueKind::floating:
                case ValueKind::string:
                case ValueKind::enumeration:
                    return true;
                case ValueKind::sequence:
                    if (!o->in_place || !o->element_of || _anchors.program_container(o)) {
                        return false;   // a list's iteration: the mark moves; a program's own sequence: its count and elements its code
                    }
                    [[fallthrough]];
                case ValueKind::optional:
                case ValueKind::fixed:
                    o = o->inner();
                    break;
                default:
                    return false;
            }
        }
    }

    SGCL_NOINLINE bool XmlMapper::_element_name_ok(std::string_view name, const XmlPath& path) {
        const Expanded x = _expanded(name);
        const std::string_view written = x.expanded ? x.local : name;
        if (!xml_qname(written) || (x.expanded && (written.find(':') != std::string_view::npos || xml_declaration_wrong("xmlns", x.uri)))) {
            _fail(errc::unsupported_value, "'" + std::string(name) + "' is not the name of an element", path);
            return false;
        }
        return true;
    }

    SGCL_NOINLINE auto XmlMapper::_scalar_element(const ValueOps* ops, const void* v, std::string_view name, const XmlPath& path,
                                      const MapperTable* of, const MapperEntry* field) -> xml {
        const Expanded x = _expanded(name);
        auto t = text(ops, v, of, field, path);
        if (!t) {
            return xml();
        }
        xml e(string(x.expanded ? x.local : name), *t);
        return x.expanded ? e.set(string("xmlns"), string(x.uri)) : e;
    }

    auto XmlMapper::_element_of(const MapperTable& list, const void* v, std::string_view name, const XmlPath& path, uint32_t depth, Spot* spot,
                                uint32_t only, bool* wrote) -> xml {
        const Expanded x = _expanded(name);
        const string n(x.expanded ? x.local : name);
        xml::builder b(n);
        if (x.expanded) {
            b.set(string("xmlns"), string(x.uri));
        }
        AttributePrefixes prefixes;
        // child elements beside the text: a text of white space alone
        // there is written as a CDATA section, which a read keeps; a
        // scalar's one representation (only: from the first readable entry
        // on, the first that omit_empty does not take out) stands alone
        const bool one = only < list.count;
        const MapperEntry* const from = one ? list.entries + only : list.begin();
        const MapperEntry* const to = list.end();
        const bool elements = !one && std::any_of(from, to, [](const auto& f) { return !(f.flags & (Attribute | Text | NoGet)); });
        // the _epoch v was found at: the spot's own may be newer, found
        // again by a walk below this one, while v is still the place before
        uint32_t found = spot ? spot->seen : 0;
        for (const MapperEntry* it = from; it != to; ++it) {
            const MapperEntry& f = *it;
            // v found again where the program's code ran since it was
            // (a getter that grew the container or erased before the
            // element, emptied the optional it lies in); gone:
            // std::logic_error (DESIGN 1514, 1515)
            if (spot && found != _epoch) [[unlikely]] {
                v = _refind(*spot);
                found = _epoch;
                if (!v) {
                    _gone_writing();
                }
            }
            if (f.flags & (NoGet | GetsThrough | Viewed)) [[unlikely]] {
                if (f.flags & NoGet) {
                    continue;
                }
                bool omitted = false;
                if (!_entry_through(b, list, f, v, prefixes, x, name, n.as_string_view(), path, depth, elements, spot, &omitted)) {
                    return xml();
                }
                if (one && !omitted) {
                    *wrote = true;
                    break;
                }
                continue;
            }
            const void* value = f.at(v);
            if (f.flags & OmitEmpty) {
                if (_is_empty(f.ops, value)) {
                    continue;
                }
                // a type of the program's answered by its own code: the
                // member taken again from v found again
                if (spot && found != _epoch) [[unlikely]] {
                    v = _refind(*spot);
                    found = _epoch;
                    if (!v) {
                        _gone_writing();
                    }
                    value = f.at(v);
                }
            }
            if (one) {
                *wrote = true;   // the representation written, the last of the loop
            }
            if (f.flags & (Attribute | Text)) {
                if (!_attribute_or_text(b, f, list, value, f.ops, prefixes, x, name, n.as_string_view(), path, elements)) {
                    return xml();
                }
                if (one) {
                    break;
                }
                continue;
            }
            XmlPath at{&path, f.name, 0, '/'};
            if (spot) [[unlikely]] {
                // the member found again from v
                if (!_member_children(b, list, f, value, at, depth, spot)) {
                    return xml();
                }
                if (one) {
                    break;
                }
                continue;
            }
            if (f.ops->kind == ValueKind::sequence || f.ops->kind == ValueKind::set || f.ops->kind == ValueKind::fixed) {
                if (!_children_list(b, f, value, f.ops, &list, at, depth, nullptr)) {
                    return xml();
                }
                if (one) {
                    break;
                }
                continue;
            }
            // the child's element: called from here, not through children(),
            // one frame less a level of the nesting
            // rules-lint: ok calls for the first CallLevels (32) levels, _write_by_frames below them, and in another container's own iteration or a getter's call (stack_low each level): 22.8 KB of a 128 KB stack at 512 levels, 43.4 KB through a mapper (EncodingRecursionRows.XmlTypedWalksAtTheirLimitOnASmallStack)
            const xml child = element(f.ops, value, f.name, at, depth + 1, &list, &f);
            if (failure) {
                return xml();
            }
            if (child.exists()) {
                b.push_back(child);
            }
            if (one) {
                break;
            }
        }
        return b.build();
    }

    SGCL_NOINLINE bool XmlMapper::_entry_through(xml::builder& b, const MapperTable& list, const MapperEntry& f, const void* v, AttributePrefixes& prefixes,
                                                 const Expanded& x, std::string_view name, std::string_view n, const XmlPath& path, uint32_t depth,
                                                 bool elements, Spot* spot, bool* omitted) {
        ViewScope scope(views, list, f);
        bool done = true;
        // a getter of the program's runs its code; a member a pointer or
        // an offset names (get_place) runs none, its value a place in v
        const MapperAccessor* a = f.flags & GetsThrough ? &list.accessors[f.accessor - 1] : nullptr;
        const bool getter = a && !a->get_place;
        // of a v inside an element of a vector, a deque or a fixed array
        // (spot): a member of v (an entry of a view, a member a pointer
        // names) is found again from v; a getter's value, which may lie in
        // v (a reference), is copied where it can be, as the frames copy it
        // (emit_held), and kept while v keeps its place where it cannot
        // (Same); a scalar is read before any more of the program's code
        // runs. Elsewhere a getter's value is the getter's, inside its call
        const bool inside = spot && (!getter || !_read_at_once(a->value_ops));
        bool held = false;
        SameKeep* keep = nullptr;
        auto emit = [&](const void* value, const ValueOps* ops) -> bool {
            Spot vs;
            Spot* ms = nullptr;
            if (inside && !held) [[unlikely]] {
                if (keep) {
                    keep->place = value;
                    vs = Spot{spot, keep, 0, nullptr, value, _epoch, Spot::Same};
                } else {
                    vs = a ? Spot{spot, a, 0, nullptr, value, _epoch, Spot::Place} : Spot{spot, &f, 0, nullptr, value, _epoch, Spot::Member};
                }
                ms = &vs;
            }
            if (f.flags & OmitEmpty) {
                if (_is_empty(ops, value)) {
                    if (omitted) {
                        *omitted = true;
                    }
                    return true;
                }
                // a type of the program's answered by its own code: the
                // value found again (gone: std::logic_error)
                if (ms && ms->seen != _epoch) [[unlikely]] {
                    value = _refind(*ms);
                    if (!value) {
                        _gone_writing();
                    }
                }
            }
            if (f.flags & (Attribute | Text)) {
                done = _attribute_or_text(b, f, list, value, ops, prefixes, x, name, n, path, elements);
                return done;
            }
            XmlPath at{&path, f.name, 0, '/'};
            done = children(b, f, value, ops, &list, at, depth, ms);
            return done;
        };
        if (getter) {
            if (inside) [[unlikely]] {
                if (a->hold) {
                    held = true;
                    emit_held(*this, *a, v, emit);
                    return done && !failure;
                }
                with_same(*this, spot, v, keep, &list, &f, nullptr, emit);
                return done && !failure;
            }
            _ran();
        }
        emit_entry(list, f, v, emit);
        if (getter) {
            _ran();
        }
        return done && !failure;
    }

    SGCL_NOINLINE bool XmlMapper::_attribute_or_text(xml::builder& b, const MapperEntry& f, const MapperTable& fields, const void* value,
                                          const ValueOps* ops_f, AttributePrefixes& prefixes, const Expanded& x, std::string_view name,
                                          std::string_view n, const XmlPath& path, bool elements) {
        XmlPath at{&path, f.name, 0, '/'};
        if (ops_f->kind == ValueKind::optional || ops_f->kind == ValueKind::pointer) {
            if (!ops_f->has_value(value)) {
                return true;
            }
            value = ops_f->value(value);
            ops_f = ops_f->inner();
        }
        if (f.flags & Attribute) {
            at = XmlPath{&path, f.name, 0, '@'};
        }
        optional<string> t;
        if (!xml_scalar(ops_f->kind)) {
            // a record a view gives a value form: its text
            std::string out;
            if (views.empty() || _value_text(value, ops_f, fields, f, out) != TextDone) {
                _fail(errc::unsupported_value, std::string(f.flags & Attribute ? "an attribute" : "the text of an element") + " holds text, not " + ops_f->name, at);
                return false;
            }
            t = string(std::string_view(out));
        } else {
            t = text(ops_f, value, &fields, &f, at);
        }
        if (!t) {
            return false;
        }
        if (f.flags & Attribute) {
            const Expanded ax = _expanded(f.name);
            if (ax.expanded) {
                // "{uri}local": local under a prefix the element
                // declares (none for no namespace, xml for XML's)
                // ({}xmlns would be a declaration, not an attribute)
                if (!xml_qname(ax.local) || ax.local.find(':') != std::string_view::npos || ax.uri == XmlnsNamespace
                    || (ax.uri.empty() && ax.local == "xmlns")) {
                    _fail(errc::unsupported_value, "'" + std::string(f.name) + "' is not the name of an attribute", at);
                    return false;
                }
                std::string qname(ax.local);
                if (ax.uri == XmlNamespace) {
                    qname = "xml:" + qname;
                } else if (!ax.uri.empty()) {
                    const std::string& prefix = prefixes.of(ax.uri, n, fields, b);
                    qname = prefix + ":" + qname;
                }
                b.set(string(qname), *t);
                return true;
            }
            if (!xml_qname(f.name)) {
                _fail(errc::unsupported_value, "'" + std::string(f.name) + "' is not the name of an attribute", at);
                return false;
            }
            if (x.expanded && f.name == "xmlns" && t->as_string_view() != x.uri) {
                // it would take the element out of the namespace
                // its name "{uri}local" puts it in
                _fail(errc::unsupported_value, "'xmlns' declares another namespace than the element's name '" + std::string(name) + "'", at);
                return false;
            }
            b.set(string(f.name), *t);
        } else if (!t->empty()) {
            const bool blank = std::all_of(t->begin(), t->end(), [](char c) { return xml_space(c); });
            b.push_back(elements && blank ? xml::text_of(*t, true) : xml::text_node(*t));
        }
        return true;
    }

    auto XmlMapper::_expanded(std::string_view name) noexcept -> Expanded {
        if (name.empty() || name[0] != '{') {
            return {};
        }
        const size_t close = name.find('}');
        if (close == std::string_view::npos) {
            return {true, {}, {}};   // no local name: refused as a name
        }
        return {true, name.substr(1, close - 1), name.substr(close + 1)};
    }

    auto XmlMapper::AttributePrefixes::of(std::string_view uri, std::string_view element, const MapperTable& fields, xml::builder& b) -> const std::string& {
        for (const auto& [u, p] : declared) {
            if (u == uri) {
                return p;
            }
        }
        auto used = [&](std::string_view prefix) {
            auto prefix_of = [](std::string_view q) {
                const size_t colon = q.find(':');
                return colon == std::string_view::npos ? std::string_view() : q.substr(0, colon);
            };
            if (prefix_of(element) == prefix) {
                return true;
            }
            for (const auto& f : fields) {
                std::string_view q = f.name;
                if (q.starts_with("xmlns:") ? q.substr(6) == prefix : prefix_of(q) == prefix) {
                    return true;
                }
            }
            return false;
        };
        std::string prefix;
        do {
            prefix = "ns" + std::to_string(++next);
        } while (used(prefix));
        b.set(string("xmlns:" + prefix), string(uri));
        declared.emplace_back(uri, std::move(prefix));
        return declared.back().second;
    }

    bool XmlMapper::children(xml::builder& b, const MapperEntry& f, const void* value, const ValueOps* ops, const MapperTable* fields, const XmlPath& path,
                             uint32_t depth, Spot* at) {
        switch (ops->kind) {
            case ValueKind::sequence:
            case ValueKind::set:
            case ValueKind::fixed:
                return _children_list(b, f, value, ops, fields, path, depth, at);
            default: {
                auto n = element(ops, value, f.name, path, depth + 1, fields, &f, at);
                if (failure) {
                    return false;
                }
                if (n.exists()) {
                    b.push_back(n);
                }
                return true;
            }
        }
    }

    SGCL_NOINLINE bool XmlMapper::_member_children(xml::builder& b, const MapperTable& list, const MapperEntry& f, const void* value, const XmlPath& at,
                                                   uint32_t depth, Spot* spot) {
        Spot member{spot, &f, 0, nullptr, value, _epoch, Spot::Member};
        if (f.ops->kind == ValueKind::sequence || f.ops->kind == ValueKind::set || f.ops->kind == ValueKind::fixed) {
            return _children_list(b, f, value, f.ops, &list, at, depth, &member);
        }
        const xml child = element(f.ops, value, f.name, at, depth + 1, &list, &f, &member);
        if (failure) {
            return false;
        }
        if (child.exists()) {
            b.push_back(child);
        }
        return true;
    }

    SGCL_NOINLINE bool XmlMapper::_children_by_index(xml::builder& b, const MapperEntry& f, const void* value, const ValueOps* ops, const MapperTable* fields,
                                                     const XmlPath& path, uint32_t depth, Spot* at) {
        const ValueOps* inner = ops->inner();
        // A fixed array, a vector, a deque: an element by its index,
        // found again from the container's place after the program's
        // code ran (a getter that grew it, its buffer moved, or erased
        // before the element: the rest from what it holds at that index
        // then), never past the count read again, the count it had at
        // the start at most; never by the container's own iteration,
        // whose iterators a growth leaves dangling
        Spot kept;
        if (!at) {
            kept.p = value;
            at = &kept;
        }
        // the _epoch value was found at (the spot's own may be newer, found
        // again by an element's walk below)
        uint32_t found = at->seen;
        const bool sequence = ops->kind == ValueKind::sequence;
        const size_t n = sequence ? ops->count(value) : ops->fixed_count;
        for (size_t i = 0; i < n; ++i) {
            if (at->step != Spot::Kept && found != _epoch) [[unlikely]] {
                value = _refind(*at);
                found = _epoch;
                if (!value) {
                    _gone_writing();
                }
            }
            if (sequence && i >= ops->count(value)) [[unlikely]] {
                break;
            }
            XmlPath here{&path, {}, i + 1, '['};
            if (xml_list(inner)) {
                _fail(errc::unsupported_value, "a list of lists has no form in XML", here);
                return false;
            }
            const ValueOps* eo = nullptr;
            const void* e = ops->element_of(value, i, &eo);
            Spot es{at, ops, i, nullptr, e, _epoch, Spot::Index};
            auto made = element(inner, e, f.name, here, depth + 1, fields, &f, &es);
            if (failure) {
                return false;
            }
            if (made.exists()) {
                b.push_back(made);
            }
        }
        return true;
    }

    SGCL_NOINLINE int XmlMapper::_copied_list(xml::builder& b, const MapperEntry& f, const void* value, const ValueOps* ops, const MapperTable* fields,
                                              const XmlPath& path, uint32_t depth) {
        // a list's, a set's of std's whose elements' writing runs the
        // program's code: its elements gathered by core's plain walk, which
        // runs nothing of the program's, then written from the writer's
        // copies with no iterator of std's alive, each keeping its place (no
        // spot): what the container held when the write began (DESIGN 1564)
        PlainCopies copies;
        if (!copies.gather(value, ops)) [[unlikely]] {
            return -1;   // not every part plain: the container's own iteration
        }
        for (size_t i = 0; i < copies.size(); ++i) {
            XmlPath here{&path, {}, i + 1, '['};
            if (xml_list(copies.ops())) {
                _fail(errc::unsupported_value, "a list of lists has no form in XML", here);
                return 0;
            }
            auto n = element(copies.ops(), copies.at(i), f.name, here, depth + 1, fields, &f);
            if (failure) {
                return 0;
            }
            if (n.exists()) {
                b.push_back(n);
            }
        }
        return 1;
    }

    SGCL_NOINLINE bool XmlMapper::_children_list(xml::builder& b, const MapperEntry& f, const void* value, const ValueOps* ops, const MapperTable* fields,
                                                 const XmlPath& path, uint32_t depth, Spot* at) {
        if (ops->kind == ValueKind::fixed || (ops->in_place && ops->element_of && !_anchors.program_container(ops))) {
            return _children_by_index(b, f, value, ops, fields, path, depth, at);
        }
        if (written_from_copies(value, ops, views)) [[unlikely]] {
            if (const int r = _copied_list(b, f, value, ops, fields, path, depth); r >= 0) {
                return r == 1;
            }
        }
        const ValueOps* inner = ops->inner();
        if (elements_held(ops) && value_runs_code(inner, views)) {
            return _held_list(b, f, value, ops, fields, path, depth, at);
        }
        // A set, a list whose elements run none of the program's code
        // (another actor may erase an element), a program's own sequence
        // (its count, its elements and its iteration its code, pitfall 35):
        // inside the container's own iteration, whose element keeps its
        // place unless the program's code erases it there or moves the
        // container (a program's own container's iteration is its code)
        _ran();
        struct Ctx {
            XmlMapper* self;
            xml::builder* b;
            const MapperEntry* f;
            const MapperTable* fields;
            const ValueOps* inner;
            const XmlPath* path;
            uint32_t depth;
            size_t index;
        } ctx{this, &b, &f, fields, inner, &path, depth, 0};
        const bool ok = ops->for_each(value, &ctx, [](void* c, const void* e) {
            auto& x = *static_cast<Ctx*>(c);
            XmlPath at{x.path, {}, ++x.index, '['};
            if (xml_list(x.inner)) {
                x.self->_fail(errc::unsupported_value, "a list of lists has no form in XML", at);
                return false;
            }
            auto n = x.self->element(x.inner, e, x.f->name, at, x.depth + 1, x.fields, x.f);
            if (x.self->failure) {
                return false;
            }
            if (n.exists()) {
                x.b->push_back(n);
            }
            return true;
        });
        _ran();   // the iteration of a container of the program's, or the program's code inside it
        return ok;
    }

    SGCL_NOINLINE bool XmlMapper::_held_list(xml::builder& b, const MapperEntry& f, const void* value, const ValueOps* ops, const MapperTable* fields,
                                             const XmlPath& path, uint32_t depth, Spot* at) {
        // A set's, a list's of the library's node containers whose elements
        // run the program's code (package 1576): every element's node held
        // from the start (walk_held_elements), one the code erased meanwhile
        // passed over, one it added not given; each element's place a spot
        // of its node (Spot::Held), gone once the container no longer links
        // it, and the open element its own code erased the walk's
        // std::logic_error (DESIGN 1514), as json's, cbor's, protobuf's and
        // avro's writers answer
        Spot kept;
        if (!at) {
            kept.p = value;
            at = &kept;
        }
        const ValueOps* inner = ops->inner();
        size_t index = 0;
        return walk_held_elements(_held_store, value, ops, true, [&](const void* q) -> const void* {
            if (at->step == Spot::Kept) {
                return q;
            }
            const void* now = at->seen == _epoch ? at->p : _refind(*at);
            if (!now) [[unlikely]] {
                _gone_writing();
            }
            return now;
        }, [] {
            _gone_writing();
        }, [&](const void* e, const void* node, const void*) {
            XmlPath here{&path, {}, ++index, '['};
            if (xml_list(inner)) {
                _fail(errc::unsupported_value, "a list of lists has no form in XML", here);
                return false;
            }
            Spot es{at, ops, reinterpret_cast<uintptr_t>(node), nullptr, e, _epoch, Spot::Held};
            auto n = element(inner, e, f.name, here, depth + 1, fields, &f, &es);
            if (failure) {
                return false;
            }
            if (n.exists()) {
                b.push_back(n);
            }
            return true;
        });
    }

    SGCL_NOINLINE const void* XmlMapper::_refind(Spot& s) {
        // the spots found before the program's code last ran, from s up to
        // the first found since or kept; then each found again from the one
        // it lies in, the outermost first
        sgcl::detail::SmallVector<Spot*, 16> old;
        for (Spot* t = &s; t->step != Spot::Kept && t->seen != _epoch; t = t->up) {
            old.push_back(t);
            if (t->step == Spot::Frames) {
                break;   // the outermost: the walk by frames finds it
            }
        }
        for (size_t k = old.size(); k-- > 0;) {
            Spot& t = *old[k];
            if (t.step == Spot::Frames) {
                const FramesPlace& w = *static_cast<const FramesPlace*>(t.how);
                t.p = w.find(w);
                t.seen = _epoch;
                continue;
            }
            const void* u = t.up->p;
            const void* p = nullptr;
            if (u) {
                switch (t.step) {
                    case Spot::Member:
                        p = static_cast<const MapperEntry*>(t.how)->at(u);
                        break;
                    case Spot::Place: {
                        const MapperAccessor& a = *static_cast<const MapperAccessor*>(t.how);
                        p = a.get_place(a.get_fn, u);
                        break;
                    }
                    case Spot::Index: {
                        const ValueOps* o = static_cast<const ValueOps*>(t.how);
                        if (t.index < (o->kind == ValueKind::sequence ? o->count(u) : o->fixed_count)) {
                            const ValueOps* eo = nullptr;
                            p = o->element_of(u, t.index, &eo);
                        }
                        break;
                    }
                    case Spot::Same: {
                        // the place the getter gave, while the value it lies
                        // in is where it was then and every vector and deque
                        // around it holds the count it held then
                        const SameKeep& k = *static_cast<const SameKeep*>(t.how);
                        p = _same_holds(k, t, u) ? k.place : nullptr;
                        break;
                    }
                    case Spot::Value:
                        p = u;   // the optional's place, its value taken out below
                        break;
                    case Spot::Held:
                        // the element lies in its node, which the walk holds:
                        // where the container still links it, it is where it was
                        p = static_cast<const ValueOps*>(t.how)->held_in(u, reinterpret_cast<const void*>(t.index)) ? t.p : nullptr;
                        break;
                    case Spot::Kept:
                    case Spot::Frames:
                        break;
                }
            }
            for (const ValueOps* o = t.unwrap; p && o && o->kind == ValueKind::optional; o = o->inner()) {
                p = o->has_value(p) ? o->value(p) : nullptr;
            }
            t.p = p;
            t.seen = _epoch;
        }
        return s.p;
    }

    void XmlMapper::_counts_around(const Spot* s, SameKeep& k) {
        // an erase or an insert before the value moves the later elements by
        // assignment and leaves its address; the count of the container it
        // changes tells (a fixed array's count never changes)
        for (const Spot* t = s; t && t->step != Spot::Kept; t = t->up) {
            if (t->step == Spot::Frames) {
                const FramesPlace& w = *static_cast<const FramesPlace*>(t->how);
                w.counts(w, k);
                return;
            }
            if (t->step == Spot::Index) {
                const ValueOps* o = static_cast<const ValueOps*>(t->how);
                if (o->kind == ValueKind::sequence) {
                    Spot& c = *t->up;
                    const void* place = c.step == Spot::Kept || c.seen == _epoch ? c.p : _refind(c);
                    k.counts.push_back(place ? o->count(place) : SIZE_MAX);
                }
            }
        }
    }

    SGCL_NOINLINE bool XmlMapper::_same_holds(const SameKeep& k, const Spot& same, const void* u) {
        if (!k.gone && reinterpret_cast<uintptr_t>(u) == k.address) {
            SameKeep now;
            _counts_around(same.up, now);
            if (now.counts.size() == k.counts.size() && std::equal(now.counts.begin(), now.counts.end(), k.counts.begin())) {
                return true;
            }
        }
        k.gone = true;
        return false;
    }

    SGCL_NOINLINE string XmlMapper::_text_of(const ValueOps* ops, const void* v) {
        _ran();
        string t = ops->get_text(v);
        _ran();
        return t;
    }

    bool XmlMapper::_is_empty(const ValueOps* ops, const void* v) {
        switch (ops->kind) {
            case ValueKind::boolean:
            case ValueKind::signed_integer:
            case ValueKind::unsigned_integer:
            case ValueKind::floating:
            case ValueKind::string:
            case ValueKind::enumeration:
            case ValueKind::optional:
            case ValueKind::pointer:
                return ops->is_empty(v);
            default: {
                // a type of the program's: its own empty() or ==
                _ran();
                const bool empty = ops->is_empty(v);
                _ran();
                return empty;
            }
        }
    }

    SGCL_NOINLINE int XmlMapper::_value_text(const void* v, const ValueOps* ops, const MapperTable& fields, const MapperEntry& f, std::string& out) {
        _ran();
        const int r = value_text(v, ops, &fields, &f, out, false, views.find(ops));
        _ran();
        return r;
    }

    bool XmlMapper::from_element(const ValueOps* ops, void* v, const xml& node, const XmlPath& path, uint32_t depth,
                      const MapperTable* of, const MapperEntry* field, AnchorAt at) {
        if (depth >= _calls) [[unlikely]] {
            if (!_within) {
                return _read_by_frames(ops, v, node, path, depth, of, field, at);
            }
            if (sgcl::detail::stack_low()) {
                _fail(errc::depth_limit, ReaderNetWords, path);
                return false;
            }
        }
        if (depth > MaxDepth) {
            _fail(errc::depth_limit, "nested deeper than 512 elements", path);
            return false;
        }
        // an optional or a pointer: its value made, then read (in
        // place of a call a level, as element() unwraps it); an optional's
        // value that may run the program's code found again through its
        // anchor (_from_optional, DESIGN 1515); an object a pointer leads
        // to keeps its place
        void* text_in = nullptr;   // the optional an optional's text value lies in (O9)
        const ValueOps* text_opt = nullptr;
        AnchorAt text_at;
        while (ops->kind == ValueKind::optional || ops->kind == ValueKind::pointer) {
            if (ops->kind == ValueKind::optional && !xml_scalar(ops->inner()->kind)) [[unlikely]] {
                // rules-lint: ok a frame an optional of the type's own nesting (a constant of the program, not of the data); the element levels counted in from_element (CallLevels, then _read_by_frames)
                return _from_optional(ops, v, node, path, depth, of, field, at);
            }
            if (ops->kind == ValueKind::pointer) {
                at = AnchorAt{};
            } else if (ops->inner()->kind == ValueKind::text) [[unlikely]] {
                text_in = v;
                text_opt = ops;
                text_at = at;
            }
            v = ops->emplace(v);
            ops = ops->inner();
        }
        if (!views.empty()) [[unlikely]] {
            if (const MapperTable* t = views.find(ops)) {
                // rules-lint: ok calls for the first CallLevels (32) levels, _read_by_frames below them, and in a vector's, a deque's or a list's read_elements or a setter's call (stack_low each level): 10.9 KB of a 128 KB stack at 512 levels, 28.9 KB through a mapper (EncodingRecursionRows.XmlTypedWalksAtTheirLimitOnASmallStack)
                return _viewed_from(ops, v, t, node, path, depth, of, field, at);
            }
        }
        if (xml_scalar(ops->kind)) {
            const bool ok = _scalar_from(ops, v, node, path, of, field);
            if (ok && text_in) [[unlikely]] {
                _text_stays(text_in, text_at, text_opt, v);
            }
            return ok;
        }
        if (ops->kind != ValueKind::record) {
            _unsupported_read(ops, path);
            return false;
        }
        if (ops->per_object) [[unlikely]] {
            _ran();   // its describe, the program's code
        }
        const MapperTable* t = record_table(v, ops, views, _frames, depth);
        if (!t) {
            _fail(errc::type_mismatch, no_view_message(ops), path);
            return false;
        }
        return _entries_from(_again(v, at), *t, node, path, depth, at);
    }

    void XmlMapper::_text_stays(void* holder, AnchorAt at, const ValueOps* opt, const void* value) {
        const void* h = _again(holder, at);   // gone: _gone_reading
        if (!opt->has_value(h) || opt->value(h) != value) {
            _gone_reading();
        }
    }

    SGCL_NOINLINE bool XmlMapper::_from_optional(const ValueOps* ops, void* v, const xml& node, const XmlPath& path, uint32_t depth,
                                                 const MapperTable* of, const MapperEntry* field, AnchorAt at) {
        // the value made in the optional, anchored there: a setter, a
        // value form, a text or a describe that empties the optional
        // while the value is read is found (std::logic_error), never its
        // old place read; the anchor let go of with the value read
        const size_t mark = _anchors.size();
        void* value = ops->emplace(v);
        const AnchorAt vat = _anchor_value(at, v, ops, value);
        // rules-lint: ok a frame an optional of the type's own nesting (a constant of the program, not of the data), the same element at the same depth
        const bool ok = from_element(ops->inner(), value, node, path, depth, of, field, vat);
        _anchors.truncate(mark);
        return ok;
    }

    SGCL_NOINLINE bool XmlMapper::_scalar_from(const ValueOps* ops, void* v, const xml& node, const XmlPath& path, const MapperTable* of,
                                    const MapperEntry* field) {
        if (_has_element_children(node)) {
            _fail(errc::type_mismatch, std::string("expected ") + ops->name + ", found elements", path);
            return false;
        }
        return from_text(ops, v, node.text().as_string_view(), of, field, path);
    }

    bool XmlMapper::_entries_from(void* v, const MapperTable& list, const xml& node, const XmlPath& path, uint32_t depth, AnchorAt at) {
        for (auto& f : list) {
            if (f.flags & NoSet) {
                continue;
            }
            ViewScope scope(views, list, f);
            v = _again(v, at);   // found again after the program's code an entry before ran (DESIGN 1515)
            if (f.flags & (Attribute | Text)) {
                if (!_attribute_or_text_from(f, list, v, node, path, at)) {
                    return false;
                }
                continue;
            }
            if (!_field_from(f, &list, v, node, path, depth, at)) {
                return false;
            }
        }
        return true;
    }

    SGCL_NOINLINE bool XmlMapper::_attribute_or_text_from(const MapperEntry& f, const MapperTable& fields, void* object, const xml& node, const XmlPath& path,
                                                          AnchorAt where) {
        std::string own;
        std::string_view value;
        XmlPath at{&path, {}, 0, 't'};
        decltype(node.attribute(std::string_view())) a;   // the attribute's value, kept while it is read
        if (f.flags & Attribute) {
            at = XmlPath{&path, f.name, 0, '@'};
            a = node.attribute(f.name);
            if (!a) {
                if (f.flags & Required) {
                    _fail(errc::missing_field, "the attribute " + std::string(f.name) + " is missing", at);
                    return false;
                }
                return true;
            }
            value = a->as_string_view();
        } else {
            bool any = false;
            for (auto& c : node.children()) {
                if (c.is_text()) {
                    auto t = c.text();
                    own.append(t.data(), t.size());
                    any = true;
                }
            }
            if (!any) {
                if (f.flags & Required) {
                    _fail(errc::missing_field, "the element has no text", at);
                    return false;
                }
                return true;
            }
            value = own;
        }
        if (!(f.flags & SetsThrough)) [[likely]] {
            return _scalar_into(f.ops, f.at(object), value, &fields, &f, at, anchored_member(where, ptrdiff_t(f.offset)));
        }
        auto fill = [&](void* x, const ValueOps* o) -> bool {
            return _scalar_into(o, x, value, &fields, &f, at, AnchorAt{});   // the setter's value, held
        };
        return _fill(fields, f, object, fill, at, where);
    }

    SGCL_NOINLINE bool XmlMapper::_viewed_from(const ValueOps* ops, void* v, const MapperTable* t, const xml& node, const XmlPath& path, uint32_t depth,
                                               const MapperTable* of, const MapperEntry* field, AnchorAt at) {
        const bool structured = _has_element_children(node) || (ops->kind == ValueKind::record && node.attributes().size());
        if (t->value_form && t->value_form->set && (value_form_takes_json(*t) || !structured || !t->count)) {
            ViewScope plain(views, ops);
            std::string refused;
            auto fill = [&](void* x, const ValueOps* o) -> bool {
                const bool ok = from_element(o, x, node, path, depth, nullptr, nullptr);
                _stays(v, at);   // core calls the setter on v next: found again after the value's own code (DESIGN 1515, round 1)
                return ok;
            };
            _ran();   // the value form's setter, the program's code, around the value read inside it
            const int s = fill_value_form(*t->value_form, v, fill, refused);
            _ran();
            if (s == SetRefused) {
                _fail(errc::invalid_value, refused.empty() ? std::string("the value was refused") : refused, path);
                return false;
            }
            if (s != SetDone && !failure) {
                _fail(errc::type_mismatch, "the value could not be read", path);
            }
            return s == SetDone;
        }
        // a record, or another kind that is no scalar with children: the
        // view's named entries as a record's (DESIGN 1538)
        if (ops->kind == ValueKind::record || (structured && t->count && !xml_scalar(ops->kind))) {
            return _entries_from(v, *t, node, path, depth, at);
        }
        ViewScope plain(views, ops);
        if (!structured || !t->count) {
            // rules-lint: ok calls for the first CallLevels (32) levels, _read_by_frames below them, and in a vector's, a deque's or a list's read_elements or a setter's call (stack_low each level): 10.9 KB of a 128 KB stack at 512 levels, 28.9 KB through a mapper (EncodingRecursionRows.XmlTypedWalksAtTheirLimitOnASmallStack)
            return from_element(ops, v, node, path, depth, of, field, at);
        }
        size_t kid = 0;
        uint32_t i = 0;
        if (!_representation(node, *t, path, kid, i)) {
            return false;
        }
        const xml one = node.children()[kid];
        return _representation_from(*t, t->entries[i], v, one, path, depth, at);
    }

    SGCL_NOINLINE bool XmlMapper::_representation(const xml& node, const MapperTable& t, const XmlPath& path, size_t& at, uint32_t& entry) {
        const slice<const xml> kids = node.children();
        size_t count = 0;
        for (size_t k = 0; k < kids.size(); ++k) {
            if (kids[k].is_element()) {
                at = k;
                ++count;
            }
        }
        if (count != 1) {
            // the elements named in the words, on the failure's way alone
            std::string got;
            for (auto& c : kids) {
                if (c.is_element()) {
                    got += got.empty() ? "" : ", ";
                    got += std::string(c.name().as_string_view().substr(0, 40));
                }
            }
            _fail(errc::type_mismatch, "one representation expected, got " + got, path);
            return false;
        }
        const xml& one = kids[at];
        entry = t.find(one.name().as_string_view());
        if (entry == t.count || (t.entries[entry].flags & NoSet)) {
            _fail(errc::unknown_field, "\"" + std::string(one.name().as_string_view().substr(0, 40)) + "\" is none of the representations", path);
            return false;
        }
        return true;
    }

    SGCL_NOINLINE bool XmlMapper::_representation_from(const MapperTable& t, const MapperEntry& e, void* v, const xml& one, const XmlPath& path,
                                                       uint32_t depth, AnchorAt where) {
        XmlPath at{&path, e.name, 0, '/'};
        auto fill = [&](void* x, const ValueOps* o) -> bool {
            return from_element(o, x, one, at, depth + 1, &t, &e);
        };
        return _fill(t, e, v, fill, at, where);
    }

    bool XmlMapper::_named(const xml& k, std::string_view wanted) noexcept {
        return k.is_element() && xml::_matches(k.name().as_string_view(), k.local_name(), k.namespace_uri(), wanted);
    }

    bool XmlMapper::from_text(const ValueOps* ops, void* v, std::string_view t, const MapperTable* fields, const MapperEntry* f, const XmlPath& path) {
        switch (ops->kind) {
            case ValueKind::boolean: {
                auto s = xml_trimmed(t);
                if (s == "true" || s == "1") {
                    ops->set_bool(v, true);
                } else if (s == "false" || s == "0") {
                    ops->set_bool(v, false);
                } else {
                    _fail(errc::type_mismatch, "expected a boolean, found \"" + std::string(s.substr(0, 40)) + "\"", path);
                    return false;
                }
                return true;
            }
            case ValueKind::floating: {
                auto s = xml_trimmed(t);
                if (s == "NaN" || s == "INF" || s == "-INF" || s == "+INF") {
                    ops->set_double(v, s == "NaN" ? std::nan("") : s[0] == '-' ? -INFINITY : INFINITY);
                    return true;
                }
                return _literal(ops, v, s, path);
            }
            case ValueKind::signed_integer:
            case ValueKind::unsigned_integer:
                return _literal(ops, v, xml_trimmed(t), path);
            case ValueKind::enumeration: {
                auto s = xml_trimmed(t);
                if (fields && f && f->names_count) {
                    size_t i = FieldAccess::index_of(*fields, *f, s);
                    if (i == f->names_count) {
                        _fail(errc::type_mismatch, "\"" + std::string(s.substr(0, 40)) + "\" is none of the names of the field", path);
                        return false;
                    }
                    if (!ops->set_int(v, int64_t(i))) {
                        _fail(errc::out_of_range, "the name's index is out of the enum's range", path);
                        return false;
                    }
                    return true;
                }
                return _literal(ops, v, s, path);
            }
            case ValueKind::string:
                ops->set_text(v, t);
                return true;
            case ValueKind::text:
                _ran();   // its from_text, the program's code
                if (!ops->set_text(v, t)) {
                    _fail(errc::type_mismatch, "\"" + std::string(t.substr(0, 40)) + "\" is not a value of the type (from_text refused it)", path);
                    return false;
                }
                return true;
            default:
                _unsupported_read(ops, path);
                return false;
        }
    }

    namespace {
        // The length of a link's own piece of the path's text (a position's
        // digits written into index)
        size_t xml_path_piece(const XmlPath& l, char* index, size_t& index_size) noexcept {
            switch (l.kind) {
                case '/':
                    return 1 + l.name.size();
                case '@':
                    return 2 + l.name.size();
                case '[': {
                    auto r = std::to_chars(index, index + 20, l.index);
                    index_size = size_t(r.ptr - index);
                    return 2 + index_size;
                }
                case 't':
                    return 7;
                default:
                    return 0;
            }
        }
    }

    std::string XmlPath::text() const noexcept {
        size_t size = 0;
        char index[20];
        size_t index_size = 0;
        for (const XmlPath* l = this; l; l = l->up) {
            size += xml_path_piece(*l, index, index_size);
        }
        std::string out(size, '\0');
        size_t end = size;
        for (const XmlPath* l = this; l; l = l->up) {
            const size_t n = xml_path_piece(*l, index, index_size);
            char* at = out.data() + (end - n);
            switch (l->kind) {
                case '/':
                    at[0] = '/';
                    sgcl::detail::copy_bytes(at + 1, l->name.data(), l->name.size());
                    break;
                case '@':
                    at[0] = '/';
                    at[1] = '@';
                    sgcl::detail::copy_bytes(at + 2, l->name.data(), l->name.size());
                    break;
                case '[':
                    at[0] = '[';
                    sgcl::detail::copy_bytes(at + 1, index, index_size);
                    at[1 + index_size] = ']';
                    break;
                case 't':
                    std::memcpy(at, "/text()", 7);
                    break;
                default:
                    break;
            }
            end -= n;
        }
        return out;
    }

    SGCL_NOINLINE void XmlMapper::_fail(errc code, const std::string& what, const XmlPath& path) noexcept {
        if (!failure) {
            // inside a walk by frames the text is the piece of the path
            // below the frames' place, which the walk puts after its own
            // pieces on the failure's way out (xml_framed_failure)
            auto text = path.text();
            failure = XmlMapFailure{code, what, text.empty() && !_framed ? "/" : text};
        }
    }

    bool XmlMapper::_has_element_children(const xml& node) noexcept {
        for (auto& c : node.children()) {
            if (c.is_element()) {
                return true;
            }
        }
        return false;
    }

    bool XmlMapper::_literal(const ValueOps* ops, void* v, std::string_view s, const XmlPath& path) {
        int r = ops->set_literal(v, s);
        if (r == 1) {
            _fail(errc::type_mismatch, std::string("expected ") + ops->name + ", found \"" + std::string(s.substr(0, 40)) + "\"", path);
            return false;
        }
        if (r == 2) {
            _fail(errc::out_of_range, std::string(s.substr(0, 40)) + " is out of the range of the field's type", path);
            return false;
        }
        return true;
    }

    bool XmlMapper::_scalar_into(const ValueOps* ops, void* v, std::string_view t, const MapperTable* fields, const MapperEntry* f, const XmlPath& path, AnchorAt at) {
        void* text_in = nullptr;   // the optional an optional's text value lies in (O9)
        const ValueOps* text_opt = nullptr;
        AnchorAt text_at;
        while (ops->kind == ValueKind::optional || ops->kind == ValueKind::pointer) {
            if (ops->kind == ValueKind::pointer) {
                at = AnchorAt{};   // the object held where it is
            } else if (ops->inner()->kind == ValueKind::text) [[unlikely]] {
                text_in = v;
                text_opt = ops;
                text_at = at;
            }
            v = ops->emplace(v);
            ops = ops->inner();
        }
        if (!views.empty() && !xml_scalar(ops->kind)) [[unlikely]] {
            // a record with a value form: the text through its setter, the
            // program's code
            _ran();
            const int r = set_value_text(v, ops, fields, f, t, views.find(ops));
            _ran();
            if (r == TextDone) {
                return true;
            }
        }
        if (!xml_scalar(ops->kind)) {
            _fail(errc::type_mismatch, std::string("an attribute or a text read into ") + ops->name, path);
            return false;
        }
        const bool ok = from_text(ops, v, t, fields, f, path);
        if (ok && text_in) [[unlikely]] {
            _text_stays(text_in, text_at, text_opt, v);
        }
        return ok;
    }

    bool XmlMapper::_field_from(const MapperEntry& f, const MapperTable* fields, void* object, const xml& node, const XmlPath& path, uint32_t depth,
                                AnchorAt where) {
        XmlPath at{&path, f.name, 0, '/'};
        if (!(f.flags & SetsThrough)) [[likely]] {
            return _field_into(f, fields, f.at(object), f.ops, node, at, depth, anchored_member(where, ptrdiff_t(f.offset)));
        }
        return _field_through(f, fields, object, node, at, depth, where);
    }

    bool XmlMapper::_field_into(const MapperEntry& f, const MapperTable* fields, void* value, const ValueOps* ops, const xml& node, const XmlPath& at,
                                uint32_t depth, AnchorAt where) {
        switch (ops->kind) {
            case ValueKind::sequence:
            case ValueKind::set:
            case ValueKind::fixed:
                return _field_from_list(f, fields, value, ops, node, at, depth, where);
            default: {
                xml k = node.child(f.name);
                if (!k.exists()) {
                    return _absent(f, at);
                }
                return from_element(ops, value, k, at, depth + 1, fields, &f, where);
            }
        }
    }

    SGCL_NOINLINE bool XmlMapper::_field_through(const MapperEntry& f, const MapperTable* fields, void* object, const xml& node, const XmlPath& at,
                                                 uint32_t depth, AnchorAt where) {
        // a value given to a setter is there only when its element is (the
        // element found as _field_into finds it: by its name, a namespace's
        // "{uri}local" too)
        if (!node.child(f.name).exists()) {
            return _absent(f, at);
        }
        auto fill = [&](void* v, const ValueOps* ops) -> bool {
            return _field_into(f, fields, v, ops, node, at, depth, AnchorAt{});   // inside the setter's call
        };
        return _fill(*fields, f, object, fill, at, where);
    }

    SGCL_NOINLINE bool XmlMapper::_absent(const MapperEntry& f, const XmlPath& at) {
        if (f.flags & Required) {
            _fail(errc::missing_field, "no element " + std::string(f.name), at);
            return false;
        }
        return true;
    }

    SGCL_NOINLINE bool XmlMapper::_field_from_list(const MapperEntry& f, const MapperTable* fields, void* value, const ValueOps* ops, const xml& node,
                                                   const XmlPath& at, uint32_t depth, AnchorAt where) {
        switch (ops->kind) {
            case ValueKind::sequence:
            case ValueKind::set: {
                struct Ctx {
                    XmlMapper* self;
                    const xml* node;
                    const ValueOps* inner;
                    const XmlPath* at;
                    uint32_t depth;
                    size_t next;     // the child to look from
                    size_t index;    // the elements read
                    xml found;
                    const MapperTable* fields;
                    const MapperEntry* f;
                    void* value;     // the container, where core holds it
                    AnchorAt where;
                    bool code;       // a program's own container: its adding the program's code
                } ctx{this, &node, ops->inner(), &at, depth, 0, 0, xml(), fields, &f, value, where, false};
                auto more = [](void* c) {
                    auto& x = *static_cast<Ctx*>(c);
                    if (x.code) [[unlikely]] {
                        // the program's own container's code before this
                        // call (its clear, the add of the element before):
                        // its place tested again before core touches it
                        // (DESIGN 1568)
                        x.self->_ran();
                        x.self->_stays(x.value, x.where);
                    }
                    auto kids = x.node->children();
                    for (; x.next < kids.size(); ++x.next) {
                        auto& k = kids[x.next];
                        if (_named(k, x.f->name)) {
                            x.found = k;
                            ++x.next;
                            return true;
                        }
                    }
                    return false;
                };
                // core adds each element to the container where it holds it
                // after this callback: the container found again at its end,
                // after the element's code (a setter, a text type's
                // from_text), and in the next call of more, after a
                // program's own container's adding (DESIGN 1515, round 1)
                auto read = [](void* c, void* e) {
                    auto& x = *static_cast<Ctx*>(c);
                    XmlPath path_e{x.at, {}, ++x.index, '['};
                    const bool ok = x.self->from_element(x.inner, e, x.found, path_e, x.depth + 1, x.fields, x.f);
                    x.self->_stays(x.value, x.where);
                    return ok;
                };
                // a program's own sequence: its filling the program's
                // code, the counter raised around it (pitfall 35)
                const bool code = _anchors.program_container(ops);
                ctx.code = code;
                if (code) [[unlikely]] {
                    _ran();
                }
                // core's test after the program's code no more() follows (its
                // container built apart or gathered; DESIGN 1568)
                auto check = [](void* c) {
                    auto& x = *static_cast<Ctx*>(c);
                    x.self->_ran();
                    x.self->_stays(x.value, x.where);
                    return true;
                };
                bool ok = ops->read_elements(value, &ctx, more, read, code ? +check : nullptr);
                if (code) [[unlikely]] {
                    _ran();
                }
                if (!ok && !failure) {
                    _fail(errc::type_mismatch, "the elements could not be read", at);
                }
                if (ok && ctx.index == 0 && (f.flags & Required)) {
                    _fail(errc::missing_field, "no element " + std::string(f.name), at);
                    return false;
                }
                return ok;
            }
            case ValueKind::fixed: {
                size_t i = 0;
                for (auto& k : node.children()) {
                    if (!_named(k, f.name)) {
                        continue;
                    }
                    if (i == ops->fixed_count) {
                        _fail(errc::type_mismatch, "more than " + std::to_string(ops->fixed_count) + " elements " + std::string(f.name), at);
                        return false;
                    }
                    const ValueOps* inner = nullptr;
                    value = _again(value, where);   // an element before may have run the program's code
                    void* e = ops->element(value, i, &inner);
                    ++i;
                    if (!from_element(inner, e, k, XmlPath{&at, {}, i, '['}, depth + 1, fields, &f,
                                      anchored_member(where, static_cast<char*>(e) - static_cast<char*>(value)))) {
                        return false;
                    }
                }
                if (i != ops->fixed_count && (i != 0 || (f.flags & Required))) {
                    _fail(i ? errc::type_mismatch : errc::missing_field,
                          std::to_string(i) + " elements " + std::string(f.name) + " where " + std::to_string(ops->fixed_count) + " are wanted", at);
                    return false;
                }
                return true;
            }
            default:
                return true;   // not a list: _field_from's
        }
    }

    SGCL_NOINLINE auto XmlMapper::_write_by_frames(const ValueOps* ops, const void* v, std::string_view name, const XmlPath& path, uint32_t depth,
                                                   const MapperTable* of, const MapperEntry* field, Spot* at) -> xml {
        // The calls' walk, a level a frame: a record's entries (or a
        // scalar's representations) into the builder of its element; a
        // fixed array's, a vector's and a deque's elements by their index,
        // the count read again at each; a set's and a list's elements
        // inside the container's own iteration, by calls (_within). The
        // same element as the calls make, its children in the same order.
        // A frame whose value lies by value inside an element of a vector,
        // a deque or a fixed array keeps the step from the frame it lies in
        // (an entry, the place a getter names, an index) and finds its place
        // again before it reads after the program's code ran (_epoch moved:
        // a getter, a value form, a text type's text, a type's own empty(),
        // a type described object by object, a container's iteration):
        // gone (an index past the count, an optional emptied), a
        // std::logic_error (DESIGN 1514, 1515); a getter's or a value form's value that cannot be copied is
        // written by calls inside its call, the record's place found again
        // for them by this walk (Spot::Frames). A failure's words
        // are the calls'; its path is made of the frames on the failure's
        // way alone (xml_framed_failure)
        if (depth > _calls && sgcl::detail::stack_low()) {
            _fail(errc::unsupported_value, WriterNetWords, path);
            return xml();
        }
        FramedScope framed(_framed);
        const bool outermost = _framed == 1;
        const XmlPath here{nullptr, {}, 0, 0};   // the place of a frame: what is said below it, from it
        // Commit: what the calls do once an element is made, under the
        // frames of the value: the views pushed for it taken back, a
        // getter's or a value form's value held for it let go. The objects
        // a value's pointers lead to are held while its element is made (a
        // frame past the first eight lies in memory the collector does not
        // scan, where the calls' place of the object lay on the stack),
        // counted among the holds of the first frame the value pushes,
        // which its end lets go of
        enum Kind : uint8_t { Element, Indexed, Commit };
        // How a frame's place is found again: kept (the walk's value, an
        // object a pointer leads to, a getter's value held), or from the
        // frame up (its entry under way's member or getter's place, its
        // element under way), or from the calls' spot of the walk's value
        enum Step : uint8_t { Kept, Member, Place, Index, Outer };
        struct Frame {
            const void* p;               // Element: the record, or the scalar whose representations it writes; Indexed: the container
            const MapperTable* t;        // Element: the table; Indexed: the list its elements are written with
            const MapperEntry* named;    // Element: the entry it is the element of (nullptr: the walk's name); Indexed: the entry its elements are
            const ValueOps* ops;         // Indexed: the container's
            size_t next;
            size_t n;
            uint32_t depth;
            uint32_t holds;              // what its value holds, last in held: the objects its pointers lead to, a getter's value
            Kind kind;
            uint8_t views;               // Commit: the views pushed for the value
            bool child;                  // a value of its own under way: the frame's piece in a failure's path
            bool elements;               // Element: child elements beside its text (a blank text is then written as CDATA)
            Step step;                   // how p is found again
            uint32_t up;                 // Member, Place, Index: the frame its value lies in
            uint32_t seen;               // the _epoch p was found at
            const ValueOps* unwrap;      // the optionals p is then taken out of (the outer's operations), or null
        };
        // where a value lies: the step that finds it again, from the frame up
        struct Origin {
            Step step;
            uint32_t up;
        };
        sgcl::detail::FrameStack<Frame, 8> frames;
        vector<tracked_ptr<const void>> held;   // the getters' values and the pointers' objects of the frames open, each until its value is written
        vector<xml::builder> builders;          // the builder of every Element frame open, the innermost last
        std::vector<AttributePrefixes> prefixes;   // the prefixes every Element frame open declared for its "{uri}local" attributes
        xml out;
        // held for the value under way before its first frame, which counts
        // it among its holds
        uint32_t pending = 0;
        auto push = [&](Kind k, const void* fp, const MapperTable* ft, const MapperEntry* fe, const ValueOps* fo, size_t n, uint32_t d) -> Frame& {
            Frame& fr = frames.push();
            fr.p = fp;
            fr.t = ft;
            fr.named = fe;
            fr.ops = fo;
            fr.next = 0;
            fr.n = n;
            fr.depth = d;
            fr.holds = pending;
            fr.kind = k;
            fr.views = 0;
            fr.child = false;
            fr.elements = false;
            fr.step = Kept;
            fr.up = 0;
            fr.seen = _epoch;
            fr.unwrap = nullptr;
            pending = 0;
            return fr;
        };
        auto name_of = [&](const MapperEntry* named) -> std::string_view {
            return named ? named->name : name;
        };
        // The value a getter or a value form gives, for a frame: its place
        // (a member a function names), or a copy held in a managed object
        // until it is written; nullptr when it can be neither (a value that
        // cannot be copied: written inside the getter's call)
        auto got = [&](const MapperAccessor& a, const void* object, bool& kept) -> const void* {
            kept = false;
            if (a.get_place) {
                return a.get_place(a.get_fn, object);   // a member a pointer or an offset names: no code of the program's
            }
            if (a.hold) {
                _ran();
                tracked_ptr<const void> x = a.hold(a.get_fn, object);
                _ran();
                const void* place = x.get();
                held.push_back(x);
                kept = true;
                return place;
            }
            return nullptr;
        };
        // an element made whole: a child of the element around it, or the walk's
        auto deliver = [&](const xml& e) {
            if (!e.exists()) {
                return;
            }
            if (builders.empty()) {
                out = e;
            } else {
                builders.back().push_back(e);
            }
        };
        // the element of a value's entries, as _element_of begins it
        auto open = [&](const void* vp, const MapperTable& t, const MapperEntry* named, uint32_t d, Origin o, const ValueOps* unwrap) {
            const std::string_view nm = name_of(named);
            const Expanded x = _expanded(nm);
            xml::builder& b = builders.emplace_back(string(x.expanded ? x.local : nm));
            if (x.expanded) {
                b.set(string("xmlns"), string(x.uri));
            }
            Frame& fr = push(Element, vp, &t, named, nullptr, t.count, d);
            fr.elements = std::any_of(t.begin(), t.end(), [](const auto& f) { return !(f.flags & (Attribute | Text | NoGet)); });
            fr.step = o.step;
            fr.up = o.up;
            fr.unwrap = o.step == Kept ? nullptr : unwrap;
            prefixes.emplace_back();
        };
        // the place of the value under way of frame k (an entry, or an
        // element by its index), found again from it; a member of a frame
        // whose own place is kept is kept too (kept_in), unless an optional
        // it is taken out of may be emptied (DESIGN 1515)
        auto origin_in = [&](size_t k, Step step) -> Origin {
            return Origin{step, uint32_t(k)};
        };
        auto kept_in = [&](Origin o) -> Origin {
            return (o.step == Member || o.step == Place) && frames.at(o.up).step == Kept ? Origin{Kept, 0} : o;
        };
        // The place a step gives from frame up, whose own place is found
        // (its entry under way's member or getter's place, its element
        // under way; Outer: the calls' spot of the walk's value), the
        // optionals unwrap names then taken out of; null: gone (an index
        // past the count, an optional emptied)
        auto derive = [&](Step step, uint32_t up, const ValueOps* unwrap) -> const void* {
            const void* p = nullptr;
            if (step == Outer) {
                p = _refind(*at);
            } else {
                const Frame& u = frames.at(up);
                if (u.p) {
                    if (step == Index) {
                        const size_t i = u.next - 1;
                        if (i < (u.ops->kind == ValueKind::sequence ? u.ops->count(u.p) : u.ops->fixed_count)) {
                            const ValueOps* eo = nullptr;
                            p = u.ops->element_of(u.p, i, &eo);
                        }
                    } else {
                        const MapperEntry& e = u.t->entries[u.next - 1];
                        if (step == Member) {
                            p = e.at(u.p);
                        } else {
                            const MapperAccessor& a = u.t->accessors[e.accessor - 1];
                            p = a.get_place(a.get_fn, u.p);
                        }
                    }
                }
            }
            for (const ValueOps* o = unwrap; p && o && o->kind == ValueKind::optional; o = o->inner()) {
                p = o->has_value(p) ? o->value(p) : nullptr;
            }
            return p;
        };
        // The places of the frames from the first found before the
        // program's code last ran up to frame k, found again, the outermost
        // first; one gone (an index past the count, an optional emptied) a
        // std::logic_error (DESIGN 1514, 1515)
        auto refind = [&](size_t k) -> bool {
            size_t lo = k;
            for (size_t j = k;;) {
                const Frame& f = frames.at(j);
                if (f.step == Kept || f.seen == _epoch) {
                    break;
                }
                lo = j;
                if (f.step == Outer) {
                    break;
                }
                j = f.up;
            }
            for (size_t m = lo; m <= k; ++m) {
                Frame& f = frames.at(m);
                if (f.kind == Commit || f.step == Kept || f.seen == _epoch) {
                    continue;
                }
                const void* p = derive(f.step, f.up, f.unwrap);
                f.p = p;
                f.seen = _epoch;
                if (!p) {
                    _gone_writing();   // its element is gone: std::logic_error (DESIGN 1514, 1515)
                }
            }
            return true;
        };
        // The place of a value under way that has no frame yet (o: where it
        // lies), found again after the program's code ran inside its making
        // (a describe of a type described object by object, a getter's or a
        // value form's call by calls): its frame up found again first (a
        // frame gone, std::logic_error); null when the value itself is gone
        auto place_of = [&](Origin o, const ValueOps* unwrap) -> const void* {
            if (o.step != Outer && !refind(o.up)) {
                return nullptr;
            }
            return derive(o.step, o.up, unwrap);
        };
        // The counts of the vectors and deques around a value under way (o:
        // where it lies), their frames found again first, the outermost
        // last, then the calls' around the walk's value (Outer), as
        // _counts_around gives them for a Same spot; a gone frame counts as
        // no count a vector can have
        auto counts_of = [&](Origin o, SameKeep& k) {
            if (o.step != Outer && o.step != Kept && !refind(o.up)) {
                k.counts.push_back(SIZE_MAX);
                return;
            }
            Step step = o.step;
            uint32_t up = o.up;
            while (step != Kept) {
                if (step == Outer) {
                    _counts_around(at, k);
                    return;
                }
                const Frame& f = frames.at(up);
                if (step == Index && f.ops->kind == ValueKind::sequence) {
                    k.counts.push_back(f.p ? f.ops->count(f.p) : SIZE_MAX);
                }
                step = f.step;
                up = f.up;
            }
        };
        // A call by calls inside this walk (a getter's or a value form's
        // value that cannot be copied) given the place of a value this walk
        // keeps (Spot::Frames): found again by place_of, the counts around
        // it by counts_of
        struct Finder : FramesPlace {
            decltype(place_of)* walk;
            decltype(counts_of)* counted;
            Origin o;
            const ValueOps* unwrap;
        };
        auto finder = [&](Origin o, const ValueOps* unwrap) -> Finder {
            Finder f{};
            f.find = [](const FramesPlace& self) -> const void* {
                const Finder& w = static_cast<const Finder&>(self);
                return (*w.walk)(w.o, w.unwrap);
            };
            f.counts = [](const FramesPlace& self, SameKeep& k) {
                const Finder& w = static_cast<const Finder&>(self);
                (*w.counted)(w.o, k);
            };
            f.walk = &place_of;
            f.counted = &counts_of;
            f.o = o;
            f.unwrap = unwrap;
            return f;
        };
        // a value's element, as element() makes it: made whole (0, into
        // made), its frame pushed (1), failed (-1)
        auto start_value = [&](const void* vp, const ValueOps* vo, const MapperEntry* named, const MapperTable* vl, const MapperEntry* vf, uint32_t d,
                               xml& made, Origin o) -> int {
            if (d > MaxDepth) {
                _fail(errc::unsupported_value, "nested deeper than 512 elements: a cycle?", here);
                return -1;
            }
            const std::string_view nm = name_of(named);
            if (!_element_name_ok(nm, here)) {
                return -1;
            }
            // the optionals the value is taken out of, found again through
            // them; an object a pointer leads to keeps its place
            const ValueOps* const outer = vo;
        again_value:
            while (vo->kind == ValueKind::optional || vo->kind == ValueKind::pointer) {
                if (!vo->has_value(vp)) {
                    made = xml();
                    return 0;
                }
                const void* object = vo->value(vp);
                if (vo->kind == ValueKind::pointer) {
                    held.emplace_back(vo->pointer_of(vp));
                    ++pending;
                    o.step = Kept;
                }
                vp = object;
                vo = vo->inner();
            }
            const ValueOps* const unwrap = vo != outer ? outer : nullptr;
            if (!unwrap) {
                o = kept_in(o);   // no optional to empty: a member of a kept place is kept
            }
            if (xml_scalar(vo->kind) && views.empty()) [[likely]] {
                made = _scalar_element(vo, vp, nm, here, vl, vf);
                return failure ? -1 : 0;
            }
            // a view's value form: its value, of its type plainly, under the
            // same name at the same depth, as _value_form_element writes it
            auto value_form = [&](const MapperTable& vt) -> int {
                // a value form's getter is the program's (never a place):
                // its value held, or written inside its call when it
                // cannot be copied
                bool kept = false;
                const void* x = got(*vt.value_form, vp, kept);
                if (!x) {
                    // the value kept while vp keeps its place, which this
                    // walk finds again for the calls (a value inside an
                    // element of a vector, a deque or a fixed array)
                    WithinCalls w(_within);
                    const Finder fp = finder(o, unwrap);
                    Spot bridge{nullptr, static_cast<const FramesPlace*>(&fp), 0, nullptr, vp, _epoch, Spot::Frames};
                    made = _value_form_element(vo, vp, &vt, nm, here, d, o.step == Kept ? nullptr : &bridge);
                    return failure ? -1 : 0;
                }
                o.step = Kept;   // a value held
                const uint8_t pushed = views.push(vo, nullptr) ? 1 : 0;
                if (pushed || kept) {
                    Frame& c = push(Commit, nullptr, nullptr, nullptr, nullptr, 0, d);
                    c.views = pushed;
                    c.holds += kept ? 1 : 0;   // the value form's value, above the pointers' objects
                }
                vp = x;
                vo = vt.value_form->value_ops;
                vl = nullptr;
                vf = nullptr;
                return 1;
            };
            if (!views.empty() && vo->kind != ValueKind::record) [[unlikely]] {
                if (const MapperTable* t = views.find(vo)) {
                    // _viewed_element's
                    if (!t->count && t->value_form && t->value_form->get) {
                        const int r = value_form(*t);
                        if (r <= 0) {
                            return r;   // failed, or written inside the getter's call
                        }
                        goto again_value;
                    }
                    const ViewedEntries w = viewed_entries(*t, vo->kind);
                    if (w.only) {
                        // a scalar's one representation (the first readable
                        // one omit_empty does not take out, else its own
                        // text), by calls: _viewed_element decides it for
                        // both walks (DESIGN 1515), the place found again
                        // by this walk
                        WithinCalls calls(_within);
                        const Finder fp = finder(o, unwrap);
                        Spot bridge{nullptr, static_cast<const FramesPlace*>(&fp), 0, nullptr, vp, _epoch, Spot::Frames};
                        made = _viewed_element(vo, vp, t, nm, here, d, vl, vf, o.step == Kept ? nullptr : &bridge);
                        return failure ? -1 : 0;
                    }
                    const uint8_t pushed = views.push(vo, nullptr) ? 1 : 0;
                    if (pushed) {
                        push(Commit, nullptr, nullptr, nullptr, nullptr, 0, d).views = pushed;
                    }
                    if (w.first == t->count) {
                        goto again_value;   // the type plainly: none readable
                    }
                    open(vp, *t, named, d, o, unwrap);   // a child for each readable entry
                    return 1;
                }
            }
            if (xml_scalar(vo->kind)) {
                made = _scalar_element(vo, vp, nm, here, vl, vf);
                return failure ? -1 : 0;
            }
            if (vo->kind != ValueKind::record) {
                _unsupported(vo, here);
                return -1;
            }
            // a type described object by object: its describe, the
            // program's code, after which a value inside an element of a
            // vector, a deque or a fixed array is found again before its
            // frame is pushed (marked found now)
            if (vo->per_object) [[unlikely]] {
                _ran();
            }
            const MapperTable* t = record_table(vp, vo, views, _frames, d);
            if (vo->per_object) [[unlikely]] {
                _ran();
                if (o.step != Kept && !(vp = place_of(o, unwrap))) {
                    _gone_writing();   // gone while the type described itself
                }
            }
            if (!t) {
                _fail(errc::unsupported_value, no_view_message(vo), here);
                return -1;
            }
            if (writes_value_form(*t)) [[unlikely]] {
                const int r = value_form(*t);
                if (r <= 0) {
                    return r;
                }
                goto again_value;
            }
            open(vp, *t, named, d, o, unwrap);
            return 1;
        };
        // a value made whole lets go of what it held at once, one that
        // failed leaves it to the walk's end
        auto start = [&](const void* vp, const ValueOps* vo, const MapperEntry* named, const MapperTable* vl, const MapperEntry* vf, uint32_t d, Origin o) -> int {
            xml made;
            const int r = start_value(vp, vo, named, vl, vf, d, made, o);
            if (r == 0) {
                for (; pending; --pending) {
                    held.pop_back();
                }
                deliver(made);
            }
            return r;
        };
        // the elements of a list field, as _children_list makes them: by
        // their index (a fixed array, a vector, a deque), or by calls: over
        // the held nodes of a set's or a list's of the library whose
        // elements run the program's code, else inside the container's own
        // iteration, which alone keeps an element another actor may erase
        auto start_list = [&](const void* lp, const ValueOps* lo, const MapperTable* fl, const MapperEntry* fe, uint32_t d, Origin o) -> int {
            o = kept_in(o);
            if (lo->kind == ValueKind::fixed || (lo->in_place && lo->element_of && !_anchors.program_container(lo))) {
                Frame& fr = push(Indexed, lp, fl, fe, lo, lo->kind == ValueKind::fixed ? lo->fixed_count : lo->count(lp), d);
                fr.step = o.step;
                fr.up = o.up;
                return 1;
            }
            // a set's, a list's of the library's held by their nodes, the
            // container found again by this walk after the program's code
            // ran (_held_list, package 1576)
            WithinCalls w(_within);
            const Finder fp = finder(o, nullptr);
            Spot bridge{nullptr, static_cast<const FramesPlace*>(&fp), 0, nullptr, lp, _epoch, Spot::Frames};
            return _children_list(builders.back(), *fe, lp, lo, fl, here, d, o.step == Kept ? nullptr : &bridge) ? 0 : -1;
        };
        int s = start(v, ops, nullptr, of, field, depth, Origin{at ? Outer : Kept, 0});
        while (s >= 0 && !frames.empty()) {
            Frame& fr = frames.top();
            if (fr.step != Kept && fr.seen != _epoch) [[unlikely]] {
                (void)refind(frames.size() - 1);   // gone: std::logic_error
            }
            fr.child = false;
            if (fr.next == fr.n) {
                // the frame's value whole
                if (fr.kind == Commit) {
                    for (; fr.views; --fr.views) {
                        views.pop();
                    }
                }
                for (; fr.holds; --fr.holds) {
                    held.pop_back();
                }
                const Kind k = fr.kind;
                frames.pop();
                if (k == Element) {
                    const xml e = builders.back().build();
                    builders.pop_back();
                    prefixes.pop_back();
                    deliver(e);
                }
                continue;
            }
            const size_t i = fr.next++;
            if (fr.kind == Element) {
                // _element_of's entry
                const MapperTable& t = *fr.t;
                const MapperEntry& e = t.entries[i];
                const size_t me = frames.size() - 1;
                const void* value = nullptr;
                const ValueOps* vo = e.ops;
                bool kept = false;
                Step step = Member;
                if (e.flags & (NoGet | GetsThrough | Viewed)) [[unlikely]] {
                    if (e.flags & NoGet) {
                        continue;
                    }
                    if (e.flags & GetsThrough) {
                        const MapperAccessor& a = t.accessors[e.accessor - 1];
                        value = got(a, fr.p, kept);
                        vo = a.value_ops;
                        step = kept ? Kept : Place;
                        if (!value) {
                            // a value that cannot be copied: inside the
                            // getter's call, by calls below it, kept while
                            // the record keeps its place, which this walk
                            // finds again for the calls
                            const std::string_view nm = name_of(fr.named);
                            const Expanded x = _expanded(nm);
                            WithinCalls w(_within);
                            const Finder fp = finder(Origin{fr.step, fr.up}, fr.unwrap);
                            Spot bridge{nullptr, static_cast<const FramesPlace*>(&fp), 0, nullptr, fr.p, _epoch, Spot::Frames};
                            if (!_entry_through(builders.back(), t, e, fr.p, prefixes.back(), x, nm, x.expanded ? x.local : nm, here, fr.depth, fr.elements,
                                                fr.step == Kept ? nullptr : &bridge)) {
                                s = -1;
                            }
                            continue;
                        }
                    } else {
                        value = e.at(fr.p);
                    }
                } else {
                    value = e.at(fr.p);
                }
                if (e.flags & OmitEmpty) {
                    const uint32_t was = _epoch;
                    if (_is_empty(vo, value)) {
                        if (kept) {
                            held.pop_back();
                        }
                        continue;
                    }
                    // a type of the program's answered by its own code: the
                    // record found again and the member taken from it (a
                    // value held keeps its place)
                    if (!kept && fr.step != Kept && _epoch != was) [[unlikely]] {
                        (void)refind(me);   // gone: std::logic_error
                        if (step == Member) {
                            value = e.at(fr.p);
                        } else {
                            const MapperAccessor& a = t.accessors[e.accessor - 1];
                            value = a.get_place(a.get_fn, fr.p);
                        }
                    }
                }
                if (e.flags & (Attribute | Text)) {
                    const std::string_view nm = name_of(fr.named);
                    const Expanded x = _expanded(nm);
                    bool ok = false;
                    {
                        ViewScope scope(views, t, e);
                        ok = _attribute_or_text(builders.back(), e, t, value, vo, prefixes.back(), x, nm, x.expanded ? x.local : nm, here, fr.elements);
                    }
                    if (kept) {
                        held.pop_back();
                    }
                    if (!ok) {
                        s = -1;
                    }
                    continue;
                }
                fr.child = true;
                const uint32_t d = fr.depth;
                uint8_t pushed = 0;
                if (e.flags & Viewed) {
                    const MapperAccessor& a = t.accessors[e.accessor - 1];
                    pushed = views.push(a.view_of, a.view) ? 1 : 0;
                }
                if (pushed || kept) {
                    Frame& c = push(Commit, nullptr, nullptr, nullptr, nullptr, 0, d);
                    c.views = pushed;
                    c.holds = kept ? 1 : 0;
                }
                const Origin o = step == Kept ? Origin{Kept, 0} : origin_in(me, step);
                if (xml_list(vo)) {
                    s = start_list(value, vo, &t, &e, d, o);
                } else {
                    s = start(value, vo, &e, &t, &e, d + 1, o);
                }
                continue;
            }
            // Indexed: an element by its index, a vector's or a deque's count
            // read again (a callback may have changed it: never a read past
            // its end; the elements it still has)
            if (fr.ops->kind == ValueKind::sequence && i >= fr.ops->count(fr.p)) [[unlikely]] {
                fr.next = fr.n;
                continue;
            }
            fr.child = true;
            const ValueOps* in = fr.ops->inner();
            if (xml_list(in)) {
                _fail(errc::unsupported_value, "a list of lists has no form in XML", here);
                s = -1;
                break;
            }
            const ValueOps* eo = nullptr;
            const void* ep = fr.ops->element_of(fr.p, i, &eo);
            s = start(ep, in, fr.named, fr.t, fr.named, fr.depth + 1, Origin{Index, uint32_t(frames.size() - 1)});
        }
        if (s >= 0) {
            return out;
        }
        // the views of the Commits still open given back, the innermost
        // first, as the calls' scopes give them back; the path of the
        // failure from the frames with a value of their own under way
        std::string pieces;
        for (size_t k = frames.size(); k-- > 0;) {
            Frame& fr = frames.at(k);
            if (fr.kind == Commit) {
                for (; fr.views; --fr.views) {
                    views.pop();
                }
            }
        }
        for (size_t k = 0; k < frames.size(); ++k) {
            const Frame& fr = frames.at(k);
            if (!fr.child) {
                continue;
            }
            if (fr.kind == Element) {
                xml_piece(pieces, fr.t->entries[fr.next - 1].name);
            } else if (fr.kind == Indexed) {
                xml_piece(pieces, fr.next);
            }
        }
        xml_framed_failure(failure, path, pieces, outermost);
        return xml();
    }

    SGCL_NOINLINE bool XmlMapper::_read_by_frames(const ValueOps* ops, void* v, const xml& node, const XmlPath& path, uint32_t depth,
                                                  const MapperTable* of, const MapperEntry* field, AnchorAt at) {
        // The calls' walk, a level a frame. A frame points at its value,
        // which the caller's T holds (a record's fields in place, a
        // pointer's object its pointer holds, held besides while the value
        // is read), or a block or a value this walk holds: a set's, an
        // immutable sequence's, a dynamic_array's and a forward_list's
        // elements made apart in a managed block, read there and moved in
        // whole at the end. A vector's, a deque's and a list's pointers lead
        // to objects made apart at the start, held by this walk and filled
        // here, handed to the container by its read_elements at the end;
        // their records by value are read by calls, inside their own
        // read_elements (start_list): no frame keeps a place inside the
        // program's container while its setters run. A frame's place that
        // lies in an optional's value the walk made is found again through
        // that optional's anchor after the program's code ran (gone:
        // std::logic_error, DESIGN 1515), the anchors let go of with the
        // frame that took them. A failure
        // leaves what the calls' failure leaves: nothing the program sees,
        // its T dropped; its words are the calls', its path made of the
        // frames on the failure's way alone (xml_framed_failure)
        if (depth > _calls && sgcl::detail::stack_low()) {
            _fail(errc::depth_limit, ReaderNetWords, path);
            return false;
        }
        FramedScope framed(_framed);
        const bool outermost = _framed == 1;
        const XmlPath here{nullptr, {}, 0, 0};   // the place of a frame: what is said below it, from it
        // Commit: what the calls do once a value is read, under the frames
        // of the value: a setter's or a value form's value given to it, the
        // views pushed for it taken back, the values held for it let go.
        // The objects made for a value's pointers are held while it is read
        // (a setter may let go of the pointer that leads to an open one),
        // counted among the holds of the first frame the value pushes, which
        // its end lets go of
        enum Kind : uint8_t { Fields, Staged, Fixed, Pointers, Commit };
        struct Frame {
            void* p;                   // Fields: the record; a list's: the container; Commit: the object a setter or a value form is given its value
            AnchorAt at;               // where p lies, found again after the program's code ran
            size_t anchors;            // the anchors to let go of at its end (SIZE_MAX: none of its own)
            const ValueOps* ops;       // a list's: the container's
            const MapperTable* t;      // Fields: the table; a list's: the list its elements are read with
            const MapperEntry* e;      // a list's: the entry its elements are; Commit: a representation's entry (its piece of the path), or nullptr
            void* staged;              // Staged: the block; Commit: the value made for the setter or the value form
            const MapperAccessor* a;   // Commit: the setter or the value form whose set_from it calls (nullptr: none)
            size_t next;
            size_t n;                  // the entries, or the elements made
            size_t total;              // Fixed: the children of the entry's name; Pointers: the first object's entry in held
            size_t pos;                // a list's: the child of its record's element to look from
            size_t node;               // Fields: its element in nodes; a list's: its record's
            uint32_t depth;
            uint32_t holds;            // what its value holds, last in held: the objects its pointers lead to, a setter's or a value form's value
            Kind kind;
            uint8_t views;             // Commit: the views pushed for the value
            bool child;                // a value of its own under way: the frame's piece in a failure's path
        };
        sgcl::detail::FrameStack<Frame, 8> frames;
        vector<tracked_ptr<const void>> held;   // the blocks, the values and the objects of the frames open, each until its frame ends
        vector<xml> nodes;                      // the element every Fields frame open reads, one a frame
        uint32_t pending = 0;
        size_t pending_anchors = SIZE_MAX;      // the anchors the value under way took, for its first frame to let go of
        auto push = [&](Kind k, void* fp, AnchorAt fa, const ValueOps* fo, const MapperTable* ft, const MapperEntry* fe, size_t n, uint32_t d) -> Frame& {
            Frame& fr = frames.push();
            fr = Frame{fp, fa, pending_anchors, fo, ft, fe, nullptr, nullptr, 0, n, 0, 0, 0, d, pending, k, 0, false};
            pending = 0;
            pending_anchors = SIZE_MAX;
            return fr;
        };
        // the entries of a record from element n: its Fields frame, the
        // element held while it is open
        auto open = [&](void* vp, AnchorAt va, const MapperTable& t, const xml& n, uint32_t d) {
            nodes.push_back(n);
            push(Fields, vp, va, nullptr, &t, nullptr, t.count, d).node = nodes.size() - 1;
        };
        // An entry read through its setter (its value made apart and given
        // to it at the Commit, or the member's place the setter names) or
        // its view: its Commit pushed under it, the value's own place and
        // operations in vp and vo. false: no frame can take it (a setter
        // with no value of its own to make), the calls read it
        auto commit = [&](void* object, AnchorAt oa, const MapperTable& t, const MapperEntry& e, void*& vp, AnchorAt& va, const ValueOps*& vo) -> bool {
            const MapperAccessor* a = nullptr;
            uint32_t holds = 0;
            if (!(e.flags & SetsThrough)) {
                vp = e.at(object);
                va = anchored_member(oa, e.offset);
                vo = e.ops;
            } else {
                const MapperAccessor& setter = t.accessors[e.accessor - 1];
                vo = setter.value_ops;
                if (setter.set_place) {
                    vp = const_cast<void*>(setter.set_place(setter.set_fn, object));
                    va = anchored_member(oa, static_cast<char*>(vp) - static_cast<char*>(object));
                } else if (setter.make && setter.set_from) {
                    tracked_ptr<void> x = setter.make();
                    vp = x.get();
                    va = AnchorAt{};   // held
                    held.push_back(x);
                    holds = 1;
                    a = &setter;
                } else {
                    return false;
                }
            }
            uint8_t pushed = 0;
            if (e.flags & Viewed) {
                const MapperAccessor& w = t.accessors[e.accessor - 1];
                pushed = views.push(w.view_of, w.view) ? 1 : 0;
            }
            Frame& c = push(Commit, object, oa, vo, nullptr, nullptr, 0, 0);
            c.staged = vp;
            c.a = a;
            c.views = pushed;
            c.holds = holds;
            return true;
        };
        // a value from element at, as from_element reads it: read whole
        // (0), its frame pushed (1), failed (-1)
        auto start_value = [&](void* vp, AnchorAt va, const ValueOps* vo, const xml& at, const MapperTable* vl, const MapperEntry* vf, uint32_t d) -> int {
            const xml* cur = &at;
            xml one;   // a representation's element
        again_value:
            if (d > MaxDepth) {
                _fail(errc::depth_limit, "nested deeper than 512 elements", here);
                return -1;
            }
            void* text_in = nullptr;   // the optional an optional's text value lies in (O9)
            const ValueOps* text_opt = nullptr;
            AnchorAt text_at;
            while (vo->kind == ValueKind::optional || vo->kind == ValueKind::pointer) {
                void* object = vo->emplace(vp);
                if (vo->kind == ValueKind::pointer) {
                    held.emplace_back(vo->pointer_of(vp));
                    ++pending;
                    va = AnchorAt{};   // held
                } else if (!xml_scalar(vo->inner()->kind)) {
                    va = _anchor_value(va, vp, vo, object);   // found again through the optional (DESIGN 1515)
                } else if (vo->inner()->kind == ValueKind::text) [[unlikely]] {
                    text_in = vp;
                    text_opt = vo;
                    text_at = va;
                }
                vp = object;
                vo = vo->inner();
            }
            if (!views.empty()) [[unlikely]] {
                if (const MapperTable* t = views.find(vo)) {
                    // _viewed_from's
                    const xml& n = *cur;
                    const bool structured = _has_element_children(n) || (vo->kind == ValueKind::record && n.attributes().size());
                    if (t->value_form && t->value_form->set && (value_form_takes_json(*t) || !structured || !t->count)) {
                        const MapperAccessor& a = *t->value_form;
                        if (!a.make || !a.set_from) {
                            return _viewed_from(vo, vp, t, n, here, d, vl, vf, va) ? 0 : -1;   // by calls inside its setter's call, behind the stack's net
                        }
                        const uint8_t pushed = views.push(vo, nullptr) ? 1 : 0;
                        tracked_ptr<void> x = a.make();
                        held.push_back(x);
                        Frame& c = push(Commit, vp, va, a.value_ops, nullptr, nullptr, 0, d);
                        c.staged = x.get();
                        c.a = &a;
                        c.views = pushed;
                        c.holds += 1;   // the value form's value, above the pointers' objects
                        vp = x.get();
                        va = AnchorAt{};   // held
                        vo = a.value_ops;
                        vl = nullptr;
                        vf = nullptr;
                        goto again_value;
                    }
                    if (vo->kind == ValueKind::record || (structured && t->count && !xml_scalar(vo->kind))) {
                        open(vp, va, *t, n, d);   // a record's entries, or another kind's with children (DESIGN 1538)
                        return 1;
                    }
                    if (structured && t->count) {
                        // the one representation among the children, a
                        // level below, into its entry (its Commit the
                        // entry's piece of the path)
                        size_t k = 0;
                        uint32_t ei = 0;
                        if (!_representation(n, *t, here, k, ei)) {
                            return -1;
                        }
                        one = n.children()[k];
                        const MapperEntry& e = t->entries[ei];
                        const uint8_t pushed = views.push(vo, nullptr) ? 1 : 0;
                        if (e.flags & SetsThrough) {
                            const MapperAccessor& setter = t->accessors[e.accessor - 1];
                            if (setter.set_place) {
                                push(Commit, vp, va, setter.value_ops, nullptr, &e, 0, d).views = pushed;
                                void* place = const_cast<void*>(setter.set_place(setter.set_fn, vp));
                                va = anchored_member(va, static_cast<char*>(place) - static_cast<char*>(vp));
                                vp = place;
                            } else if (setter.make && setter.set_from) {
                                tracked_ptr<void> x = setter.make();
                                held.push_back(x);
                                Frame& c = push(Commit, vp, va, setter.value_ops, nullptr, &e, 0, d);
                                c.staged = x.get();
                                c.a = &setter;
                                c.views = pushed;
                                c.holds += 1;
                                vp = x.get();
                                va = AnchorAt{};   // held
                            } else {
                                const bool ok = _representation_from(*t, e, vp, one, here, d, va);   // by calls inside its setter's call
                                if (pushed) {
                                    views.pop();
                                }
                                return ok ? 0 : -1;
                            }
                            vo = setter.value_ops;
                        } else {
                            push(Commit, vp, va, e.ops, nullptr, &e, 0, d).views = pushed;
                            vp = e.at(vp);
                            va = anchored_member(va, e.offset);
                            vo = e.ops;
                        }
                        cur = &one;
                        vl = t;
                        vf = &e;
                        ++d;
                        goto again_value;
                    }
                    const uint8_t pushed = views.push(vo, nullptr) ? 1 : 0;   // the type plainly
                    if (pushed) {
                        push(Commit, nullptr, AnchorAt{}, nullptr, nullptr, nullptr, 0, d).views = pushed;
                    }
                    goto again_value;
                }
            }
            if (xml_scalar(vo->kind)) {
                const bool ok = _scalar_from(vo, vp, *cur, here, vl, vf);
                if (ok && text_in) [[unlikely]] {
                    _text_stays(text_in, text_at, text_opt, vp);
                }
                return ok ? 0 : -1;
            }
            if (vo->kind != ValueKind::record) {
                _unsupported_read(vo, here);
                return -1;
            }
            if (vo->per_object) [[unlikely]] {
                _ran();   // its describe, the program's code
            }
            const MapperTable* t = record_table(vp, vo, views, _frames, d);
            if (!t) {
                _fail(errc::type_mismatch, no_view_message(vo), here);
                return -1;
            }
            open(_again(vp, va), va, *t, *cur, d);
            return 1;
        };
        // a value read whole lets go of what it held at once (and of the
        // anchors it took), one that failed leaves it to the walk's end
        auto start = [&](void* vp, AnchorAt va, const ValueOps* vo, const xml& at, const MapperTable* vl, const MapperEntry* vf, uint32_t d) -> int {
            const size_t mark = _anchors.size();
            pending_anchors = mark;
            const int r = start_value(vp, va, vo, at, vl, vf, d);
            if (r == 0) {
                for (; pending; --pending) {
                    held.pop_back();
                }
                _anchors.truncate(mark);
            }
            pending_anchors = SIZE_MAX;
            return r;
        };
        // the elements of a list field from the children of the entry's
        // name of nodes[ni], as _field_from_list reads them
        auto start_list = [&](const MapperTable& t, const MapperEntry& e, void* lp, AnchorAt la, const ValueOps* lo, size_t ni, uint32_t d) -> int {
            size_t n = 0;
            for (auto& k : nodes[ni].children()) {
                n += _named(k, e.name) ? 1 : 0;
            }
            if (lo->kind == ValueKind::fixed) {
                Frame& fr = push(Fixed, lp, la, lo, &t, &e, std::min(n, lo->fixed_count), d);
                fr.total = n;
                fr.node = ni;
                return 1;
            }
            if (!lo->in_place && lo->stage && lo->take) {
                tracked_ptr<const void> owner;
                void* block = lo->stage(n, owner);
                held.push_back(owner);
                Frame& fr = push(Staged, lp, la, lo, &t, &e, n, d);
                fr.node = ni;
                fr.staged = block;
                return 1;
            }
            if (lo->in_place && lo->inner()->kind == ValueKind::pointer && !_anchors.program_container(lo)) {
                // A vector's, a deque's, a list's pointers: their objects
                // made apart and held, filled by frames at any depth,
                // handed in at the end (MadePointers); the container holds
                // the n new pointers while they are read. A program's own
                // sequence, whose adding is its code, reads by calls below,
                // found again between one element and the next (DESIGN
                // 1515, round 1)
                MadePointers made{lo->inner(), &held, 0, n};
                const size_t first = held.size();
                lo->read_elements(lp, &made, &made_more, &made_new, nullptr /* in place and never a program's own container (MadePointers, !program_container): core's clear and void adds run none of the program's code; DESIGN 1568 */);
                Frame& fr = push(Pointers, lp, la, lo, &t, &e, n, d);
                fr.node = ni;
                fr.total = first;
                fr.holds += uint32_t(n);
                return 1;
            }
            // A vector, a deque, a list (in place) of records by value, or
            // of anything but pointers: by calls, inside the
            // container's read_elements, as the calls read it — each
            // element made apart on that call's stack and added once whole,
            // so that no place inside the program's container is kept
            // while a setter of the program runs (one may erase or grow
            // it). Core gives such a container no staged form (stage,
            // take) nor an append, so the frames cannot add an element
            // whole without it. Each such level below the calls' levels
            // asks for the stack left, and so does what lies below it (no
            // walk by frames a level: a frame of its own is twice a call's
            // stack). Any other list neither staged nor fixed reads so too
            WithinCalls w(_within);
            return _field_from_list(e, &t, lp, lo, nodes[ni], here, d, la) ? 0 : -1;
        };
        // an entry that is elements, as _field_into reads it
        auto elements_of = [&](const MapperTable& t, const MapperEntry& e, void* vp, AnchorAt va, const ValueOps* vo, size_t ni, uint32_t d) -> int {
            if (xml_list(vo)) {
                return start_list(t, e, vp, va, vo, ni, d);
            }
            const xml k = nodes[ni].child(e.name);
            if (!k.exists()) {
                return _absent(e, here) ? 0 : -1;
            }
            return start(vp, va, vo, k, &t, &e, d + 1);
        };
        // what a list's frame says when it ends with no element of its name
        auto required = [&](const MapperEntry& e) -> bool {
            if (e.flags & Required) {
                _fail(errc::missing_field, "no element " + std::string(e.name), here);
                return false;
            }
            return true;
        };
        int s = start(v, at, ops, node, of, field, depth);
        while (s >= 0 && !frames.empty()) {
            Frame& fr = frames.top();
            fr.child = false;
            if (fr.next == fr.n) {
                // the frame's value whole
                switch (fr.kind) {
                    case Fields:
                        nodes.pop_back();
                        break;
                    case Staged:
                        if (fr.ops->take_checked) [[unlikely]] {
                            // a program's own container: its clear, each add
                            // and a container built apart its code, the
                            // container found where core holds it after each
                            // before core touches it again (DESIGN 1564)
                            struct Look {
                                XmlMapper* self;
                                void* p;
                                AnchorAt at;
                            } look{this, _again(fr.p, fr.at), fr.at};
                            (void)fr.ops->take_checked(look.p, fr.staged, fr.n, &look, [](void* c) {
                                auto& x = *static_cast<Look*>(c);
                                x.self->_ran();
                                x.self->_stays(x.p, x.at);   // gone: std::logic_error
                                return true;
                            });
                        } else {
                            fr.ops->take(_again(fr.p, fr.at), fr.staged, fr.n);   // into the container found again; the library's or std's: its adds run none of the program's code but an element's comparison or hash (core's limit)
                        }
                        held.pop_back();
                        if (fr.n == 0 && !required(*fr.e)) {
                            s = -1;
                        }
                        break;
                    case Pointers: {
                        // the held objects handed in, in order, whatever
                        // a setter did to the container meanwhile; the
                        // frame's holds let go of them below
                        MadePointers made{fr.ops->inner(), &held, fr.total, fr.n};
                        void* c = _again(fr.p, fr.at);   // the container found again (never a program's own: by calls)
                        fr.ops->read_elements(c, &made, &made_more, &made_handed_in, nullptr /* in place and never a program's own container (MadePointers, !program_container): core's clear and void adds run none of the program's code; DESIGN 1568 */);
                        if (fr.n == 0 && !required(*fr.e)) {
                            s = -1;
                        }
                        break;
                    }
                    case Fixed: {
                        const size_t want = fr.ops->fixed_count;
                        if (fr.total > want) {
                            _fail(errc::type_mismatch, "more than " + std::to_string(want) + " elements " + std::string(fr.e->name), here);
                            s = -1;
                        } else if (fr.n != want && (fr.n != 0 || (fr.e->flags & Required))) {
                            _fail(fr.n ? errc::type_mismatch : errc::missing_field,
                                  std::to_string(fr.n) + " elements " + std::string(fr.e->name) + " where " + std::to_string(want) + " are wanted", here);
                            s = -1;
                        }
                        break;
                    }
                    case Commit:
                        // the value read: its setter given it, its views
                        // taken back, as the calls end it (_fill's words)
                        if (fr.a) {
                            // the object found again (gone: std::logic_error),
                            // then its setter, the program's code
                            void* object = _again(fr.p, fr.at);
                            _ran();
                            std::string refused;
                            const int r = fr.a->set_from(fr.a->set_fn, object, fr.staged, &refused);
                            if (r == SetRefused) {
                                _fail(errc::invalid_value, refused.empty() ? std::string("the value was refused") : refused, here);
                                s = -1;
                                break;
                            }
                            if (r != SetDone) {
                                _fail(errc::type_mismatch, "the value could not be read", here);
                                s = -1;
                                break;
                            }
                        }
                        for (; fr.views; --fr.views) {
                            views.pop();
                        }
                        break;
                }
                if (s < 0) {
                    break;
                }
                for (; fr.holds; --fr.holds) {
                    held.pop_back();
                }
                if (fr.anchors != SIZE_MAX) {
                    _anchors.truncate(fr.anchors);
                }
                frames.pop();
                continue;
            }
            const size_t i = fr.next++;
            if (fr.kind == Fields) {
                // _entries_from's entry, the record found again after the
                // program's code an entry before ran (DESIGN 1515)
                const MapperTable& t = *fr.t;
                const MapperEntry& e = t.entries[i];
                if (e.flags & NoSet) {
                    continue;
                }
                fr.p = _again(fr.p, fr.at);
                const size_t ni = fr.node;
                if (e.flags & (Attribute | Text)) {
                    ViewScope scope(views, t, e);
                    if (!_attribute_or_text_from(e, t, fr.p, nodes[ni], here, fr.at)) {
                        s = -1;
                    }
                    continue;
                }
                fr.child = true;
                const uint32_t d = fr.depth;
                if (!(e.flags & (SetsThrough | Viewed))) [[likely]] {
                    s = elements_of(t, e, e.at(fr.p), anchored_member(fr.at, e.offset), e.ops, ni, d);
                    continue;
                }
                if ((e.flags & SetsThrough) && !nodes[ni].child(e.name).exists()) {
                    // a value given to a setter is there only when its
                    // element is (_field_through)
                    if (!_absent(e, here)) {
                        s = -1;
                    }
                    continue;
                }
                void* vp = nullptr;
                AnchorAt va{};
                const ValueOps* vo = nullptr;
                if (commit(fr.p, fr.at, t, e, vp, va, vo)) {
                    s = elements_of(t, e, vp, va, vo, ni, d);
                } else {
                    // a setter with no value of its own to make: by calls,
                    // inside its call, behind the stack's net
                    ViewScope scope(views, t, e);
                    if (!_field_through(e, &t, _again(fr.p, fr.at), nodes[ni], here, d, fr.at)) {
                        s = -1;
                    }
                }
                continue;
            }
            // Staged, Fixed, Pointers: the next child of the entry's name
            // into the element i (there: the children were counted)
            const slice<const xml> kids = nodes[fr.node].children();
            while (fr.pos < kids.size() && !_named(kids[fr.pos], fr.e->name)) {
                ++fr.pos;
            }
            if (fr.pos == kids.size()) [[unlikely]] {
                fr.next = fr.n;   // never: an element holds what it held when its children were counted
                continue;
            }
            const xml k = kids[fr.pos++];
            const ValueOps* in = fr.ops->inner();
            void* ep = nullptr;
            AnchorAt ea{};
            if (fr.kind == Staged) {
                ep = static_cast<char*>(fr.staged) + i * fr.ops->stage_stride;
            } else if (fr.kind == Pointers) {
                ep = const_cast<void*>(held[fr.total + i].get());   // the object made for the element i, held until the frame ends
                in = in->inner();
            } else {
                // a fixed array's, a member of its record, as the calls read
                // it: the array found again, its element at its offset
                fr.p = _again(fr.p, fr.at);
                ep = fr.ops->element(fr.p, i, &in);
                ea = anchored_member(fr.at, static_cast<char*>(ep) - static_cast<char*>(fr.p));
            }
            fr.child = true;
            s = start(ep, ea, in, k, fr.t, fr.e, fr.depth + 1);
        }
        if (s >= 0) {
            return true;
        }
        // the views of the Commits still open given back, the innermost
        // first, as the calls' scopes give them back; the path of the
        // failure from the frames with a value of their own under way and
        // the representations' Commits
        std::string pieces;
        for (size_t k = frames.size(); k-- > 0;) {
            Frame& fr = frames.at(k);
            if (fr.kind == Commit) {
                for (; fr.views; --fr.views) {
                    views.pop();
                }
            } else if (fr.kind == Pointers) {
                // the container given the elements read whole before the
                // failing one, as the calls' read_elements leaves it
                MadePointers made{fr.ops->inner(), &held, fr.total, fr.child ? fr.next - 1 : fr.next};
                fr.ops->read_elements(_again(fr.p, fr.at), &made, &made_more, &made_handed_in, nullptr /* in place and never a program's own container (MadePointers, !program_container): core's clear and void adds run none of the program's code; DESIGN 1568 */);
            }
        }
        for (size_t k = 0; k < frames.size(); ++k) {
            const Frame& fr = frames.at(k);
            if (fr.kind == Commit) {
                if (fr.e) {
                    xml_piece(pieces, fr.e->name);
                }
                continue;
            }
            if (!fr.child) {
                continue;
            }
            if (fr.kind == Fields) {
                xml_piece(pieces, fr.t->entries[fr.next - 1].name);
            } else {
                xml_piece(pieces, fr.next);
            }
        }
        xml_framed_failure(failure, path, pieces, outermost);
        return false;
    }
}

namespace sgcl::inline v1::encoding::detail {
    xml::error xml_map_error(const XmlMapFailure& f, uint64_t offset) noexcept {
        xml::error e(f.code, offset, string(f.what));
        e.set_path(string(f.path));
        return e;
    }
}
