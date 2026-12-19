//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The generator of walks of the graph tools (package 1504, round 5): a value
// of a random shape, a leaf's own code that changes, at a random moment of a
// walk, one random holder of that leaf (of its own value or of the other
// value's leaf at the same place), and the property the tools keep: they throw
// std::logic_error, or answer, and never read a destroyed object.
//
// The shape is data the seed draws, walked through a closed set of types made
// once: one record, rec, nested in itself by value through its vector, its
// deque and its map, and through two chains of wrappers that end in a small
// record of its own (cell) whose vector holds rec again: rec's optional of a
// record holding a variant of a leaf or a record holding a fixed array of one
// record holding a tuple of an optional leaf and a cell; rec's variant of an
// integer or a record holding an optional of a record holding a variant of a
// leaf or a cell. Every rec has a vector of leaves of a type's own to_json, an
// optional leaf of a type's own to_text under a length constraint (validate
// reads it), a vector of plain integers, a sorted map whose keys are of a
// type's own text and JSON (the kind of a type's own JSON: core still calls
// the key's to_text, the program's code), three pointers to rec objects
// (before the leaves, between them and the records, after everything), whose
// objects nest again, and a pointer to an object of no record right after the
// leaves; a cell has leaves, a text leaf and its vector of rec.
// A spine of a random length (20 to 64 records), carried at each level by a
// random one of the five ways down, puts the leaves past every bound of the
// check (Guarded + Newest + the extension: more than 36 open values, 72 in the
// walks of two values); siblings before and after the spine give the walk work
// after the leaf; an object's subtree runs the program's code or none (a
// record's describe is the program's code too); a record's leaves may be
// followed by an object of no record (vectors of integers, made past the
// budget), inside which the walk opens and closes values and runs no code; in
// half the cases the leaves are sparse (one place in sixteen, one in four at a
// spine's end) and half of those cases fire at the walk's last call, so that
// the walk enters such an object right after the leaf that acts.
//
// The case: a tool (deep_hash, debug_string, validate, deep_equal and
// diff_fields in both orders), the getter off or on (rec's id through a
// mapper_view's getter: the program's code at every record, and so is the
// destructor of the value it returns, of a type's own JSON), the walk counted
// once unchanged, then walked again with the k-th call of the program's code
// (a leaf's to_json or to_text, a key's to_text, a getter's value's destructor;
// k at random) changing one holder of that leaf, key or record (of its own
// value or of the other value's at the same place; half the time one of the six
// nearest it): a vector or a deque grown in place or past its
// buffer, shrunk after the open element, from it or before it, emptied; an
// optional reset; a variant switched; a map's other entry erased. Which change
// may be made and what the tool must do is decided from the pages' words
// (docs/sgcl/encoding), never from the implementation: the open values of a
// walk (an element of a vector, a deque or a fixed array, an optional's value,
// a variant's alternative, both values' in the walks of two) and which of them
// a test reads after the program's code ran (the 16 from the nearest object a
// pointer led to, the 4 newest and, past them, down to the nearest two
// elements, at most 16 more). The classes, each counted:
//   strict           an open value the walk reads again: it throws the tool's
//                    std::logic_error and no destroyed object is read. A value
//                    the test does not read after the code (between the
//                    ranges) gets only a change in place (shrunk after the
//                    open element, grown inside its buffer: nothing below it
//                    moves), which the walk sees when it closes back to it
//   after_last_read  the walks of one value: the leaf's own holder, changed
//                    after the leaf's one read; the walk reads the container
//                    as it now stands (the pages: "an element erased or added
//                    while no element of its container is open"): no destroyed
//                    read
//   finished         deep_equal (and diff_fields inside a value it compares
//                    whole, by a nested deep_equal): a holder outside the
//                    object the leaf lies in, which it compares after the
//                    value that holds the pointer, from a list: the value is
//                    no longer walked; no destroyed read. diff_fields walks
//                    any other object where its pointer stands, the values
//                    below open under a barrier: a holder there is strict
//                    by the test made when the walk closes back to it
//   map_entry        a map's other entry erased inside a walk that iterates
//                    the map by calls (deep_hash; deep_equal's first value): no
//                    destroyed read
//   map_in_order     a map walked in its keys' order, or the second value's of
//                    deep_equal, by places kept past core's iteration: the
//                    stated limit, counted and not made (an erased entry is
//                    read from its kept place)
//   skipped          no change the pages decide could be made at any holder
//   not_fired        the tool runs no leaf's code (validate with the getter,
//                    whose view keeps no constraint; a value without leaves)
//
// A program's own sequence type (begin(), size() and its iterator the
// program's code) is not generated: the graph tools reach a container through
// core's operations, which do not tell a program's container from the
// library's (the report of round 5).
//
// What it instantiates: the eleven types (rec, cell, the five wrappers'
// records, the two leaves, the key, the getter's value), their seventeen
// containers and wrappers (the object of no record's two vectors among them), each tool once for rec with and without a view, and
// twelve holders' operations; the builder and the tracer are plain recursive
// functions over the shape
#pragma once

#include <sgcl/core/deque.h>
#include <sgcl/core/map.h>
#include <sgcl/core/mapper.h>
#include <sgcl/core/sorted_map.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/variant.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/encoding.h>

#include <array>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <stdexcept>
#include <string>
#include <tuple>
#include <vector>

namespace graph_generated {
    using namespace sgcl;

    // A frame of its own for the walks: the words they leave behind lie on
    // its dead stack, not in the caller's (tests/types.h's off_frame, which
    // a fuzz harness does not include)
    template<class F>
    SGCL_NOINLINE void walk_frame(F&& f) {
        f();
    }

    constexpr uint64_t Alive = 0xA11CEA11CEull;
    constexpr uint64_t Dead = 0xDEADull;

    // The bounds of the check as the pages state them (DESIGN 1504)
    constexpr size_t Guarded = 16;
    constexpr size_t Newest = 4;
    constexpr size_t Extension = 16;

    // A random source: splitmix64 from a seed, or the bytes of a fuzz input
    // (zeros past its end)
    struct source {
        const uint8_t* bytes = nullptr;
        size_t size = 0;
        size_t at = 0;
        uint64_t state = 0;

        static source seeded(uint64_t seed) {
            source s;
            s.state = seed * 0x9E3779B97F4A7C15ull + 0x632BE59BD9B4E019ull;
            return s;
        }

        static source of(const uint8_t* b, size_t n) {
            source s;
            s.bytes = b;
            s.size = n;
            return s;
        }

        uint64_t next64() {
            if (bytes) {
                uint64_t v = 0;
                for (int i = 0; i < 8; ++i) {
                    v = (v << 8) | (at < size ? bytes[at++] : 0);
                }
                return v;
            }
            state += 0x9E3779B97F4A7C15ull;
            uint64_t z = state;
            z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
            z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
            return z ^ (z >> 31);
        }

