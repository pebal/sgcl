//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/os.h>   // SGCL_INLINE_HOT, SGCL_NOINLINE
#include <sgcl/core/detail/value_ops.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/encoding/detail/held_store.h>

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

// A map's entries walked in the map's own order where the walk's callback
// may run the program's code (DESIGN 1558): a value's getter, value form or
// to_json, a key's to_text. Core's own iteration keeps its place in the
// map across the callback, so code that erased the entry it stood on, or
// made the map grow, left it going on from a node that was gone. A map of
// the library's node containers (core's ElementHold::node: the hashed, the
// sorted and the ordered maps and their multi forms, and a class of the
// program's derived from one) gives each entry with the word of its node
// in one iteration that runs nothing of the program's
// (ValueOps::for_each_held_entry); the walk keeps every entry's word, its
// key's and its value's places, and before it hands an entry out asks
// whether the node is still linked (held_in), where the map lies then: an
// entry the program's code erased meanwhile is passed over, its key and
// value never read; one it added is not given. A map that moved with its
// nodes (its move constructor) keeps them and is followed; one the
// program's code moved by a copy (a vector it lies in grown, whose
// elements copy), its old nodes destroyed with the old map, is gone, an
// entry open or not (the walk's std::logic_error, DESIGN 1514): the walk
// cannot tell which entries of the copy it gave, since the code may have
// added or erased entries before it moved the map. The words keep the
// nodes' memory, never the entries' lives: a value is read only while its
// node answers linked, which a walk asks again after the program's code
// ran inside it (json's and cbor's KeptWay::HeldEntry, avro's entry step,
// protobuf's held anchor, Anchors::Held: its values' frames run inside the
// walk by calls), and once more after the entry was written: the open
// entry its own value's code erased is gone (package 1576). The elements of
// a set or a list of the library's node containers are walked the same way
// (walk_held_elements, their key null). A key's text is a copy the
// walk makes while the node answers linked (HeldKey), never a view into
// the node: the program's code may destroy or replace the key (erase the
// entry, re-key its node through a node handle). What is held: a word and two
// places an entry, on top of the writer's HeldStore (a library vector the
// writer, a local of its call, owns: one managed block for every map of the
// call, grown by doubling, reserved up to the count where the count is the
// library's), cut back when the walk ends; the walk's own state (where
// the map lies, the entry open) in two entries of the same block below its
// entries (HeldWalk), so that a level of maps inside one another keeps the
// store and an index in its frame on the thread's stack, not its entries
// nor its state (the writers' depth on a small stack, DESIGN 1502; package
// 1576). A map of std's or the program's
// own (ElementHold::calls), a flat map and a key that is a custom JSON
// type have no form core holds them by; they keep their own iteration, as
// each format's page says
namespace sgcl::inline v1::detail {
    // Whether core holds a map's entries for a walk in its own order: a
    // node container of the library's, a key whose text core's table gives
    // (a string, an integer, a boolean, a text type)
    SGCL_INLINE_HOT bool walked_held(const ValueOps* ops) noexcept {
        if (ops->element_hold != ElementHold::node) {
            return false;
        }
        switch (ops->key()->kind) {
            case ValueKind::boolean:
            case ValueKind::signed_integer:
            case ValueKind::unsigned_integer:
            case ValueKind::string:
            case ValueKind::text:
                return true;
            default:
                return false;   // a custom JSON key: its to_text is not in the table
        }
    }

    // What became of an entry where the map lies now
    enum class HeldFound : uint8_t {
        in,       // linked: given
        erased,   // erased meanwhile: passed over
        again,    // the map moved with its nodes, entries before the next linked one erased: the walk goes on from it
        gone      // the map moved by a copy: the walk throws
    };

    // Whether core holds a set's, a list's or another sequence's elements
    // for a writer's walk in its own order (package 1576): a node container
    // of the library's (a list, a forward_list, the sorted, hashed and
    // ordered sets and their multi forms, a class of the program's derived
    // from one) that is no concurrent one, whose own iteration holds the node
    // it stands on against another thread's erase
    SGCL_INLINE_HOT bool elements_held(const ValueOps* ops) noexcept {
        return ops->element_hold == ElementHold::node && !ops->concurrent && ops->for_each_held && ops->held_in && ops->kind != ValueKind::map;
    }

