//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#include <sgcl/core/detail/value_ops.h>
#include <sgcl/core/mapper.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/detail/kept_way.h>
#include <src/encoding/detail/kept_way.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string_view>
#include <typeinfo>
#include <vector>

namespace sgcl::inline v1::detail {
    // One message for json's and cbor's writers (DESIGN 1514): a mistake of
    // the program, knowable from its own code, so a logic error
    void KeptWay::gone() {
        throw std::logic_error("json::stringify, cbor::encode: the program's code (a getter, a value form, a to_text, an emptiness test) changed a container while it was written, and the element being written is gone");
    }

    // One message for json's and cbor's readers (DESIGN 1528), a mistake of
    // the program as the writers' is
    void read_gone() {
        throw std::logic_error("json::parse, json::as, cbor::decode: the program's code (a setter, a value form, a from_text, a from_json, a container's own operation) emptied or changed what holds a value while it was read, and the value being read is gone");
    }

    bool plain_record(const MapperTable& t, const ViewSet& views) noexcept {
        if (t.count == 0 || t.representations || t.unknown != NoUnknown) {
            return false;
        }
        for (const MapperEntry& e : t) {
            if ((e.flags & (GetsThrough | Viewed)) || !runs_no_code(e.ops, views)) {
                return false;
            }
        }
        return true;
    }

    namespace {
        // The closed list (DESIGN 1507, round 3): a container template by its
        // name, the names of its namespace below the head (one, or a
        // namespace of the library's and the template's), never a namespace
        // alone. The library's: what count(), element_of() and for_each()
        // (a map's for_each_entry) call of them is their own code — their
        // count kept, their raw or node iterators, noexcept — and none of
        // their template arguments reaches it: the element's type is never
        // called by them, a hash, an equality or a comparison neither (a
        // node's links, not the keys, lead the iteration). Off the list:
        // sgcl::range (its iterator's code), sgcl::generator (a coroutine),
        // the concurrent containers, weak_map, weak_set, every name not
        // here. Each entry matched by its length first, the most written
        // ones first.

        // A name of the list with its length, measured once when the table
        // is made (no strlen in the search)
        struct ListName {
            const char* text;
            size_t size;

            template<size_t N>
            consteval ListName(const char (&s)[N]) noexcept : text(s), size(N - 1) {
            }

            constexpr std::string_view view() const noexcept {
                return std::string_view(text, size);
            }
        };

        struct ListEntry {
            ListName outer;   // a namespace below the head, or the template
            ListName name;    // the template under that namespace, or empty
        };

        constexpr ListEntry LibraryList[] = {
            // the most written first: the search stops at the first match
            {"vector", ""},
            {"deque", ""},
            {"list", ""},
            {"map", ""},
            {"set", ""},
            {"sorted_map", ""},
            {"sorted_set", ""},
            {"slice", ""},
            {"dynamic_array", ""},
            {"flat_map", ""},
            {"flat_set", ""},
            {"forward_list", ""},
            {"inplace_vector", ""},
            {"multimap", ""},
            {"multiset", ""},
            {"ordered_map", ""},
            {"ordered_set", ""},
            {"sorted_multimap", ""},
            {"sorted_multiset", ""},
            {"immutable", "vector"},
            {"immutable", "list"},
            {"immutable", "map"},
            {"immutable", "set"},
        };

        // std's, the second class: walked by index, its count and element
        // read through calls that may run a program allocator's pointer
        // type, never inside a noexcept function. std's node containers are
        // not here: found by position they would be the same calls, and a
        // moved one is gone in any case (DESIGN 1514), so they go as a
        // program's container goes
        constexpr ListEntry StandardList[] = {
            {"vector", ""},
            {"deque", ""},
        };

        // Every entry once (a static_assert)
        template<size_t N>
        constexpr bool distinct(const ListEntry (&list)[N]) noexcept {
            for (size_t i = 0; i < N; ++i) {
                for (size_t k = i + 1; k < N; ++k) {
                    if (list[i].outer.view() == list[k].outer.view() && list[i].name.view() == list[k].name.view()) {
                        return false;
                    }
                }
            }
            return true;
        }

        static_assert(distinct(LibraryList));
        static_assert(distinct(StandardList));

        // A type's name as the compiler's type_info gives it: MSVC's with
        // its class-key taken off
        const char* name_of(const std::type_info& t) noexcept {
            const char* n = t.name();
#if defined(_MSC_VER)
            for (const std::string_view key : {std::string_view("class "), std::string_view("struct ")}) {
                if (std::string_view(n).starts_with(key)) {
                    n += key.size();
                    break;
                }
            }
#endif
            return n;
        }