        // in [0, n)
        uint32_t below(uint32_t n) {
            if (n <= 1) {
                return 0;
            }
            if (bytes) {
                uint32_t v = at < size ? bytes[at++] : 0;
                if (n > 256) {
                    for (int i = 0; i < 3; ++i) {
                        v = (v << 8) | (at < size ? bytes[at++] : 0);
                    }
                }
                return v % n;
            }
            return uint32_t(next64() % n);
        }

        // true with probability p / 16
        bool chance(uint32_t p) {
            return below(16) < p;
        }
    };

    // A call of the program's code that may act: a leaf's own text or JSON
    // or a map key's own text (a leaf's id), the destructor of a getter's
    // value (a record's id)
    inline void fire(int side, int64_t id, bool record = false);

    // What a walk owes the case: the counted calls of the leaves' code, the
    // reads of a destroyed object
    struct counters {
        bool armed = false;
        bool fired = false;
        uint32_t calls = 0;
        uint32_t fire_at = 0;
        int dead = 0;
    };
    inline counters cs;

    // The case's thread inside a walk: a getter's value that dies elsewhere
    // (a copy the walk keeps, swept on the collector's thread) acts on nothing
    inline thread_local bool walking = false;

    // A leaf of a type's own to_json
    struct jleaf {
        int64_t id = 0;
        int side = 0;   // not in its JSON: the value it lies in
        uint64_t magic = Alive;

        jleaf() = default;
        jleaf(int64_t i, int s) : id(i), side(s) {}
        jleaf(const jleaf&) = default;
        jleaf(jleaf&&) = default;
        jleaf& operator=(const jleaf&) = default;
        jleaf& operator=(jleaf&&) = default;
        ~jleaf() {
            *static_cast<volatile uint64_t*>(&magic) = Dead;
        }

        encoding::json to_json() const {
            if (magic != Alive) {
                ++cs.dead;
                return encoding::json(int64_t(-1));
            }
            const int64_t own = id;   // read first: the code below may destroy this object (DESIGN 1667)
            fire(side, id);
            return encoding::json(own);
        }

        static optional<jleaf> from_json(const encoding::json& j) {
            return jleaf(j.as_int(0), 0);
        }

        friend bool operator==(const jleaf& a, const jleaf& b) noexcept {
            return a.id == b.id;
        }
    };

    // A leaf of a type's own to_text
    struct tleaf {
        int64_t id = 0;
        int side = 0;
        uint64_t magic = Alive;

        tleaf() = default;
        tleaf(int64_t i, int s) : id(i), side(s) {}
        tleaf(const tleaf&) = default;
        tleaf(tleaf&&) = default;
        tleaf& operator=(const tleaf&) = default;
        tleaf& operator=(tleaf&&) = default;
        ~tleaf() {
            *static_cast<volatile uint64_t*>(&magic) = Dead;
        }

        sgcl::string to_text() const {
            if (magic != Alive) {
                ++cs.dead;
                return sgcl::string("dead");
            }
            const int64_t own = id;   // read first: the code below may destroy this object (DESIGN 1667)
            fire(side, id);
            return sgcl::string(std::to_string(own));
        }

        static optional<tleaf> from_text(const sgcl::string& s) {
            return tleaf(std::stoll(std::string(s.as_string_view())), 0);
        }

        friend bool operator==(const tleaf& a, const tleaf& b) noexcept {
            return a.id == b.id;
        }
    };

    // What the getter of a record's id gives: a type of its own JSON whose
    // destructor is the program's code (the getter's temporary dies after
    // the getter returns, before the walk reads on); the copies the walk
    // keeps die in a collection's sweep, on another thread, after the walk
    struct gid {
        int64_t id = 0;
        int side = 0;
        bool acts = false;   // the getter's own value, not a copy
        uint64_t magic = Alive;

        gid() = default;
        gid(int64_t i, int s) : id(i), side(s), acts(true) {}
        gid(const gid& o) : id(o.id), side(o.side) {}
        gid(gid&& o) noexcept : id(o.id), side(o.side) {}
        gid& operator=(const gid& o) {
            id = o.id;
            side = o.side;
            return *this;
        }
        gid& operator=(gid&& o) noexcept {
            id = o.id;
            side = o.side;
            return *this;
        }
        ~gid() {
            if (acts) {
                fire(side, id, true);
            }
            *static_cast<volatile uint64_t*>(&magic) = Dead;
        }

        encoding::json to_json() const {
            if (magic != Alive) {
                ++cs.dead;
            }
            return encoding::json(id);
        }

        static optional<gid> from_json(const encoding::json& j) {
            gid g;
            g.id = j.as_int(0);
            return g;
        }
    };

    // A map key of its own text and its own JSON: of the kind of a type's
    // own JSON, its text the program's code all the same
    struct kkey {
        int64_t id = 0;
        int side = 0;
        uint64_t magic = Alive;

        kkey() = default;
        kkey(int64_t i, int s) : id(i), side(s) {}
        kkey(const kkey&) = default;
        kkey(kkey&&) = default;
        kkey& operator=(const kkey&) = default;
        kkey& operator=(kkey&&) = default;
        ~kkey() {
            *static_cast<volatile uint64_t*>(&magic) = Dead;
        }

        sgcl::string to_text() const {
            if (magic != Alive) {
                ++cs.dead;
                return sgcl::string("dead");
            }
            const int64_t own = id;   // read first: the code below may destroy this object (DESIGN 1667)
            fire(side, id);
            return sgcl::string("k" + std::to_string(own));
        }

        static optional<kkey> from_text(const sgcl::string& s) {
            return kkey(std::stoll(std::string(s.as_string_view().substr(1))), 0);
        }

        encoding::json to_json() const {
            return encoding::json(id);
        }

        static optional<kkey> from_json(const encoding::json& j) {
            return kkey(j.as_int(0), 0);
        }

        bool operator<(const kkey& o) const noexcept {
            return id < o.id;
        }

        friend bool operator==(const kkey& a, const kkey& b) noexcept {
            return a.id == b.id;
        }
    };

    struct rec;

    // An object of no record
    using bare_t = sgcl::vector<sgcl::vector<int64_t>>;

    // The end of a chain of wrappers: leaves, a text leaf, rec again
    struct cell {
        sgcl::vector<jleaf> leaves;
        sgcl::vector<rec> seq;
        sgcl::optional<tleaf> text;

        void describe(field_list& f) {
            f.add("leaves", leaves);
            f.add("seq", seq);
            f.add("text", text).length(0, 64);
        }
    };

    // rec's first chain: optional<w1>, w1 a variant of a leaf or w2, w2 a
    // fixed array of one w3, w3 a tuple of an optional leaf and a cell
    struct w3 {
        std::tuple<sgcl::optional<jleaf>, cell> t;
        void describe(field_list& f) {
            f.add("t", t);
        }
    };
    struct w2 {
        std::array<w3, 1> a;
        void describe(field_list& f) {
            f.add("a", a);
        }
    };
    struct w1 {
        sgcl::variant<jleaf, w2> v;
        void describe(field_list& f) {
            f.add("v", v);
        }
    };