    // A held walk's place in the store (package 1576): its entries from
    // base, its own state in the two entries below them, their owners null
    // (where the container lies now and where it lay when its nodes were
    // gathered or last found again; its operations and the entry open), its
    // count the entries above them, since a walk nested in an entry cuts its
    // own back. Read by index after the program's code, which may grow the
    // block: the walk's frame keeps the store and base across that code, not
    // the walk's state (the writers' depth on a small stack, DESIGN 1502)
    class HeldWalk {
    public:
        SGCL_INLINE_HOT HeldWalk(HeldStore& store, size_t base) noexcept
        : _store(store)
        , _base(base) {}

        SGCL_INLINE_HOT const void* p() const noexcept {
            return _head(0).key;
        }

        SGCL_INLINE_HOT void set_p(const void* p) noexcept {
            _head(0).key = p;
        }

        SGCL_INLINE_HOT const void* lay() const noexcept {
            return _head(0).value;
        }

        SGCL_INLINE_HOT void set_lay(const void* p) noexcept {
            _head(0).value = p;
        }

        SGCL_INLINE_HOT const ValueOps* ops() const noexcept {
            return static_cast<const ValueOps*>(_head(1).key);
        }

        SGCL_INLINE_HOT size_t i() const noexcept {
            return size_t(reinterpret_cast<uintptr_t>(_head(1).value));
        }

        SGCL_INLINE_HOT void set_i(size_t i) noexcept {
            _head(1).value = reinterpret_cast<const void*>(uintptr_t(i));
        }

        SGCL_INLINE_HOT size_t n() const noexcept {
            return _store.entries.size() - _base;
        }

        // entry k (by index: a walk nested in an entry appends above and
        // may move the block)
        SGCL_INLINE_HOT const HeldEntry& entry(size_t k) const noexcept {
            return _store.entries[_base + k];
        }

        // The node of entry k: what a walk's way asks held_in by
        SGCL_INLINE_HOT const void* node(size_t k) const noexcept {
            return entry(k).owner.get();
        }

        SGCL_INLINE_HOT HeldStore& store() const noexcept {
            return _store;
        }

        SGCL_INLINE_HOT size_t base() const noexcept {
            return _base;
        }

    private:
        SGCL_INLINE_HOT HeldEntry& _head(size_t k) const noexcept {
            return _store.entries[_base - 2 + k];
        }

        HeldStore& _store;
        size_t _base;
    };

    // The start of a held walk: its two entries of state pushed on the
    // store, the container's entries (or elements, their key null) gathered
    // above them in the container's own order. Out of line, so that the
    // gathering's state lies in no walk's frame; base answered
    SGCL_NOINLINE inline size_t held_begin(HeldStore& store, const void* map, const ValueOps* ops, bool elements) {
        vector<HeldEntry>& es = store.entries;
        const size_t head = es.size();
        if (ops->own_iteration) {
            // the library's count (a class of the program's derived from a
            // map counts by its size(), the program's code: never asked
            // here, its block grown by doubling)
            const size_t n = ops->count(map);
            if (head + 2 + n > es.capacity()) {
                es.reserve(std::max(head + 2 + n, es.capacity() * 2));
            }
        }
        const tracked_ptr<const void> none;
        es.emplace_back(none, map, map);
        es.emplace_back(none, ops, nullptr);
        try {
            if (elements) {
                (void)ops->for_each_held(map, &es, [](void* c, const void* e, const tracked_ptr<const void>& owner) {
                    static_cast<vector<HeldEntry>*>(c)->emplace_back(owner, nullptr, e);
                    return true;
                });
            } else {
                (void)ops->for_each_held_entry(map, &es, [](void* c, const void* k, const void* v, const tracked_ptr<const void>& owner) {
                    static_cast<vector<HeldEntry>*>(c)->emplace_back(owner, k, v);
                    return true;
                });
            }
        } catch (...) {
            while (es.size() > head) {
                es.pop_back();
            }
            throw;
        }
        return head + 2;
    }

    // The end of the walk from base: its entries and its state cut back
    SGCL_NOINLINE inline void held_end(HeldStore& store, size_t base) noexcept {
        while (store.entries.size() > base - 2) {
            store.entries.pop_back();
        }
    }