        // The head of the names of a namespace: what precedes the name of
        // `vector` in the name of `vector<int>` of that namespace — the
        // compiler's own spelling of the namespace, its inline one included
        // ("N4sgcl2v1", "NSt3__1", libstdc++'s "St"; MSVC's "sgcl::v1::",
        // "std::"). Measured once, at the first call
        std::string_view head_of(const std::type_info& t) noexcept {
            const std::string_view n = name_of(t);
#if defined(_MSC_VER)
            const size_t at = n.find("vector<");
#else
            const size_t at = n.find("6vectorI");
#endif
            return at == std::string_view::npos ? std::string_view("\x01") : n.substr(0, at);   // a head no name has
        }

        // Whether the name n begins with s: its characters compared one by
        // one up to the first that differs (n's NUL differs from every
        // character of s), so no length of n is taken. A type's name is read
        // per container written: no strlen, no memcmp call per test
        bool begins(const char* n, std::string_view s) noexcept {
            for (const char c : s) {
                if (*n++ != c) {
                    return false;
                }
            }
            return true;
        }

#if defined(_MSC_VER)
        // MSVC (UNTESTED): the names below the head apart by "::" up to "<",
        // one or two, looked up in the list
        template<size_t N>
        bool listed_at(const char* rest, const ListEntry (&list)[N]) noexcept {
            std::string_view r(rest);
            const size_t open = r.find('<');
            if (open == std::string_view::npos) {
                return false;
            }
            r = r.substr(0, open);
            std::string_view names[2];
            size_t count = 0;
            for (;;) {
                const size_t sep = r.find("::");
                if (count == 2 || r.empty()) {
                    return false;
                }
                names[count++] = r.substr(0, sep);
                if (sep == std::string_view::npos) {
                    break;
                }
                r.remove_prefix(sep + 2);
            }
            const std::string_view outer = names[0];
            const std::string_view name = count == 1 ? std::string_view() : names[1];
            for (const ListEntry& e : list) {
                if (e.outer.view() == outer && e.name.view() == name) {
                    return true;
                }
            }
            return false;
        }
#else
        // Every name of the lists fits two words: same_name compares it by
        // its first and its last eight bytes
        template<size_t N>
        constexpr bool fits_two_words(const ListEntry (&list)[N]) noexcept {
            for (const ListEntry& e : list) {
                if (e.outer.size > 16 || e.name.size > 16) {
                    return false;
                }
            }
            return true;
        }

        static_assert(fits_two_words(LibraryList));
        static_assert(fits_two_words(StandardList));

        // The n characters of a source name at p against a name of the list of
        // that length (at most 16): the mangling's digits say the n
        // characters are there, so the words read stay inside the name; a
        // name shorter than a word compared character by character
        bool same_name(const char* p, const ListName& s) noexcept {
            const size_t n = s.size;
            if (n >= 8) {
                uint64_t a, b, c, d;
                std::memcpy(&a, p, 8);
                std::memcpy(&b, s.text, 8);
                std::memcpy(&c, p + n - 8, 8);
                std::memcpy(&d, s.text + n - 8, 8);
                return ((a ^ b) | (c ^ d)) == 0;
            }
            for (size_t i = 0; i < n; ++i) {
                if (p[i] != s.text[i]) {
                    return false;
                }
            }
            return true;
        }

        // A source name's length (Itanium: its digits), p past them
        size_t length_at(const char*& p) noexcept {
            size_t n = 0;
            while (uint8_t(*p - '0') <= 9 && n < 4096) {
                n = n * 10 + size_t(*p++ - '0');
            }
            return n;
        }

        // Itanium: the template's source names below the head, one or two,
        // each its length and its identifier, then its arguments' 'I'
        // ("6vectorI...", "9immutable6vectorI..."), matched against the
        // list's entries of that length
        template<size_t N>
        bool listed_at(const char* rest, const ListEntry (&list)[N]) noexcept {
            const char* p = rest;
            const size_t n = length_at(p);
            if (n == 0) {
                return false;
            }
            for (const ListEntry& e : list) {
                if (e.outer.size != n || !same_name(p, e.outer)) {
                    continue;
                }
                const char* q = p + n;   // the identifier is there, n characters as its digits say
                if (e.name.size == 0) {
                    if (*q == 'I') {
                        return true;
                    }
                    continue;
                }
                const size_t m = length_at(q);
                if (m == e.name.size && same_name(q, e.name) && q[m] == 'I') {
                    return true;
                }
            }
            return false;
        }
#endif
    }