    // rec's second chain: a variant of an integer or q1, q1 an optional of
    // q2, q2 a variant of a leaf or a cell
    struct q2 {
        sgcl::variant<jleaf, cell> v;
        void describe(field_list& f) {
            f.add("v", v);
        }
    };
    struct q1 {
        sgcl::optional<q2> o;
        void describe(field_list& f) {
            f.add("o", o);
        }
    };

    struct rec {
        int64_t id = 0;
        int side = 0;             // not described: the value it lies in
        uint64_t magic = Alive;   // not described: what the getter checks
        tracked_ptr<rec> before;
        sgcl::vector<jleaf> leaves;
        tracked_ptr<bare_t> bare;
        tracked_ptr<rec> mid;
        sgcl::vector<rec> seq;
        sgcl::deque<cell> deq;
        sgcl::map<int64_t, cell> map;
        sgcl::sorted_map<kkey, cell> named;
        sgcl::optional<w1> wrap;
        sgcl::variant<int64_t, q1> alt;
        sgcl::optional<tleaf> text;
        tracked_ptr<rec> after;
        sgcl::vector<int64_t> plain;

        rec() = default;
        rec(const rec&) = default;
        rec(rec&&) = default;
        rec& operator=(const rec&) = default;
        rec& operator=(rec&&) = default;
        ~rec() {
            *static_cast<volatile uint64_t*>(&magic) = Dead;
        }

        void describe(field_list& f) {
            f.add("id", id);
            f.add("before", before);
            f.add("leaves", leaves);
            f.add("bare", bare);
            f.add("mid", mid);
            f.add("seq", seq);
            f.add("deq", deq);
            f.add("map", map);
            f.add("named", named);
            f.add("wrap", wrap);
            f.add("alt", alt);
            f.add("text", text).length(0, 64);
            f.add("after", after);
            f.add("plain", plain);
        }
    };

    // The view of the getter, the call's: it applies to every rec, below
    // every pointer too. rec's id through a getter that counts a destroyed
    // record; every other field as described (a view keeps no constraint, so
    // validate runs no leaf's code under it)
    inline mapper_view<rec> view() {
        auto id = [](const rec& g) {
            if (g.magic != Alive) {
                ++cs.dead;
            }
            return gid(g.id, g.side);
        };
        return mapper_view<rec>({
            {"id", id},
            {"before", &rec::before},
            {"leaves", &rec::leaves},
            {"bare", &rec::bare},
            {"mid", &rec::mid},
            {"seq", &rec::seq},
            {"deq", &rec::deq},
            {"map", &rec::map},
            {"named", &rec::named},
            {"wrap", &rec::wrap},
            {"alt", &rec::alt},
            {"text", &rec::text},
            {"after", &rec::after},
            {"plain", &rec::plain},
        });
    }

    // ---- the holders and the changes the leaf's code may make

    enum class hk : uint8_t { vector, deque, array, optional, variant, map };

    // A holder's own operations (its type's)
    struct holder_ops {
        size_t (*count)(void*) = nullptr;
        size_t (*spare)(void*) = nullptr;   // room in the vector's buffer
        void (*grow)(void*, size_t) = nullptr;
        void (*erase)(void*, size_t, size_t) = nullptr;
        void (*reset)(void*) = nullptr;           // an optional
        void (*other)(void*) = nullptr;           // a variant: its other alternative
        bool (*erase_other)(void*, int64_t) = nullptr;   // a map: an entry of another key
    };

    template<class C>
    struct seq_ops {
        static size_t count(void* p) {
            return static_cast<C*>(p)->size();
        }
        static size_t spare(void* p) {
            if constexpr (requires(C& c) { c.capacity(); }) {
                C& c = *static_cast<C*>(p);
                return c.capacity() - c.size();
            } else {
                return 0;
            }
        }
        static void grow(void* p, size_t n) {
            C& c = *static_cast<C*>(p);
            for (size_t i = 0; i < n; ++i) {
                c.push_back(typename C::value_type{});
            }
        }
        static void erase(void* p, size_t from, size_t to) {
            C& c = *static_cast<C*>(p);
            c.erase(c.begin() + std::ptrdiff_t(from), c.begin() + std::ptrdiff_t(to));
        }
        static constexpr holder_ops ops{&count, &spare, &grow, &erase, nullptr, nullptr, nullptr};
    };

    template<class O>
    struct opt_ops {
        static void reset(void* p) {
            static_cast<O*>(p)->reset();
        }
        static constexpr holder_ops ops{nullptr, nullptr, nullptr, nullptr, &reset, nullptr, nullptr};
    };

    template<class V>
    struct var_ops {
        static void other(void* p) {
            V& v = *static_cast<V*>(p);
            if (v.index() == 0) {
                v.template emplace<1>();
            } else {
                v.template emplace<0>();
            }
        }
        static constexpr holder_ops ops{nullptr, nullptr, nullptr, nullptr, nullptr, &other, nullptr};
    };

    struct map_ops {
        using M = sgcl::map<int64_t, cell>;
        static size_t count(void* p) {
            return static_cast<M*>(p)->size();
        }
        static bool erase_other(void* p, int64_t key) {
            M& m = *static_cast<M*>(p);
            for (const auto& e : m) {
                if (e.first != key) {
                    const int64_t k = e.first;
                    m.erase(k);
                    return true;
                }
            }
            return false;
        }
        static constexpr holder_ops ops{&count, nullptr, nullptr, nullptr, nullptr, nullptr, &erase_other};
    };

    // One holder on the path from the value to a leaf
    struct step {
        hk kind;
        void* holder;
        const holder_ops* ops;
        int64_t index;   // the element's index, the map's key, the variant's alternative
        int region;      // the objects crossed above it (0: the value itself)
        bool leaf;       // its value is the leaf itself
    };

    inline bool opener(hk k) {
        return k != hk::map;
    }

    inline bool element(hk k) {
        return k == hk::vector || k == hk::deque || k == hk::array;
    }

    // ---- the builder: the shape drawn from the source, record by record

    struct build_ctx {
        source* src = nullptr;
        int side = 0;
        int64_t next_leaf = 1;
        int64_t next_record = 1;
        int records = 0;
        int budget = 0;
        int objects = 0;   // objects nested above the record being built
        bool code = true;  // leaves allowed (an object's subtree runs no code without them)
        bool sparse = false;   // the case's leaves few: long stretches of the walk run no code
    };

    // Whether a place of a leaf gets one: none in a subtree without code, one
    // in sixteen places in a sparse case
    inline bool leafy(build_ctx& c) {
        return c.code && (!c.sparse || c.src->chance(1));
    }

    void build(rec& g, build_ctx& c, int spine);