    // A held walk ended on every way out, an exception's included
    class HeldScope {
    public:
        SGCL_INLINE_HOT HeldScope(HeldStore& store, const void* map, const ValueOps* ops, bool elements)
        : _w(store, held_begin(store, map, ops, elements)) {}

        SGCL_INLINE_HOT ~HeldScope() {
            held_end(_w.store(), _w.base());
        }

        HeldScope(const HeldScope&) = delete;
        HeldScope& operator=(const HeldScope&) = delete;

        SGCL_INLINE_HOT HeldWalk& walk() noexcept {
            return _w;
        }

    private:
        HeldWalk _w;
    };

    // The container lies elsewhere and the open entry is not linked there.
    // A node of the entries ahead still linked: the container moved with
    // its nodes, the entries before that one erased (the walk goes on from
    // it: each entry asked once over the walk). None: moved by a copy (or
    // every entry ahead erased as well): gone, since which entries of the
    // copy were given the walk cannot tell (DESIGN 1514, 1558)
    SGCL_NOINLINE inline HeldFound held_moved(HeldWalk w) noexcept {
        const ValueOps* ops = w.ops();
        const void* p = w.p();
        for (size_t j = w.i() + 1, n = w.n(); j < n; ++j) {
            if (ops->held_in(p, w.node(j))) {
                w.set_lay(p);
                w.set_i(j);
                return HeldFound::again;
            }
        }
        return HeldFound::gone;
    }

    // The open entry where the container lies now. Not linked where it lay
    // when gathered: erased. Not linked where it moved to: held_moved
    // decides, and may set the entry to look at next
    SGCL_INLINE_HOT HeldFound held_find(HeldWalk& w) noexcept {
        if (w.ops()->held_in(w.p(), w.node(w.i()))) [[likely]] {
            return HeldFound::in;
        }
        if (w.p() == w.lay()) [[likely]] {
            return HeldFound::erased;
        }
        return held_moved(w);
    }

    // The steps of a set's or a list's walk (walk_held_elements), out of
    // line, so that the walk's loop keeps the store and base across the
    // program's code and none of the steps' registers. The next element the
    // walk gives (e) and where the container lies now (at), one erased
    // meanwhile passed over; e null at the end, or where the container is
    // gone (held_gone says which). Answered in registers, so that the walk's
    // frame keeps no slot for it
    struct HeldNext {
        const HeldEntry* e;
        const void* at;
    };

    SGCL_INLINE_HOT HeldNext held_next_in(HeldWalk& w) noexcept {
        while (w.i() < w.n()) {
            const HeldFound f = held_find(w);
            if (f == HeldFound::in) [[likely]] {
                return HeldNext{&w.entry(w.i()), w.p()};
            }
            if (f == HeldFound::gone) {
                w.set_i(SIZE_MAX);
                return HeldNext{nullptr, nullptr};
            }
            w.set_i(w.i() + (f == HeldFound::erased));   // again: the element to look at is set
        }
        return HeldNext{nullptr, nullptr};
    }

    // The first element
    SGCL_NOINLINE inline HeldNext held_first(HeldStore& store, size_t base) noexcept {
        HeldWalk w(store, base);
        return held_next_in(w);
    }

    // After the element given was written, the next: where its writing may
    // have run the program's code (check), the container where it lies now
    // (q) and the element asked whether it is still linked there; not
    // linked, gone (its own code erased it, or the container moved by a
    // copy: held_gone true); else the walk goes on past it
    SGCL_NOINLINE inline HeldNext held_after(HeldStore& store, size_t base, const void* q, bool check) noexcept {
        HeldWalk w(store, base);
        if (check) {
            w.set_p(q);
            if (!w.ops()->held_in(q, w.node(w.i()))) [[unlikely]] {
                w.set_i(SIZE_MAX);
                return HeldNext{nullptr, nullptr};
            }
        }
        w.set_i(w.i() + 1);
        return held_next_in(w);
    }

    SGCL_NOINLINE inline bool held_gone(HeldStore& store, size_t base) noexcept {
        return HeldWalk(store, base).i() == SIZE_MAX;
    }

    // Where the walk found the element it gave, read again after fn
    SGCL_NOINLINE inline const void* held_at(HeldStore& store, size_t base) noexcept {
        return HeldWalk(store, base).p();
    }