    ContainerClass container_class(const ValueOps* ops) noexcept {
        if (!ops->type_id) {
            return ContainerClass::program;
        }
        static const std::string_view library = head_of(typeid(vector<int>));
        static const std::string_view standard = head_of(typeid(std::vector<int>));
        const char* n = name_of(*ops->type_id);
        if (begins(n, library)) {
            if (listed_at(n + library.size(), LibraryList)) {
                return ContainerClass::library;
            }
        } else if (begins(n, standard)) {
            if (listed_at(n + standard.size(), StandardList)) {
                return ContainerClass::standard;
            }
        }
        return ContainerClass::program;
    }

    bool adds_run_code(const ValueOps* ops) noexcept {
        if (container_class(ops) == ContainerClass::program) {
            return true;
        }
        if (ops->kind == ValueKind::set) {
            return !runs_no_code(ops->inner());
        }
        if (ops->kind == ValueKind::map) {
            return key_runs_code(ops->key());
        }
        return false;
    }

    const MapperEntry* written_representation(const MapperTable& t, KeptWay& way, const KeptWay::Place& here, const void*& p) {
        for (const MapperEntry& e : t) {
            if (e.flags & NoGet) {
                continue;   // only set: no representation written
            }
            if (!(e.flags & OmitEmpty)) {
                return &e;
            }
            bool empty = false;
            bool ran = (e.flags & GetsThrough) != 0;   // the program's getter
            (void)emit_entry(t, e, p, [&](const void* v, const ValueOps* o) {
                ran = ran || !empty_runs_no_code(o);
                empty = o->is_empty(v);
                return true;
            });
            if (ran) {
                p = way.again_or_throw(here);
            }
            if (!empty) {
                return &e;
            }
        }
        return nullptr;
    }

    bool found_by_position(const ValueOps* ops) noexcept {
        return !ops->hashed && container_class(ops) == ContainerClass::library && (ops->kind != ValueKind::map || runs_no_code(ops->key()));
    }

    void KeptWay::_grow(uintptr_t holder, const void* found, const ValueOps* ops, size_t index, Kind kind, const void* container, const void* node) {
        _links.push_back(Link{holder, found, ops, index, container, node, kind});
    }

    namespace {
        // The element (or the map's value) at a position of a container's
        // own iteration: nullptr past its end. Only over a container
        // found_by_position allows: the iteration of a container of the
        // library's list, a map's keys strings, integers or booleans
        // (key_text's views and digits), none of the program's code
        struct Nth {
            size_t left;
            const void* found;
        };

        const void* nth_of(const void* container, const ValueOps* ops, size_t position, bool entry) noexcept {
            Nth n{position, nullptr};
            if (entry) {
                (void)ops->for_each_entry(container, &n, [](void* c, std::string_view, const void* v) -> bool {
                    auto& x = *static_cast<Nth*>(c);
                    if (x.left--) {
                        return true;
                    }
                    x.found = v;
                    return false;
                }, false);
            } else {
                (void)ops->for_each(container, &n, [](void* c, const void* e) -> bool {
                    auto& x = *static_cast<Nth*>(c);
                    if (x.left--) {
                        return true;
                    }
                    x.found = e;
                    return false;
                });
            }
            return n.found;
        }
    }

    // A link of the first class found again: the library's own operations
    // (a container of the library's list, std::optional, a variant), none of
    // the program's code, so noexcept
    bool KeptWay::_step(Link& l, const void* holder) noexcept {
        const ValueOps* o = nullptr;
        switch (l.kind) {
            case Element:
                if (l.index >= l.ops->count(holder)) {
                    return false;
                }
                l.found = l.ops->element_of(holder, l.index, &o);
                break;
            case Optional:
                if (!l.ops->has_value(holder)) {
                    return false;
                }
                l.found = l.ops->value(holder);
                break;
            case Alternative:
                if (l.ops->index(holder) != l.index) {
                    return false;
                }
                l.found = l.ops->alternative(holder, &o);
                if (!l.found) {
                    return false;   // valueless by an exception
                }
                break;
            case Iterated:
            case IteratedEntry:
                if (holder != l.container) {
                    // the container moved: the element at the same position
                    // of its iteration, where it lies now, where that
                    // iteration is the library's (found_by_position: none of
                    // the program's code); else what the way led to is gone
                    // (DESIGN 1514)
                    if (!found_by_position(l.ops)) {
                        return false;
                    }
                    l.found = nth_of(holder, l.ops, l.index, l.kind == IteratedEntry);
                    if (!l.found) {
                        return false;
                    }
                    l.container = holder;
                }
                break;
            case HeldEntry:
                // a held map's value or a held set's or list's element: its
                // node held by the walk, its memory valid, its entry alive
                // while the container, where it lies now, still links it
                // (DESIGN 1558, package 1576): a container moved with its
                // nodes keeps it; erased, or the container moved by a copy
                // (its old nodes destroyed with the old one), what the way led
                // to is gone (DESIGN 1514): no node of the copy is taken for
                // it, a list's by its position neither (the program's code may
                // have erased elements before it moved the container)
                if (!l.ops->held_in(holder, l.node)) {
                    return false;
                }
                break;
            case Anchor:
            case StandardElement:
                break;
        }
        return true;
    }