    // An object a pointer leads to: a record, whose walk runs the program's
    // code (its describe, at least)
    inline void build_object(tracked_ptr<rec>& p, build_ctx& c) {
        if (c.objects >= 3 || c.records >= c.budget || !c.src->chance(2)) {
            return;
        }
        p = make_tracked<rec>();
        const bool code = c.code;
        ++c.objects;
        c.code = code && c.src->chance(8);
        build(*p, c, int(c.src->below(12)));
        c.code = code;
        --c.objects;
    }

    // An object of no record (vectors of integers): the walk opens and
    // closes values inside it and runs none of the program's code there.
    // Made past the budget (it is small), so that a deep record's leaves
    // are followed by one: a vector of leaves is read in one loop, nothing
    // opened nor closed, so the walk enters it right after the last leaf's
    // test
    inline void build_bare(tracked_ptr<bare_t>& p, build_ctx& c) {
        if (!c.src->chance(c.sparse ? 8 : 3)) {
            return;
        }
        p = make_tracked<bare_t>();
        for (uint32_t i = 0, n = 1 + c.src->below(2); i < n; ++i) {
            sgcl::vector<int64_t> one;
            for (uint32_t k = 0, m = c.src->below(3); k < m; ++k) {
                one.push_back(int64_t(k));
            }
            p->push_back(one);
        }
    }

    // How many elements a container gets: the spine's carrier at least one,
    // the others none at the spine's end (the shape's depth is the spine's
    // and a sibling's, never a branching that runs until the budget)
    inline uint32_t elements(build_ctx& c, bool carrier, int spine) {
        if (c.records >= c.budget || (!carrier && spine <= 0)) {
            return carrier ? 1 : 0;
        }
        const uint32_t r = c.src->below(16);
        const uint32_t n = r < 9 ? 0 : r < 13 ? 1 : r < 15 ? 2 : 3;
        return carrier ? n + 1 : n;
    }

    // A sibling's own spine: shorter than the record's, at most 2
    inline int sibling(build_ctx& c, int spine) {
        return spine > 1 ? int(c.src->below(uint32_t(spine < 3 ? spine : 3))) : 0;
    }

    // A record's leaves; a sparse case's records at a spine's end get them
    // one time in four (the deepest leaves, followed by nothing but closes)
    inline void build_leaves(sgcl::vector<jleaf>& leaves, build_ctx& c, int spine = 1) {
        if (!(c.sparse && spine == 0 && c.code ? c.src->chance(4) : leafy(c))) {
            return;
        }
        const uint32_t r = c.src->below(16);
        const uint32_t n = r < 7 ? 0 : r < 12 ? 1 : r < 15 ? 2 : 3;
        leaves.reserve(n + 2);   // room to grow in place
        for (uint32_t i = 0; i < n; ++i) {
            leaves.push_back(jleaf(c.next_leaf++, c.side));
        }
    }

    inline void build_text(sgcl::optional<tleaf>& text, build_ctx& c) {
        if (leafy(c) && c.src->chance(5)) {
            text = tleaf(c.next_leaf++, c.side);
        }
    }

    inline void build_indexed(sgcl::vector<rec>& seq, build_ctx& c, bool carrier, int spine) {
        const uint32_t n = elements(c, carrier, spine);
        seq.reserve(n + 2);   // room to grow in place
        const uint32_t at = carrier ? c.src->below(n) : n;
        for (uint32_t i = 0; i < n; ++i) {
            seq.push_back(rec{});
            build(seq.back(), c, i == at ? spine - 1 : sibling(c, spine));
        }
    }

    inline void build_cell(cell& x, build_ctx& c, bool carrier, int spine) {
        build_leaves(x.leaves, c);
        build_indexed(x.seq, c, carrier, spine);
        build_text(x.text, c);
    }

    // A deque's or a map's cells: the spine goes on through the carrier's
    inline void build_deque(sgcl::deque<cell>& deq, build_ctx& c, bool carrier, int spine) {
        const uint32_t n = elements(c, carrier, spine);
        const uint32_t at = carrier ? c.src->below(n) : n;
        for (uint32_t i = 0; i < n; ++i) {
            deq.push_back(cell{});
            build_cell(deq.back(), c, i == at, i == at ? spine : sibling(c, spine));
        }
    }

    inline void build(rec& g, build_ctx& c, int spine) {
        ++c.records;
        g.id = c.next_record++;
        g.side = c.side;
        build_object(g.before, c);
        build_leaves(g.leaves, c, spine);
        build_bare(g.bare, c);
        build_object(g.mid, c);
        // the spine's carrier: the vector (most), the deque, the map, the
        // first chain of wrappers, the second
        const uint32_t carrier = spine > 0 ? c.src->below(9) : 9;
        build_indexed(g.seq, c, carrier < 4, spine);
        build_deque(g.deq, c, carrier == 4, spine);
        {
            const uint32_t n = elements(c, carrier == 5, spine);
            const uint32_t at = carrier == 5 ? c.src->below(n) : n;
            for (uint32_t i = 0; i < n; ++i) {
                auto it = g.map.try_emplace(int64_t(i) * 7 + 3).first;
                build_cell(it->second, c, i == at, i == at ? spine : sibling(c, spine));
            }
        }
        // the named map: keys of their own text and JSON whose text is the
        // program's code; its cells are siblings of the spine
        if (leafy(c) && c.records < c.budget && c.src->chance(6)) {
            for (uint32_t i = 0, n = 1 + c.src->below(2); i < n; ++i) {
                auto it = g.named.try_emplace(kkey(c.next_leaf++, c.side)).first;
                build_cell(it->second, c, false, sibling(c, spine));
            }
        }
        // the first chain: optional, variant of a leaf or w2, array, tuple
        const bool first = carrier == 6 || carrier == 7;
        if (first || (c.records < c.budget && c.src->chance(4))) {
            g.wrap.emplace();
            if (first || !leafy(c) || c.src->chance(8)) {
                w2& x = g.wrap->v.emplace<1>();
                w3& y = x.a[0];
                if (leafy(c) && c.src->chance(6)) {
                    std::get<0>(y.t) = jleaf(c.next_leaf++, c.side);
                }
                build_cell(std::get<1>(y.t), c, first, spine);
            } else {
                g.wrap->v = jleaf(c.next_leaf++, c.side);
            }
        }
        // the second chain: variant of an integer or q1, optional, variant
        // of a leaf or a cell
        const bool second = carrier == 8;
        if (second || (c.records < c.budget && c.src->chance(4))) {
            q1& x = g.alt.emplace<1>();
            if (second || c.src->chance(10)) {
                x.o.emplace();
                if (second || !leafy(c) || c.src->chance(8)) {
                    build_cell(x.o->v.emplace<1>(), c, second, spine);
                } else {
                    x.o->v = jleaf(c.next_leaf++, c.side);
                }
            }
        }
        build_text(g.text, c);
        build_object(g.after, c);
        for (uint32_t i = 0, n = c.src->below(3); i < n; ++i) {
            g.plain.push_back(int64_t(i));
        }
    }