    // The text of a held entry's key, as core's iteration gives it
    // (key_text), always a copy of the walk's, valid until the next entry:
    // a string's characters copied while its node answers linked (the
    // program's code may erase the entry or re-key its node, freeing the
    // characters), an integer's digits, a boolean's word; a text type's
    // to_text, the program's code, after which the walk finds the map again
    // and asks whether the entry is still there
    class HeldKey {
    public:
        SGCL_INLINE_HOT std::string_view text(const ValueOps* k, const void* key) {
            switch (k->kind) {
                case ValueKind::string:
                    _chars.assign(reinterpret_cast<const char*>(k->byte_data(key)), k->count(key));   // a string key (sgcl::string, std::string): no code of the program (DESIGN 1564)
                    return std::string_view(_chars);
                case ValueKind::boolean:
                    return k->get_bool(key) ? std::string_view("true") : std::string_view("false");
                case ValueKind::signed_integer: {
                    auto r = std::to_chars(_digits, _digits + sizeof _digits, k->get_int(key));
                    return std::string_view(_digits, size_t(r.ptr - _digits));
                }
                case ValueKind::unsigned_integer: {
                    auto r = std::to_chars(_digits, _digits + sizeof _digits, k->get_uint(key));
                    return std::string_view(_digits, size_t(r.ptr - _digits));
                }
                default:
                    _text = k->get_text(key);   // a text type's to_text (walked_held lets no other kind in)
                    return _text.as_string_view();
            }
        }

    private:
        char _digits[24];
        std::string _chars;   // plain: one call's working memory (RULES 3.6 d), its room kept from entry to entry
        string _text;
    };

    // Whether a key's text is the program's code (a text type's to_text)
    SGCL_INLINE_HOT bool held_key_runs_code(const ValueOps* k) noexcept {
        return k->kind == ValueKind::text;
    }

    // Every entry of a held map in its order, the one walk of every format,
    // its entries on top of the writer's store (store). again(p) gives where the map lies now, after the program's code may
    // have run (it throws where the map is gone): called after a key's text
    // of the program's and after each entry whose value's writing may run
    // the program's code (value_code), or after every entry where the
    // format's own test of its counter is cheaper than a flag (value_code
    // true). code, where not null, is raised before
    // a key's to_text, so that a place the format keeps is found again.
    // gone() throws the walk's std::logic_error for a map moved by a copy,
    // and for the open entry its own value's code erased: after fn, where
    // the value's code may have run, the map is found again and the
    // entry's node asked once more (DESIGN 1514, as the graph tools' test
    // after a getter since DESIGN 1568; package 1576): not linked where the
    // map lies, erased or the map moved by a copy, its last entry's code
    // included, gone; one answer for both, which the walk need not tell
    // apart (a map moved with its nodes, the open entry and every entry after
    // it erased, looks like a copy from the entries ahead).
    // fn(key, value, node, map) writes the entry, the key's text a
    // copy valid until fn returns (HeldKey: never a view into the node,
    // whose key the program's code may destroy or replace); false from fn
    // ends the walk, which answers false
    template<class Again, class Gone, class Fn>
    bool walk_held(HeldStore& store, const void* p, const ValueOps* ops, bool value_code, uint64_t* code, Again&& again, Gone&& gone, Fn&& fn) {
        const bool key_code = held_key_runs_code(ops->key());
        HeldScope scope(store, p, ops, false);
        HeldWalk& w = scope.walk();
        HeldKey text;
        while (w.i() < w.n()) {
            HeldFound f = held_find(w);
            if (f != HeldFound::in) [[unlikely]] {
                if (f == HeldFound::gone) {
                    gone();
                }
                w.set_i(w.i() + (f == HeldFound::erased));   // again: the entry to look at is set
                continue;
            }
            if (key_code && code) [[unlikely]] {
                ++*code;
            }
            const std::string_view k = text.text(w.ops()->key(), w.entry(w.i()).key);
            if (key_code) [[unlikely]] {
                w.set_p(again(w.p()));
                f = held_find(w);
                if (f != HeldFound::in) {
                    if (f == HeldFound::gone) {
                        gone();
                    }
                    w.set_i(w.i() + (f == HeldFound::erased));   // erased by its key's text: passed over
                    continue;
                }
            }
            const size_t i = w.i();
            if (!fn(k, w.entry(i).value, w.node(i), w.p())) {
                return false;
            }
            if (value_code) {
                w.set_p(again(w.p()));
                if (!w.ops()->held_in(w.p(), w.node(w.i()))) [[unlikely]] {
                    gone();   // the open entry erased by its own value's code, or the map moved by a copy
                }
            }
            w.set_i(w.i() + 1);
        }
        return true;
    }