    // A std vector's or deque's element by its index, the second class: its
    // count and its element through std's code over the allocator's pointer
    // type, which may be the program's, so never inside a noexcept function
    // (an exception of the program goes out to the writer's caller, nothing
    // read before the call used after it but the container's place, which
    // std's own member function is given). An index past the count is gone
    bool KeptWay::_standard_step(Link& l, const void* holder) {
        if (l.index >= l.ops->count(holder)) {
            return false;
        }
        const ValueOps* o = nullptr;
        l.found = l.ops->element_of(holder, l.index, &o);
        return true;
    }

    // Not noexcept: a link of the second class takes its step through std's
    // code over a program allocator's pointer; each link of the first class
    // takes its step in the noexcept _step
    bool KeptWay::_find_again(uint32_t k) {
        uint32_t m = k;
        while (m > 0 && _links[m - 1].kind != Anchor) {
            --m;   // an anchor's object stays where it is: the way starts after it
        }
        for (; m < k; ++m) {
            Link& l = _links[m];
            const void* holder = reinterpret_cast<const void*>(_base(m) + l.holder);
            if (l.kind == StandardElement ? !_standard_step(l, holder) : !_step(l, holder)) {
                return false;
            }
        }
        return true;
    }

    bool value_runs_code(const ValueOps* top, const ViewSet& views) {
        constexpr size_t Parts = 64;
        const ValueOps* stack[Parts];
        const ValueOps* seen[Parts];
        size_t n = 0;
        size_t met = 0;
        stack[n++] = top;
        while (n) {
            const ValueOps* o = stack[--n];
            bool again = false;
            for (size_t i = 0; i < met && !again; ++i) {
                again = seen[i] == o;
            }
            if (again) {
                continue;   // asked already: a type that holds itself ends here
            }
            if (met == Parts) {
                return true;   // past the budget: as if it ran
            }
            seen[met++] = o;
            if (o->read_calls_program) {
                return true;
            }
            const MapperTable* view = views.empty() ? nullptr : views.find(o);
            if (view && o->kind != ValueKind::record) {
                return true;   // a view's value form or representations
            }
            auto push = [&](const ValueOps* part) {
                if (n == Parts) {
                    return false;
                }
                stack[n++] = part;
                return true;
            };
            switch (o->kind) {
                case ValueKind::boolean:
                case ValueKind::signed_integer:
                case ValueKind::unsigned_integer:
                case ValueKind::floating:
                case ValueKind::string:
                case ValueKind::enumeration:
                case ValueKind::json:
                    continue;
                case ValueKind::optional:
                case ValueKind::pointer:
                case ValueKind::sequence:
                case ValueKind::fixed:
                case ValueKind::set:
                case ValueKind::map:   // its key answered by read_calls_program
                    if (!push(o->inner())) {
                        return true;
                    }
                    continue;
                case ValueKind::record: {
                    if (o->per_object) {
                        return true;   // its describe, object by object
                    }
                    const MapperTable* t = view ? view : (o->default_view ? o->default_view(nullptr, nullptr) : nullptr);
                    if (!t || t->value_form || t->representations) {
                        return true;   // the value form's getter, a scalar's representations
                    }
                    // a getter or a view of its own: the program's code; a
                    // setter and a set's or a map's order, hash and equality
                    // run nothing when a value is written (MapperTable::plain
                    // counts them), each entry's type asked by its parts
                    for (const MapperEntry& e : *t) {
                        if (e.flags & NoGet) {
                            continue;
                        }
                        if ((e.flags & (GetsThrough | Viewed)) || !push(e.ops)) {
                            return true;
                        }
                    }
                    continue;
                }
                default:
                    return true;   // a text, a custom JSON, a variant, a tuple
            }
        }
        return false;
    }
}