    // ---- the paths: each leaf's holders, found after the value is built

    // The holders above a leaf (its last step its own holder) or a record
    // (whose region is its own: an object's root has no step in it)
    struct path {
        std::vector<step> chain;
        int region = 0;
        bool then_object = false;   // a record's leaf whose next field leads to an object of no record (the trace says so)
    };

    using paths_t = std::vector<path>;   // by the leaf's or the record's id

    struct trace_ctx {
        paths_t* paths;
        paths_t* records;
        std::vector<step> chain;
    };

    inline void put(paths_t& paths, int64_t id, const std::vector<step>& chain, int region) {
        if (id <= 0) {
            return;
        }
        if (size_t(id) >= paths.size()) {
            paths.resize(size_t(id) + 1);
        }
        paths[size_t(id)] = path{chain, region};
    }

    inline void leaf_at(trace_ctx& t, int64_t id) {
        put(*t.paths, id, t.chain, t.chain.empty() ? 0 : t.chain.back().region);
    }

    void trace(rec& g, trace_ctx& t, int region);

    inline void trace_object(tracked_ptr<rec>& p, trace_ctx& t, int region) {
        if (p) {
            trace(*p, t, region + 1);
        }
    }

    inline void trace_leaves(sgcl::vector<jleaf>& leaves, trace_ctx& t, int region) {
        for (size_t i = 0; i < leaves.size(); ++i) {
            t.chain.push_back(step{hk::vector, &leaves, &seq_ops<sgcl::vector<jleaf>>::ops, int64_t(i), region, true});
            leaf_at(t, leaves[i].id);
            t.chain.pop_back();
        }
    }

    inline void trace_text(sgcl::optional<tleaf>& text, trace_ctx& t, int region) {
        if (text) {
            t.chain.push_back(step{hk::optional, &text, &opt_ops<sgcl::optional<tleaf>>::ops, 0, region, true});
            leaf_at(t, text->id);
            t.chain.pop_back();
        }
    }

    inline void trace_cell(cell& x, trace_ctx& t, int region) {
        trace_leaves(x.leaves, t, region);
        for (size_t i = 0; i < x.seq.size(); ++i) {
            t.chain.push_back(step{hk::vector, &x.seq, &seq_ops<sgcl::vector<rec>>::ops, int64_t(i), region, false});
            trace(x.seq[i], t, region);
            t.chain.pop_back();
        }
        trace_text(x.text, t, region);
    }

    inline void trace(rec& g, trace_ctx& t, int region) {
        put(*t.records, g.id, t.chain, region);
        trace_object(g.before, t, region);
        trace_leaves(g.leaves, t, region);
        if (g.bare) {
            for (const jleaf& l : g.leaves) {
                (*t.paths)[size_t(l.id)].then_object = true;
            }
        }
        trace_object(g.mid, t, region);
        for (size_t i = 0; i < g.seq.size(); ++i) {
            t.chain.push_back(step{hk::vector, &g.seq, &seq_ops<sgcl::vector<rec>>::ops, int64_t(i), region, false});
            trace(g.seq[i], t, region);
            t.chain.pop_back();
        }
        for (size_t i = 0; i < g.deq.size(); ++i) {
            t.chain.push_back(step{hk::deque, &g.deq, &seq_ops<sgcl::deque<cell>>::ops, int64_t(i), region, false});
            trace_cell(g.deq[i], t, region);
            t.chain.pop_back();
        }
        for (auto& e : g.map) {
            t.chain.push_back(step{hk::map, &g.map, &map_ops::ops, e.first, region, false});
            trace_cell(e.second, t, region);
            t.chain.pop_back();
        }
        // the named map's key: a leaf whose holder is the map (no change is
        // made at it); its cell below the same holder
        for (auto& e : g.named) {
            t.chain.push_back(step{hk::map, &g.named, nullptr, e.first.id, region, true});
            leaf_at(t, e.first.id);
            t.chain.back().leaf = false;
            trace_cell(e.second, t, region);
            t.chain.pop_back();
        }
        if (g.wrap) {
            t.chain.push_back(step{hk::optional, &g.wrap, &opt_ops<sgcl::optional<w1>>::ops, 0, region, false});
            sgcl::variant<jleaf, w2>& v = g.wrap->v;
            t.chain.push_back(step{hk::variant, &v, &var_ops<sgcl::variant<jleaf, w2>>::ops, int64_t(v.index()), region, v.index() == 0});
            if (v.index() == 0) {
                leaf_at(t, get<0>(v).id);
            } else {
                w2& x = get<1>(v);
                t.chain.push_back(step{hk::array, &x.a, nullptr, 0, region, false});
                auto& o = std::get<0>(x.a[0].t);
                if (o) {
                    t.chain.push_back(step{hk::optional, &o, &opt_ops<sgcl::optional<jleaf>>::ops, 0, region, true});
                    leaf_at(t, o->id);
                    t.chain.pop_back();
                }
                trace_cell(std::get<1>(x.a[0].t), t, region);
                t.chain.pop_back();
            }
            t.chain.pop_back();
            t.chain.pop_back();
        }
        if (g.alt.index() == 1) {
            t.chain.push_back(step{hk::variant, &g.alt, &var_ops<sgcl::variant<int64_t, q1>>::ops, 1, region, false});
            q1& x = get<1>(g.alt);
            if (x.o) {
                t.chain.push_back(step{hk::optional, &x.o, &opt_ops<sgcl::optional<q2>>::ops, 0, region, false});
                sgcl::variant<jleaf, cell>& v = x.o->v;
                t.chain.push_back(step{hk::variant, &v, &var_ops<sgcl::variant<jleaf, cell>>::ops, int64_t(v.index()), region, v.index() == 0});
                if (v.index() == 0) {
                    leaf_at(t, get<0>(v).id);
                } else {
                    trace_cell(get<1>(v), t, region);
                }
                t.chain.pop_back();
                t.chain.pop_back();
            }
            t.chain.pop_back();
        }
        trace_text(g.text, t, region);
        trace_object(g.after, t, region);
    }

    // ---- the tools

    enum tool_id : int {
        t_deep_hash,
        t_debug_string,
        t_validate,
        t_deep_equal,
        t_deep_equal_ba,
        t_diff_fields,
        t_diff_fields_ba,
        t_count
    };

    inline const char* const tool_names[] = {"deep_hash", "debug_string", "validate", "deep_equal", "deep_equal(b, a)", "diff_fields", "diff_fields(b, a)"};
    inline const char* const tool_words[] = {"deep_hash", "debug_string", "validate", "deep_equal", "deep_equal", "diff_fields", "diff_fields"};

    inline bool two_values(int tool) {
        return tool >= t_deep_equal;
    }

    // the side the walk takes first (two values)
    inline int first_side(int tool) {
        return tool == t_deep_equal_ba || tool == t_diff_fields_ba ? 1 : 0;
    }