    // Every element of a held set or list in its own order (elements_held;
    // package 1576), the walk walk_held is for a map's entries: the
    // elements' nodes held on top of the writer's store, each asked before
    // its element is given (one the program's code erased meanwhile passed
    // over, one it added not given) and, where the element's writing may run
    // the program's code (value_code), again after fn: the container found
    // again by again(p) (gone: it throws; moved with its nodes: where it
    // lies now) and the node asked whether it is still linked: not linked,
    // the open element erased by its own code or the container moved by a
    // copy, its last element's included, gone() (DESIGN 1514, the graph
    // tools' test after a getter since DESIGN 1568). One answer for the six
    // writers: a copy's elements are never taken for the ones gathered, by
    // their position neither, since the code may have erased or added
    // elements before it moved the container. fn(element, node, container)
    // writes the element; false ends the walk, which answers false. The
    // words keep the nodes' memory, never the elements' lives
    template<class Again, class Gone, class Fn>
    bool walk_held_elements(HeldStore& store, const void* p, const ValueOps* ops, bool value_code, Again&& again, Gone&& gone, Fn&& fn) {
        HeldScope scope(store, p, ops, true);
        const size_t base = scope.walk().base();
        for (HeldNext next = held_first(store, base);;) {
            if (!next.e) [[unlikely]] {
                if (held_gone(store, base)) {
                    gone();   // moved by a copy, or the open element erased by its own code
                }
                return true;
            }
            if (!fn(next.e->value, next.e->owner.get(), next.at)) {
                return false;
            }
            // where the walk found it, read again (no register kept across
            // fn), and found again where the program's code may have run
            next = held_after(store, base, value_code ? again(held_at(store, base)) : nullptr, value_code);
        }
    }

    // walk_held_elements with its state in the walk's frame and its steps
    // inline, the element's writing always the program's code (value_code
    // true): protobuf::encode's (DESIGN 1576 round 2), whose stack a level
    // the out-of-line steps need not buy (a chain of 128 messages through
    // held lists with a getter is written on a thread of 128 KB either way),
    // its time they would. The same answers: an element erased meanwhile
    // passed over, one added not given, the container moved with its nodes
    // found again (held_moved), moved by a copy or the open element erased
    // by its own code gone() (DESIGN 1514)
    template<class Again, class Gone, class Fn>
    bool walk_held_elements_inline(HeldStore& store, const void* p, const ValueOps* ops, Again&& again, Gone&& gone, Fn&& fn) {
        HeldScope scope(store, p, ops, true);
        const vector<HeldEntry>& es = store.entries;   // by index: a walk nested in an element appends above and may move the block
        const size_t base = scope.walk().base();
        const size_t n = es.size() - base;
        const void* lay = p;   // where the container lay when its nodes were gathered or last found again
        for (size_t i = 0; i < n;) {
            if (!ops->held_in(p, es[base + i].owner.get())) [[unlikely]] {
                if (p == lay) {
                    ++i;   // erased meanwhile: passed over
                    continue;
                }
                HeldWalk& w = scope.walk();   // the rare way through the walk's state in the store
                w.set_p(p);
                w.set_lay(lay);
                w.set_i(i);
                if (held_moved(w) == HeldFound::gone) {
                    gone();
                }
                i = w.i();   // moved with its nodes: the walk goes on from the next one linked
                lay = p;
                continue;
            }
            const HeldEntry& e = es[base + i];
            if (!fn(e.value, e.owner.get(), p)) {
                return false;
            }
            p = again(p);
            if (!ops->held_in(p, es[base + i].owner.get())) [[unlikely]] {
                gone();   // the open element erased by its own code, or the container moved by a copy
            }
            ++i;
        }
        return true;
    }
}