    template<class V>
    std::string run_tool(int tool, const rec& a, const rec& b, const V* v) {
        const rec& x = first_side(tool) == 0 ? a : b;
        const rec& y = first_side(tool) == 0 ? b : a;
        auto diffs = [](const sgcl::vector<encoding::field_change>& d) {
            std::string s = std::to_string(d.size());
            for (const encoding::field_change& f : d) {
                s += " " + std::string(f.path.as_string_view());
            }
            return s;
        };
        switch (tool) {
            case t_deep_hash:
                return std::to_string(v ? encoding::deep_hash(a, *v) : encoding::deep_hash(a));
            case t_debug_string:
                return std::string((v ? encoding::debug_string(a, *v) : encoding::debug_string(a)).as_string_view());
            case t_validate: {
                std::string s;
                for (const encoding::error& e : v ? encoding::validate(a, *v) : encoding::validate(a)) {
                    s += std::string(e.path().as_string_view()) + ";";
                }
                return s;
            }
            case t_deep_equal:
            case t_deep_equal_ba:
                return std::to_string(v ? encoding::deep_equal(x, y, *v) : encoding::deep_equal(x, y));
            default:
                return diffs(v ? encoding::diff_fields(x, y, *v) : encoding::diff_fields(x, y));
        }
    }

    // ---- the decision at the firing call

    enum cls : int { c_strict, c_after_last_read, c_finished, c_map_entry, c_map_in_order, c_skipped, c_not_fired, c_classes };

    inline const char* const class_names[] = {"strict", "after_last_read", "finished", "map_entry", "map_in_order", "skipped", "not_fired"};

    enum change : int { ch_grow_in, ch_grow_far, ch_shrink_after, ch_erase_from, ch_erase_before, ch_clear, ch_reset, ch_switch, ch_erase_other, ch_none };

    inline const char* const change_names[] = {"grown in place", "grown past its buffer", "shrunk after the open element", "shrunk from the open element",
                                               "erased before the open element", "emptied", "reset", "switched", "another entry erased", "none"};

    // What the case decided at the firing call
    struct decision {
        int cls = c_not_fired;
        int change = ch_none;
        hk kind = hk::vector;
        bool own = true;       // the holder lies in the value of the leaf that fired
        int region = 0;        // the holder's
        int leaf_region = 0;
        size_t position = 0;   // the holder's open value among the region's (the walk's order)
        size_t open = 0;       // the region's open values when the test reads
        bool promised = false; // the test reads it after the code
        size_t depth = 0;      // the leaf's holders
        int fired_side = 0;
        // the shapes of the three classes round 5 found (each asserted
        // reached): a holder read only by the extension past the newest 4
        // (R4-2), one the test leaves unread at a leaf an object of no
        // record follows (R4-1), a change made by a key's own to_text
        bool by_extension = false;
        bool gap_object = false;
        bool key_fire = false;
        // the fourth: diff_fields, the leaf inside an object reached through
        // a tuple (compared whole by a nested deep_equal, which compares the
        // objects it meets after the value, diff_fields' values still open)
        bool nested_object = false;
    };

    // A line on stderr for each case and its decision (a crash names its case)
    inline bool trace_cases = false;

    // Called with true before a case builds its two values and with false
    // after: the fuzz harness pauses its memory meter there, since the
    // values' size follows the case's budget, not the input's length (the
    // walks over them stay metered)
    inline void (*building)(bool) = nullptr;

    struct st_t {
        int tool = 0;
        source* src = nullptr;
        const paths_t* paths[2] = {nullptr, nullptr};
        const paths_t* records[2] = {nullptr, nullptr};
        decision d;
    };
    inline st_t gst;

    // The region's open values in the walk's order when the test reads after
    // the leaf's code: the openers of the region on the chain (both values'
    // pairs in the walks of two values, the value the walk takes first
    // first), the leaf's own holder among them in the walks of one value too:
    // the pages count "an optional's value and a variant's alternative open
    // one each, a leaf of a type's own to_text or to_json included", and the
    // test after the leaf's code reads it before it closes (DESIGN 1624: the
    // model left it out, and case 367 of the seeded run, the leaf's code
    // switching a variant read only by that model, read through the
    // destroyed alternative: the stated limit, not a strict case)
    struct region_model {
        std::vector<hk> kinds;
        std::vector<size_t> own_at;   // the own chain's step j -> its open value (SIZE_MAX: none)
        std::vector<size_t> other_at;
    };

    inline region_model model_of(const std::vector<step>& chain, int region, bool two, bool own_first) {
        region_model m;
        m.own_at.assign(chain.size(), SIZE_MAX);
        m.other_at.assign(chain.size(), SIZE_MAX);
        for (size_t j = 0; j < chain.size(); ++j) {
            const step& s = chain[j];
            if (s.region != region || !opener(s.kind)) {
                continue;
            }
            if (two) {
                const size_t first = m.kinds.size();
                m.kinds.push_back(s.kind);
                m.kinds.push_back(s.kind);
                m.own_at[j] = own_first ? first : first + 1;
                m.other_at[j] = own_first ? first + 1 : first;
            } else {
                m.own_at[j] = m.kinds.size();
                m.kinds.push_back(s.kind);
            }
        }
        return m;
    }

    // Whether the test reads the open value at p after the program's code
    // (the pages): the 16 from the region's start, the 4 newest and, past
    // them, down to the second element counted from the newest, at most 16
    // more
    inline bool read_by_test(const std::vector<hk>& kinds, size_t p) {
        const size_t n = kinds.size();
        const size_t end = n < Guarded ? n : Guarded;
        size_t start = n;
        size_t elements = 0;
        size_t extra = 0;
        while (start > end) {
            if (n - start >= Newest && (elements >= 2 || extra == Extension)) {
                break;
            }
            --start;
            if (n - start > Newest) {
                ++extra;
            }
            elements += element(kinds[start]);
        }
        return p < end || p >= start;
    }

    // Whether only the extension reads it: past the 16 and below the 4 newest
    inline bool read_by_extension(const std::vector<hk>& kinds, size_t p) {
        const size_t n = kinds.size();
        const size_t end = n < Guarded ? n : Guarded;
        return read_by_test(kinds, p) && p >= end && p + Newest < n;
    }

    inline bool sorted_maps(int tool) {
        return tool == t_debug_string || tool == t_validate || tool == t_diff_fields || tool == t_diff_fields_ba;
    }

    // The changes a holder may get: in place only where the test does not
    // read it after the code
    inline int pick_change(source& src, const step& s, bool any) {
        int options[8];
        int n = 0;
        const size_t idx = size_t(s.index);
        switch (s.kind) {
            case hk::vector:
            case hk::deque: {
                const size_t count = s.ops->count(s.holder);
                if (idx >= count) {
                    return ch_none;
                }
                if (s.kind == hk::vector && s.ops->spare(s.holder) > 0) {
                    options[n++] = ch_grow_in;
                }
                if (count > idx + 1) {
                    options[n++] = ch_shrink_after;
                }
                if (any) {
                    options[n++] = ch_grow_far;
                    options[n++] = ch_erase_from;
                    options[n++] = ch_clear;
                    if (idx > 0) {
                        options[n++] = ch_erase_before;
                    }
                }
                break;
            }
            case hk::optional:
                if (any) {
                    options[n++] = ch_reset;
                }
                break;
            case hk::variant:
                if (any) {
                    options[n++] = ch_switch;
                }
                break;
            case hk::map:
                if (s.ops->count(s.holder) > 1) {
                    options[n++] = ch_erase_other;
                }
                break;
            case hk::array:
                break;
        }
        return n ? options[src.below(uint32_t(n))] : ch_none;
    }

    inline void apply(const step& s, int ch) {
        const size_t idx = size_t(s.index);
        switch (ch) {
            case ch_grow_in:
                s.ops->grow(s.holder, 1);
                break;
            case ch_grow_far:
                s.ops->grow(s.holder, s.ops->spare(s.holder) + 9);
                break;
            case ch_shrink_after:
                s.ops->erase(s.holder, idx + 1, s.ops->count(s.holder));
                break;
            case ch_erase_from:
                s.ops->erase(s.holder, idx, s.ops->count(s.holder));
                break;
            case ch_erase_before:
                s.ops->erase(s.holder, 0, 1);
                break;
            case ch_clear:
                s.ops->erase(s.holder, 0, s.ops->count(s.holder));
                break;
            case ch_reset:
                s.ops->reset(s.holder);
                break;
            case ch_switch:
                s.ops->other(s.holder);
                break;
            case ch_erase_other:
                (void)s.ops->erase_other(s.holder, s.index);
                break;
            default:
                break;
        }
    }

    // Whether a holder outside the leaf's object (a lower region) is no
    // longer open when the leaf's code runs: deep_equal compares the objects
    // it meets after the value, from its list; diff_fields walks an object
    // where its pointer stands, the values below open under a barrier and
    // read again when it closes back to them, except inside a value it
    // compares whole (w3's tuple, past the fixed array's element: a nested
    // deep_equal), which compares its objects after that value
    inline bool closed_before_object(int tool, const std::vector<step>& chain, size_t j) {
        if (tool != t_diff_fields && tool != t_diff_fields_ba) {
            return true;
        }
        for (size_t i = 0; i < j && i < chain.size(); ++i) {
            if (chain[i].kind == hk::array) {
                return true;
            }
        }
        return false;
    }

    // The firing call: a holder of the leaf, of its value or of the other's
    // leaf at the same place, chosen at random among those a change the
    // pages decide can be made at, changed
    // A record's getter value: its holders, the record's own (open while
    // its fields are walked) included; a leaf: its holders, its own last
    inline void decide(int side, int64_t id, bool record) {
        st_t& g = gst;
        source& src = *g.src;
        const bool two = two_values(g.tool);
        const paths_t& mine = *(record ? g.records : g.paths)[side];
        const paths_t& theirs = *(record ? g.records : g.paths)[1 - side];
        const path* own = size_t(id) < mine.size() ? &mine[size_t(id)] : nullptr;
        const path* other = two && size_t(id) < theirs.size() ? &theirs[size_t(id)] : nullptr;
        decision d;
        d.fired_side = side;
        d.cls = c_skipped;
        if (!own || own->chain.empty()) {
            g.d = d;
            return;
        }
        const std::vector<step>& chain = own->chain;
        const int leaf_region = own->region;
        d.leaf_region = leaf_region;
        d.depth = chain.size();
        const bool own_first = !two || first_side(g.tool) == side;
        const bool pair = other && other->chain.size() == chain.size();
        const size_t candidates = chain.size() * (pair ? 2 : 1);
        // half the firings start at one of the six holders nearest the
        // leaf, of either value: the bounds of the check lie there
        size_t start = src.below(uint32_t(candidates));
        if (src.chance(8)) {
            const size_t near = chain.size() < 6 ? chain.size() : 6;
            start = chain.size() - 1 - src.below(uint32_t(near)) + (pair && src.chance(8) ? chain.size() : 0);
        }
        for (size_t t = 0; t < candidates; ++t) {
            const size_t c = (start + t) % candidates;
            const bool is_own = c < chain.size();
            const size_t j = is_own ? c : c - chain.size();
            const step& s = is_own ? chain[j] : other->chain[j];
            if (s.ops == nullptr) {
                continue;   // a fixed array, the named map: never changed
            }
            int k = c_strict;
            bool any = false;
            bool extension = false;
            size_t position = 0;
            size_t open = 0;
            if (s.kind == hk::map) {
                const bool first_value = !two || (is_own ? own_first : !own_first);
                k = sorted_maps(g.tool) || !first_value ? c_map_in_order : c_map_entry;
                any = true;
            } else if (!two && is_own && s.leaf) {
                k = c_after_last_read;
                any = true;
            } else if (two && s.region < leaf_region && closed_before_object(g.tool, is_own ? chain : other->chain, j)) {
                k = c_finished;
                any = true;
            } else {
                const region_model m = model_of(chain, s.region, two, own_first);
                position = is_own ? m.own_at[j] : m.other_at[j];
                open = m.kinds.size();
                any = position != SIZE_MAX && read_by_test(m.kinds, position);
                extension = position != SIZE_MAX && read_by_extension(m.kinds, position);
            }
            const int ch = pick_change(src, s, any);
            if (ch == ch_none) {
                continue;
            }
            d.cls = k;
            d.change = ch;
            d.kind = s.kind;
            d.own = is_own;
            d.region = s.region;
            d.position = position;
            d.open = open;
            d.promised = any;
            d.by_extension = k == c_strict && extension;
            d.gap_object = k == c_strict && !any && own->then_object;
            d.key_fire = k == c_strict && !record && chain.back().kind == hk::map && chain.back().ops == nullptr;
            if (k == c_strict && (g.tool == t_diff_fields || g.tool == t_diff_fields_ba)) {
                for (const step& e : chain) {
                    d.nested_object = d.nested_object || (e.kind == hk::array && e.region < leaf_region);
                }
            }
            g.d = d;
            if (trace_cases) {
                std::fprintf(stderr, "  fire: side %d leaf %lld, %s %s of the %s value, region %d (leaf's %d), open value %zu of %zu%s; the chain:", side,
                             (long long)id, class_names[k], change_names[ch], is_own ? "own" : "other", s.region, leaf_region, position, open, any ? " read" : "");
                std::fprintf(stderr, "%s%s", record ? " (a getter's value)" : "", own->then_object ? " (an object next)" : "");
                for (const step& e : chain) {
                    std::fprintf(stderr, " %c%d", "vdaoVm"[int(e.kind)], e.region);
                }
                std::fprintf(stderr, "\n");
            }
            if (k == c_map_in_order) {
                return;   // the stated limit: an erased entry read from its kept place (diff_fields crashed on it); counted, not made
            }
            apply(s, ch);
            return;
        }
        g.d = d;
    }

    inline void fire(int side, int64_t id, bool record) {
        if (record && !walking) {
            return;
        }
        if (!cs.armed) {
            ++cs.calls;
            return;
        }
        if (++cs.calls != cs.fire_at) {
            return;
        }
        cs.armed = false;
        cs.fired = true;
        decide(side, id, record);
    }

    // ---- one case

    struct outcome {
        int tool = 0;
        bool getter = false;
        uint32_t calls = 0;
        uint32_t fire_at = 0;
        decision d;
        bool threw = false;
        bool other_exception = false;
        std::string message;
        std::string unchanged;
        std::string answer;
        int dead = 0;
        bool violation = false;
        std::string why;
    };

    struct built {
        rec a;
        rec b;
        paths_t pa;
        paths_t pb;
        paths_t ra;
        paths_t rb;
    };

    inline void make(built& v, source shape, int spine, int budget, bool sparse) {
        struct pause {
            pause() {
                if (building) {
                    building(true);
                }
            }
            pause(const pause&) = delete;
            pause& operator=(const pause&) = delete;
            ~pause() {
                if (building) {
                    building(false);
                }
            }
        } paused;
        source s1 = shape;
        build_ctx c1;
        c1.src = &s1;
        c1.side = 0;
        c1.budget = budget;
        c1.sparse = sparse;
        build(v.a, c1, spine);
        source s2 = shape;
        build_ctx c2;
        c2.src = &s2;
        c2.side = 1;
        c2.budget = budget;
        c2.sparse = sparse;
        build(v.b, c2, spine);
        trace_ctx ta{&v.pa, &v.ra, {}};
        trace(v.a, ta, 0);
        trace_ctx tb{&v.pb, &v.rb, {}};
        trace(v.b, tb, 0);
    }

    // The case src describes: the tool, the getter, the shape, the moment and
    // the change; what the tool did, and whether the property holds
    SGCL_NOINLINE inline outcome run_case(source& src) {
        outcome o;
        o.tool = int(src.below(t_count));
        o.getter = src.chance(8);
        const int spine = 20 + int(src.below(45));
        const int budget = 60 + int(src.below(200));
        const bool sparse = src.chance(8);
        // the shape's own source: a seed of its own, or the input's bytes
        // past the case's first 32 (the moment and the change read the rest
        // of those 32)
        source shape;
        if (src.bytes) {
            const size_t head = src.size < 32 ? src.size : 32;
            shape = source::of(src.bytes + head, src.size - head);
            src.size = head;
        } else {
            shape = source::seeded(src.next64());
        }
        if (trace_cases) {
            std::fprintf(stderr, "case: %s getter %d spine %d budget %d%s\n", tool_names[o.tool], int(o.getter), spine, budget, sparse ? " sparse" : "");
        }
        walk_frame([&] {
            {
                built v;
                make(v, shape, spine, budget, sparse);
                const mapper_view<rec> view_of = view();
                const mapper_view<rec>* vp = o.getter ? &view_of : nullptr;
                cs = counters{};
                walking = true;
                try {
                    o.unchanged = run_tool(o.tool, v.a, v.b, vp);
                } catch (const std::exception& e) {
                    o.unchanged = std::string("throws ") + e.what();
                }
                walking = false;
                o.calls = cs.calls;
                if (cs.dead != 0) {
                    o.violation = true;
                    o.why = "the unchanged walk read a destroyed object";
                }
            }
            if (o.calls == 0) {
                o.d.cls = c_not_fired;
                return;
            }
            // a sparse case's last call half the time: after it the walk
            // only closes and enters objects
            o.fire_at = sparse && src.chance(8) ? o.calls : 1 + src.below(o.calls);
            built v;
            make(v, shape, spine, budget, sparse);
            const mapper_view<rec> view_of = view();
            const mapper_view<rec>* vp = o.getter ? &view_of : nullptr;
            gst = st_t{};
            gst.tool = o.tool;
            gst.src = &src;
            gst.paths[0] = &v.pa;
            gst.paths[1] = &v.pb;
            gst.records[0] = &v.ra;
            gst.records[1] = &v.rb;
            cs = counters{};
            cs.armed = true;
            cs.fire_at = o.fire_at;
            walking = true;
            try {
                o.answer = run_tool(o.tool, v.a, v.b, vp);
            } catch (const std::logic_error& e) {
                o.threw = true;
                o.message = e.what();
            } catch (const std::exception& e) {
                o.other_exception = true;
                o.message = e.what();
            }
            walking = false;
            o.dead = cs.dead;
            o.d = gst.d;
            if (trace_cases) {
                std::fprintf(stderr, "  call %u of %u: %s%s\n", o.fire_at, o.calls, o.threw ? "threw" : "answered", o.dead ? ", destroyed read" : "");
            }
            if (!cs.fired) {
                o.violation = true;
                o.why = "the call did not come";
            }
            cs = counters{};
            gst = st_t{};
        });
        if (o.violation || o.d.cls == c_not_fired) {
            return o;
        }
        const std::string expected = std::string(tool_words[o.tool]) + ": a container was changed by the program's code while it was walked";
        if (o.other_exception) {
            o.violation = true;
            o.why = "another exception: " + o.message;
        } else if (o.d.cls == c_strict) {
            if (o.dead != 0) {
                o.violation = true;
                o.why = std::to_string(o.dead) + " destroyed objects read";
            } else if (!o.threw) {
                o.violation = true;
                o.why = "no throw, answered " + o.answer.substr(0, 80) + " (unchanged " + o.unchanged.substr(0, 80) + ")";
            } else if (o.message != expected) {
                o.violation = true;
                o.why = "threw " + o.message;
            }
        } else if (o.d.cls != c_map_in_order && o.d.cls != c_skipped) {
            if (o.dead != 0) {
                o.violation = true;
                o.why = std::to_string(o.dead) + " destroyed objects read";
            } else if (o.threw && o.message != expected) {
                o.violation = true;
                o.why = "threw " + o.message;
            }
        }
        return o;
    }

    inline std::string describe_case(const outcome& o) {
        char buf[512];
        std::snprintf(buf, sizeof buf, "%s getter %d call %u of %u: %s, %s %s of the %s value, region %d (leaf's %d), open value %zu of %zu%s, the leaf %zu holders deep",
                      tool_names[o.tool], int(o.getter), o.fire_at, o.calls, class_names[o.d.cls], change_names[o.d.change],
                      o.d.kind == hk::vector     ? "vector"
                      : o.d.kind == hk::deque    ? "deque"
                      : o.d.kind == hk::optional ? "optional"
                      : o.d.kind == hk::variant  ? "variant"
                      : o.d.kind == hk::map      ? "map"
                                                 : "array",
                      o.d.own ? "leaf's own" : "other", o.d.region, o.d.leaf_region, o.d.position, o.d.open, o.d.promised ? " (read by the test)" : "", o.d.depth);
        return buf;
    }
}
