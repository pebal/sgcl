//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The open value of protobuf's typed walks (package 1515). A record being
// written or read field by field lies in its holder: an optional's value, a
// variant's alternative (a oneof), a vector's element. The program's code a
// walk runs between its fields (a getter or a setter, a value form, a type's
// own text, a describe run on each object, a map key's text, a sequence of
// the program's, a getter's value destroyed after the walk's callback) may
// empty that holder, one level up or two, or move the vector's element. A
// walk then finds the value again after that code: gone (an optional
// emptied, another alternative, an element past the count) it throws
// std::logic_error naming the walk (DESIGN 1514); moved (the vector grown)
// it goes on where the value lies now. Never a field read from or written
// into the destroyed value, never a silent end.
//
// Each case runs in a child of its own (a death test): a walk that goes on
// inside a destroyed record may end the process, and the case then fails
// alone.
#include <tests/common/memory_meter.h>
#include <tests/common/small_stack.h>
#include <tests/expected_access.h>
#include <tests/types.h>

#include <sgcl/core/collector.h>
#include <sgcl/core/field_list.h>
#include <sgcl/core/map.h>
#include <sgcl/core/mapper.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/variant.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/json.h>
#include <sgcl/encoding/protobuf.h>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

using namespace sgcl;
using namespace sgcl::encoding;

namespace pb_open {
    constexpr uint64_t Alive = 0xA11CEA11CEull;

    // The program's code at the open value: a getter (writing) or a setter
    // (reading), a value form, a type's own text, a describe run on each
    // object, a map key's text (a key of its own json and text: kind
    // custom_json), a sequence of the program's (its begin(), size(),
    // push_back()), a getter's value destroyed after the walk's callback
    // (own_pointers, own_bytes, own_rbytes: a sequence of pointers, of bytes
    // of the program's, of bytes with resize, read in a record of containers
    // by value alone)
    enum class code : uint8_t { accessor, value_form, own_text, describe, key_text, own_sequence, value_dtor, own_pointers, own_bytes, own_rbytes };
    constexpr code Codes[] = {code::accessor, code::value_form, code::own_text, code::describe, code::key_text, code::own_sequence, code::value_dtor};

    // What that code does: empties the optional the record lies in, the
    // optional of the record that holds that optional, switches the
    // variant the record is an alternative of, or the variant of a record
    // holding it, or grows the vector the record is an element of
    enum class holder : uint8_t { optional, optional_up, alternative, alternative_up, vector };
    constexpr holder Holders[] = {holder::optional, holder::optional_up, holder::alternative, holder::alternative_up, holder::vector};

    const char* name_of(code k) {
        switch (k) {
            case code::accessor: return "accessor";
            case code::value_form: return "value form";
            case code::own_text: return "own text";
            case code::describe: return "describe";
            case code::key_text: return "key text";
            case code::own_sequence: return "own sequence";
            case code::own_pointers: return "own sequence of pointers";
            case code::own_bytes: return "own sequence of bytes";
            case code::own_rbytes: return "own sequence of bytes with resize";
            default: return "getter's value destroyed";
        }
    }

    const char* name_of(holder h) {
        switch (h) {
            case holder::optional: return "optional emptied";
            case holder::optional_up: return "optional two up emptied";
            case holder::alternative: return "alternative switched";
            case holder::alternative_up: return "alternative two up switched";
            default: return "vector grown";
        }
    }

    // The state of one run, plain data of the test's own
    struct state {
        void* top = nullptr;            // the record whose holder the code changes
        void (*act)(void*) = nullptr;
        code kind = code::accessor;
        bool armed = false;
        bool fired = false;
        int dead = 0;                   // the program's code given a destroyed record
    };
    state st;

    void fire(code k) {
        if (st.armed && st.kind == k && st.top) {
            st.armed = false;
            st.fired = true;
            st.act(st.top);
            collector::force_collect(true);
            collector::force_collect(true);
        }
    }

    // A record's value form
    struct vf_t {
        int64_t v = 0;

        void describe(field_list& f) {
            f.add("v", v).number(1);
        }
    };

    // A type of its own text
    struct tt_t {
        int64_t v = 0;

        string to_text() const {
            const int64_t x = v;
            fire(code::own_text);
            return string(std::to_string(x));
        }

        static sgcl::optional<tt_t> from_text(const string& s) {
            fire(code::own_text);
            return tt_t{std::stoll(std::string(s.as_string_view()))};
        }
    };

    // A map key of its own json and its own text: kind custom_json, its
    // text the program's code all the same
    struct ckey {
        int64_t v = 0;

        json to_json() const {
            return json(v);
        }

        static sgcl::optional<ckey> from_json(const json& j) {
            return ckey{j.as_int(0)};
        }

        string to_text() const {
            const int64_t x = v;
            fire(code::key_text);
            return string(std::to_string(x));
        }

        static sgcl::optional<ckey> from_text(const string& s) {
            fire(code::key_text);
            return ckey{std::stoll(std::string(s.as_string_view()))};
        }

        friend bool operator==(const ckey& a, const ckey& b) noexcept {
            return a.v == b.v;
        }
    };

    struct ckey_hash {
        size_t operator()(const ckey& k) const noexcept {
            return std::hash<int64_t>()(k.v);
        }
    };

    // A sequence of the program's own, random access and filled in place
    // (its push_back and clear return nothing): its begin(), size() and
    // push_back() the program's code
    struct own_seq {
        using value_type = int64_t;
        using const_iterator = std::vector<int64_t>::const_iterator;
        using iterator = const_iterator;

        std::vector<int64_t> v;

        const_iterator begin() const {
            fire(code::own_sequence);
            return v.begin();
        }

        const_iterator end() const {
            return v.end();
        }

        size_t size() const {
            fire(code::own_sequence);
            return v.size();
        }

        void push_back(int64_t x) {
            v.push_back(x);
            fire(code::own_sequence);   // after the element is in: the sequence itself is not the record
        }

        void clear() {
            v.clear();
        }
    };

    // The map and the sequence lie in objects pointers lead to (held by the
    // walks): their code changes the record that points to them, not
    // themselves, whose iteration is core's (DESIGN 1510)
    struct kbox {
        sgcl::map<ckey, int64_t, ckey_hash> k;

        void describe(field_list& f) {
            f.add("k", k).number(1);
        }
    };

    struct sbox {
        own_seq s;

        void describe(field_list& f) {
            f.add("s", s).number(1);
        }
    };

    // A getter's value whose destructor is the program's code
    struct dt_t {
        int64_t v = 0;
        bool fires = false;

        dt_t() = default;
        dt_t(int64_t x, bool f) : v(x), fires(f) {
        }
        dt_t(const dt_t&) = default;
        dt_t& operator=(const dt_t&) = default;
        ~dt_t() {
            if (fires) {
                fire(code::value_dtor);
            }
        }

        string to_text() const {
            return string(std::to_string(v));
        }

        static sgcl::optional<dt_t> from_text(const string& s) {
            return dt_t(std::stoll(std::string(s.as_string_view())), false);
        }
    };

    // The open record: each kind of the program's code stands at a field,
    // the field b after them looks at the record (a getter, a setter)
    struct leaf {
        int64_t a = 0;
        vf_t c;
        tt_t t;
        tracked_ptr<kbox> kp;
        tracked_ptr<sbox> sp;
        dt_t d;
        int64_t b = 0;
        uint64_t magic = Alive;

        leaf() = default;
        leaf(const leaf&) = default;
        leaf(leaf&&) = default;
        leaf& operator=(const leaf&) = default;
        leaf& operator=(leaf&&) = default;
        ~leaf() {
            *static_cast<volatile uint64_t*>(&magic) = 0xDEADull;
        }

        // the form a variant's alternative is written and read by: no view
        // reaches a variant's alternative (a mapper's entry takes a view of
        // its type or of what an optional, a pointer or a container holds)
        void describe(field_list& f) {
            f.add("a", a).number(1);
            f.add("c", c).number(2);
            f.add("t", t).number(3);
            f.add("kp", kp).number(4);
            f.add("sp", sp).number(5);
            f.add("d", d).number(6);
            f.add("b", b).number(7);
        }
    };

    // A record described object by object (a class with a virtual
    // function, not final): its describe the program's code
    struct leafd {
        int64_t a = 0;
        int64_t b = 0;
        uint64_t magic = Alive;

        leafd() = default;
        leafd(const leafd&) = default;
        leafd& operator=(const leafd&) = default;
        virtual ~leafd() {
            *static_cast<volatile uint64_t*>(&magic) = 0xDEADull;
        }

        void describe(field_list& f) {
            fire(code::describe);
            f.add("a", a).number(1);
            f.add("b", b).number(7);
        }
    };

    // --- containers by value in the open record (round 1) ---
    //
    // Core fills a container inside one call of its own: it reads each
    // element into a place of its own (the element's setters, a type's
    // from_text run there) and adds it to the container, it makes each map
    // key by its from_text and assigns or inserts the map. The program's
    // code there may destroy the container, with the record it lies in;
    // the walk then throws inside core's callback, before core's next write

    // The value of a value form, of its own text: its from_text runs before
    // core gives the value to the form's setter
    struct vt_t {
        int64_t v = 0;

        string to_text() const {
            return string(std::to_string(v));
        }

        static sgcl::optional<vt_t> from_text(const string& s) {
            fire(code::value_form);
            return vt_t{std::stoll(std::string(s.as_string_view()))};
        }
    };

    // A value form's object: its setter counts a call on it destroyed
    struct vfc {
        int64_t v = 0;
        uint64_t magic = Alive;

        vfc() = default;
        vfc(const vfc&) = default;
        vfc& operator=(const vfc&) = default;
        ~vfc() {
            *static_cast<volatile uint64_t*>(&magic) = 0xDEADull;
        }

        void describe(field_list& f) {
            f.add("v", v).number(1);
        }
    };

    // An element record: its setter (through the mapper) the program's code
    struct rel {
        int64_t a = 0;

        void describe(field_list& f) {
            f.add("a", a).number(1);
        }
    };

    // A sequence of the program's own, filled in place: its push_back() the
    // program's code (K), every call on it once destroyed counted (and
    // nothing touched); of records (in a std::vector) or of pointers (in a
    // sgcl::vector: a tracked word lives in managed memory)
    template<class E, class Store, code K>
    struct own_cseq {
        using value_type = E;
        using const_iterator = typename Store::const_iterator;
        using iterator = const_iterator;

        Store v;
        uint64_t magic = Alive;

        own_cseq() = default;
        own_cseq(const own_cseq& o) : v(o.v) {
        }
        own_cseq& operator=(const own_cseq& o) {
            if (magic != Alive) {
                ++st.dead;
                return *this;
            }
            v = o.v;
            return *this;
        }
        ~own_cseq() {
            *static_cast<volatile uint64_t*>(&magic) = 0xDEADull;
        }

        const_iterator begin() const {
            return v.begin();
        }

        const_iterator end() const {
            return v.end();
        }

        size_t size() const {
            return v.size();
        }

        void push_back(E x) {
            if (magic != Alive) {
                ++st.dead;
                return;
            }
            v.push_back(std::move(x));
            fire(K);   // after the element is in
        }

        void clear() {
            if (magic != Alive) {
                ++st.dead;
                return;
            }
            v.clear();
        }
    };

    using own_rseq = own_cseq<rel, std::vector<rel>, code::own_sequence>;
    using own_pseq = own_cseq<tracked_ptr<rel>, sgcl::vector<tracked_ptr<rel>>, code::own_pointers>;
    // a bytes field (core marks a sequence of std::byte as bytes; a type of
    // the program's own is filled a byte at a time, its push_back the
    // program's code)
    using own_bytes = own_cseq<std::byte, std::vector<std::byte>, code::own_bytes>;

    // A bytes field of the program's own contiguous type with resize and
    // data(), its bytes inline: core could set it in one call (its resize,
    // then a copy into data()), which would write into the record the
    // program's resize destroyed; the readers fill a program's own type that
    // lies inside an optional's value, a oneof's alternative or an element
    // (every holder of these cases) a byte at a time instead (its clear,
    // then its push_back), asking after each; decode sets one that no such
    // holder holds at once (round 4, ABytesFieldOfTheProgramsOwnTypeIs...).
    // Its resize and its push_back are the program's code; every call on it
    // once destroyed is counted, data() included
    struct own_rbytes {
        using value_type = std::byte;
        using iterator = std::byte*;
        using const_iterator = const std::byte*;

        std::byte buf[16] = {};
        size_t n = 0;
        uint64_t magic = Alive;

        own_rbytes() = default;
        own_rbytes(const own_rbytes& o) : n(o.n) {
            std::memcpy(buf, o.buf, sizeof(buf));
        }
        own_rbytes& operator=(const own_rbytes& o) {
            if (magic != Alive) {
                ++st.dead;
                return *this;
            }
            n = o.n;
            std::memcpy(buf, o.buf, sizeof(buf));
            return *this;
        }
        ~own_rbytes() {
            *static_cast<volatile uint64_t*>(&magic) = 0xDEADull;
        }

        std::byte* begin() {
            return buf;
        }

        std::byte* end() {
            return buf + n;
        }

        const std::byte* begin() const {
            return buf;
        }

        const std::byte* end() const {
            return buf + n;
        }

        std::byte* data() {
            if (magic != Alive) {
                ++st.dead;
            }
            return buf;
        }

        const std::byte* data() const {
            return buf;
        }

        size_t size() const {
            return n;
        }

        void resize(size_t k) {
            if (magic != Alive) {
                ++st.dead;
                return;
            }
            n = k < sizeof(buf) ? k : sizeof(buf);
            fire(code::own_rbytes);
        }

        void push_back(std::byte x) {
            if (magic != Alive) {
                ++st.dead;
                return;
            }
            if (n < sizeof(buf)) {
                buf[n++] = x;
            }
            fire(code::own_rbytes);   // after the byte is in
        }

        void clear() {
            if (magic != Alive) {
                ++st.dead;
                return;
            }
            n = 0;
        }
    };
    static_assert(std::ranges::contiguous_range<own_rbytes>);

    // The record holding its containers by value: each kind of the
    // program's code at one of them (accessor: an element's setter;
    // own_text: an element's from_text; key_text: a key's from_text;
    // own_sequence: the sequence's push_back; own_pointers: the push_back
    // of a sequence of pointers; own_bytes: the push_back of a bytes field
    // of the program's own type; own_rbytes: the resize or the push_back of
    // such a field with resize, the record's last, so that nothing read after
    // it asks again; value_form: the value's from_text, before core calls
    // the form's setter)
    struct leafc {
        int64_t a = 0;
        sgcl::vector<rel> rs;
        vfc c;
        sgcl::vector<tt_t> ts;
        sgcl::map<ckey, int64_t, ckey_hash> k;
        own_rseq ps;
        own_pseq pp;
        own_bytes ob;
        int64_t b = 0;
        own_rbytes rb;

        void describe(field_list& f) {
            f.add("a", a).number(1);
            f.add("rs", rs).number(2);
            f.add("c", c).number(3);
            f.add("ts", ts).number(4);
            f.add("k", k).number(5);
            f.add("ps", ps).number(6);
            f.add("pp", pp).number(8);
            f.add("ob", ob).number(9);
            f.add("b", b).number(7);
            f.add("rb", rb).number(10);
        }
    };

    // The bytes a destroyed record left in its holder, kept right after the
    // program's code destroyed it and compared when the top record goes: a
    // write into the destroyed record (core's add_element, a map's insert or
    // final assignment) changes them
    struct left_bytes {
        const void* at = nullptr;
        size_t size = 0;
        unsigned char bytes[512];
    };
    left_bytes left;
    static_assert(sizeof(leafc) <= sizeof(left.bytes));

    void look(const leaf& l) {
        if (l.magic != Alive) {
            ++st.dead;
        }
    }

    template<class L>
    struct mid {
        sgcl::optional<L> o;
        int64_t after = 0;

        void describe(field_list& f) {
            f.add("o", o).number(1);
            f.add("after", after).number(2);
        }
    };

    template<class L>
    struct top {
        int64_t tag = 0;
        sgcl::optional<L> o;
        sgcl::optional<mid<L>> m;
        sgcl::optional<sgcl::variant<int64_t, L>> v;
        sgcl::optional<sgcl::variant<int64_t, mid<L>>> w;
        sgcl::vector<L> l;
        int64_t tail = 0;

        top() = default;
        top(const top&) = default;
        top(top&&) = default;
        top& operator=(const top&) = default;
        top& operator=(top&&) = default;
        ~top() {
            if (left.at && this == st.top) {
                if (std::memcmp(left.bytes, left.at, left.size) != 0) {
                    ++st.dead;
                }
                left.at = nullptr;
            }
        }

        void describe(field_list& f) {
            f.add("tag", tag).number(1);
            f.add("o", o).number(2);
            f.add("m", m).number(3);
            f.add("v", v).oneof({"vn", "vl"}, {4, 5});
            f.add("w", w).oneof({"wn", "wm"}, {6, 7});
            f.add("l", l).number(8);
            f.add("tail", tail).number(9);
        }
    };

    // Three records around the top one: its fields then written and read
    // by the walks' frames (InPlace, two messages deep, by calls)
    template<class In>
    struct wrap {
        int64_t tag = 0;
        In in;

        void describe(field_list& f) {
            f.add("tag", tag).number(1);
            f.add("in", in).number(2);
        }
    };

    template<class L, bool Frames>
    using root_of = std::conditional_t<Frames, wrap<wrap<wrap<top<L>>>>, top<L>>;

    template<class L, bool Frames>
    top<L>& top_in(root_of<L, Frames>& r) {
        if constexpr (Frames) {
            return r.in.in.in;
        } else {
            return r;
        }
    }

    template<class L>
    L make_leaf(int64_t base) {
        L x;
        x.a = base + 1;
        x.b = base + 7;
        if constexpr (std::is_same_v<L, leaf>) {
            x.c.v = base + 2;
            x.t.v = base + 3;
            x.kp = make_tracked<kbox>();
            x.kp->k.insert({ckey{base + 4}, base + 40});
            x.sp = make_tracked<sbox>();
            x.sp->s.v.push_back(base + 5);
            x.d.v = base + 6;
        } else if constexpr (std::is_same_v<L, leafc>) {
            for (int64_t e = 0; e < 3; ++e) {
                x.rs.push_back(rel{base + 20 + e});
                x.ts.push_back(tt_t{base + 30 + e});
                x.ps.v.push_back(rel{base + 50 + e});
                tracked_ptr<rel> q = make_tracked<rel>();
                q->a = base + 60 + e;
                x.pp.v.push_back(q);
                x.ob.v.push_back(std::byte(0x41 + e));
                x.rb.buf[e] = std::byte(0x51 + e);
            }
            x.rb.n = 3;
            x.c.v = base + 2;
            x.k.insert({ckey{base + 40}, base + 400});
            x.k.insert({ckey{base + 41}, base + 410});
        }
        return x;
    }

    template<class L>
    void fill(top<L>& t, holder h) {
        t.tag = 11;
        t.tail = 99;
        switch (h) {
            case holder::optional:
                t.o = make_leaf<L>(100);
                break;
            case holder::optional_up:
                t.m.emplace();
                t.m->o = make_leaf<L>(200);
                t.m->after = 5;
                break;
            case holder::alternative:
                t.v.emplace();
                t.v->template emplace<1>(make_leaf<L>(300));
                break;
            case holder::alternative_up:
                t.w.emplace();
                t.w->template emplace<1>();
                sgcl::get<1>(*t.w).o = make_leaf<L>(400);
                break;
            default:
                t.l.push_back(make_leaf<L>(500));
                t.l.push_back(make_leaf<L>(600));
                break;
        }
    }

    // Where the record lies in its holder (a record of containers by value)
    template<class L>
    const void* place_of(top<L>& t, holder h) {
        switch (h) {
            case holder::optional: return &*t.o;
            case holder::optional_up: return &*t.m->o;
            case holder::alternative: return &sgcl::get<1>(*t.v);
            case holder::alternative_up: return &*sgcl::get<1>(*t.w).o;
            default: return nullptr;
        }
    }

    template<class L>
    void act_on(void* p, holder h) {
        top<L>& t = *static_cast<top<L>*>(p);
        const void* at = nullptr;
        if constexpr (std::is_same_v<L, leafc>) {
            at = place_of(t, h);
        }
        switch (h) {
            case holder::optional:
                t.o.reset();
                break;
            case holder::optional_up:
                t.m.reset();
                break;
            case holder::alternative:
                t.v->template emplace<0>(int64_t(7));
                break;
            case holder::alternative_up:
                t.w->template emplace<0>(int64_t(7));
                break;
            default:
                // the buffer moved: every element destroyed in the old one
                for (int k = 0; k < 4096; ++k) {
                    t.l.push_back(L());
                }
                break;
        }
        if (at) {
            left.at = at;
            left.size = sizeof(L);
            std::memcpy(left.bytes, at, sizeof(L));
        }
    }

    template<class L, holder H>
    void act(void* p) {
        act_on<L>(p, H);
    }

    template<class L>
    void (*act_for(holder h))(void*) {
        switch (h) {
            case holder::optional: return &act<L, holder::optional>;
            case holder::optional_up: return &act<L, holder::optional_up>;
            case holder::alternative: return &act<L, holder::alternative>;
            case holder::alternative_up: return &act<L, holder::alternative_up>;
            default: return &act<L, holder::vector>;
        }
    }

    // --- the views (writing) and the mappers (reading) ---

    mapper_view<leaf> leaf_view() {
        const mapper_view<vf_t> vf([](const vf_t& x) {
            const int64_t v = x.v;
            fire(code::value_form);
            return v;
        });
        return mapper_view<leaf>({
            {"a", [](const leaf& l) {
                 look(l);
                 const int64_t v = l.a;
                 fire(code::accessor);
                 return v;
             }, {.number = 1}},
            {"c", &leaf::c, vf, {.number = 2}},
            {"t", &leaf::t, {.number = 3}},
            {"kp", &leaf::kp, {.number = 4}},
            {"sp", &leaf::sp, {.number = 5}},
            {"d", [](const leaf& l) { return dt_t(l.d.v, true); }, {.number = 6}},
            {"b", [](const leaf& l) {
                 look(l);
                 return l.b;
             }, {.number = 7}},
        });
    }

    mapper<leaf> leaf_mapper() {
        const mapper<vf_t> vf([](vf_t& x, int64_t v) {
            x.v = v;
            fire(code::value_form);
        });
        return mapper<leaf>({
            {"a", [](leaf& l, int64_t v) {
                 look(l);
                 l.a = v;
                 fire(code::accessor);
             }, {.number = 1}},
            {"c", &leaf::c, vf, {.number = 2}},
            {"t", &leaf::t, {.number = 3}},
            {"kp", &leaf::kp, {.number = 4}},
            {"sp", &leaf::sp, {.number = 5}},
            {"d", &leaf::d, {.number = 6}},
            {"b", [](leaf& l, int64_t v) {
                 look(l);
                 l.b = v;
             }, {.number = 7}},
        });
    }

    mapper_view<leafc> leafc_view() {
        const mapper_view<vfc> vf([](const vfc& x) { return vt_t{x.v}; });
        return mapper_view<leafc>({
            {"a", &leafc::a, {.number = 1}},
            {"rs", &leafc::rs, {.number = 2}},
            {"c", &leafc::c, vf, {.number = 3}},
            {"ts", &leafc::ts, {.number = 4}},
            {"k", &leafc::k, {.number = 5}},
            {"ps", &leafc::ps, {.number = 6}},
            {"pp", &leafc::pp, {.number = 8}},
            {"ob", &leafc::ob, {.number = 9}},
            {"b", &leafc::b, {.number = 7}},
            {"rb", &leafc::rb, {.number = 10}},
        });
    }

    mapper<leafc> leafc_mapper() {
        const mapper<rel> rm({{"a", [](rel& e, int64_t v) {
                                   e.a = v;
                                   fire(code::accessor);
                               }, {.number = 1}}});
        const mapper<vfc> vf([](vfc& x, vt_t v) {
            if (x.magic != Alive) {
                ++st.dead;
                return;
            }
            x.v = v.v;
        });
        return mapper<leafc>({
            {"a", &leafc::a, {.number = 1}},
            {"rs", &leafc::rs, rm, {.number = 2}},
            {"c", &leafc::c, vf, {.number = 3}},
            {"ts", &leafc::ts, {.number = 4}},
            {"k", &leafc::k, {.number = 5}},
            {"ps", &leafc::ps, {.number = 6}},
            {"pp", &leafc::pp, {.number = 8}},
            {"ob", &leafc::ob, {.number = 9}},
            {"b", &leafc::b, {.number = 7}},
            {"rb", &leafc::rb, {.number = 10}},
        });
    }

    template<class L>
    mapper_view<L> leaf_view_of() {
        if constexpr (std::is_same_v<L, leaf>) {
            return leaf_view();
        } else {
            return leafc_view();
        }
    }

    template<class L>
    mapper<L> leaf_mapper_of() {
        if constexpr (std::is_same_v<L, leaf>) {
            return leaf_mapper();
        } else {
            return leafc_mapper();
        }
    }

    template<class L>
    mapper_view<top<L>> top_view() {
        if constexpr (!std::is_same_v<L, leafd>) {
            const mapper_view<L> lv = leaf_view_of<L>();
            const mapper_view<mid<L>> mv({
                {"o", &mid<L>::o, lv, {.number = 1}},
                {"after", &mid<L>::after, {.number = 2}},
            });
            return mapper_view<top<L>>({
                {"tag", &top<L>::tag, {.number = 1}},
                {"o", &top<L>::o, lv, {.number = 2}},
                {"m", &top<L>::m, mv, {.number = 3}},
                {"v", &top<L>::v, {.names = {"vn", "vl"}, .oneof = {4, 5}}},
                {"w", &top<L>::w, {.names = {"wn", "wm"}, .oneof = {6, 7}}},
                {"l", &top<L>::l, lv, {.number = 8}},
                {"tail", &top<L>::tail, {.number = 9}},
            });
        } else {
            return mapper_view<top<L>>({
                {"tag", &top<L>::tag, {.number = 1}},
                {"o", &top<L>::o, {.number = 2}},
                {"m", &top<L>::m, {.number = 3}},
                {"v", &top<L>::v, {.names = {"vn", "vl"}, .oneof = {4, 5}}},
                {"w", &top<L>::w, {.names = {"wn", "wm"}, .oneof = {6, 7}}},
                {"l", &top<L>::l, {.number = 8}},
                {"tail", &top<L>::tail, {.number = 9}},
            });
        }
    }

    // the top record's tag set first: its setter keeps the record, which
    // the program's code later changes
    template<class L>
    mapper<top<L>> top_mapper() {
        auto tag = [](top<L>& t, int64_t v) {
            st.top = &t;
            t.tag = v;
        };
        if constexpr (!std::is_same_v<L, leafd>) {
            const mapper<L> lm = leaf_mapper_of<L>();
            const mapper<mid<L>> mm({
                {"o", &mid<L>::o, lm, {.number = 1}},
                {"after", &mid<L>::after, {.number = 2}},
            });
            return mapper<top<L>>({
                {"tag", tag, {.number = 1}},
                {"o", &top<L>::o, lm, {.number = 2}},
                {"m", &top<L>::m, mm, {.number = 3}},
                {"v", &top<L>::v, {.names = {"vn", "vl"}, .oneof = {4, 5}}},
                {"w", &top<L>::w, {.names = {"wn", "wm"}, .oneof = {6, 7}}},
                {"l", &top<L>::l, lm, {.number = 8}},
                {"tail", &top<L>::tail, {.number = 9}},
            });
        } else {
            return mapper<top<L>>({
                {"tag", tag, {.number = 1}},
                {"o", &top<L>::o, {.number = 2}},
                {"m", &top<L>::m, {.number = 3}},
                {"v", &top<L>::v, {.names = {"vn", "vl"}, .oneof = {4, 5}}},
                {"w", &top<L>::w, {.names = {"wn", "wm"}, .oneof = {6, 7}}},
                {"l", &top<L>::l, {.number = 8}},
                {"tail", &top<L>::tail, {.number = 9}},
            });
        }
    }

    template<class In>
    mapper_view<wrap<In>> wrap_view(const mapper_view<In>& in) {
        return mapper_view<wrap<In>>({
            {"tag", &wrap<In>::tag, {.number = 1}},
            {"in", &wrap<In>::in, in, {.number = 2}},
        });
    }

    template<class In>
    mapper<wrap<In>> wrap_mapper(const mapper<In>& in) {
        return mapper<wrap<In>>({
            {"tag", &wrap<In>::tag, {.number = 1}},
            {"in", &wrap<In>::in, in, {.number = 2}},
        });
    }

    template<class L, bool Frames>
    mapper_view<root_of<L, Frames>> root_view() {
        if constexpr (Frames) {
            return wrap_view(wrap_view(wrap_view(top_view<L>())));
        } else {
            return top_view<L>();
        }
    }

    template<class L, bool Frames>
    mapper<root_of<L, Frames>> root_mapper() {
        if constexpr (Frames) {
            return wrap_mapper(wrap_mapper(wrap_mapper(top_mapper<L>())));
        } else {
            return top_mapper<L>();
        }
    }

    // --- the cases ---

    struct outcome {
        bool fired = false;
        bool logic = false;    // std::logic_error, not one of its kinds (protobuf's invalid_argument)
        bool other = false;    // any other exception, or a refusal
        int dead = 0;
        std::string what;
    };

    template<class L, bool Frames>
    outcome write_case(bool json_form, code k, holder h) {
        outcome o;
        off_frame([&] {
            root_of<L, Frames> r;
            top<L>& t = top_in<L, Frames>(r);
            fill(t, h);
            const auto view = root_view<L, Frames>();
            st = state{&t, act_for<L>(h), k, true, false, 0};
            try {
                if (json_form) {
                    (void)protobuf::to_json(r, view);
                } else {
                    (void)protobuf::encode(r, view);
                }
            } catch (const std::invalid_argument& e) {
                o.other = true;
                o.what = e.what();
            } catch (const std::logic_error& e) {
                o.logic = true;
                o.what = e.what();
            } catch (const std::exception& e) {
                o.other = true;
                o.what = e.what();
            }
            o.fired = st.fired;
            o.dead = st.dead;
            st = state{};
        });
        collector::force_collect(true);
        return o;
    }

    template<class L, bool Frames>
    outcome read_case(bool json_form, code k, holder h) {
        outcome o;
        off_frame([&] {
            root_of<L, Frames> r;
            fill(top_in<L, Frames>(r), h);
            const auto view = root_view<L, Frames>();
            const vector<byte> wire = protobuf::encode(r, view);
            const json doc = protobuf::to_json(r, view);
            const auto m = root_mapper<L, Frames>();
            left.at = nullptr;
            st = state{nullptr, act_for<L>(h), k, true, false, 0};
            try {
                if (json_form) {
                    auto got = protobuf::from_json<root_of<L, Frames>>(doc, m);
                    if (!got) {
                        o.other = true;
                        o.what = std::string(got.error().message().as_string_view());
                    }
                } else {
                    auto got = protobuf::decode<root_of<L, Frames>>(wire.as_span(), m);
                    if (!got) {
                        o.other = true;
                        o.what = std::string(got.error().message().as_string_view());
                    }
                }
            } catch (const std::invalid_argument& e) {
                o.other = true;
                o.what = e.what();
            } catch (const std::logic_error& e) {
                o.logic = true;
                o.what = e.what();
            } catch (const std::exception& e) {
                o.other = true;
                o.what = e.what();
            }
            o.fired = st.fired;
            o.dead = st.dead;
            st = state{};
        });
        collector::force_collect(true);
        return o;
    }

    // Where a kind of the program's code stands in a holder: a getter, a
    // setter, a value form and a getter's value need a view of the record,
    // which reaches no variant's alternative; a describe is the other
    // record's (leafd)
    bool applies(code k, holder h, bool writing) {
        if (k == code::value_dtor && !writing) {
            return false;   // a value the walk makes for a setter is the walk's
        }
        const bool viewed = k == code::accessor || k == code::value_form || k == code::value_dtor;
        return !(viewed && (h == holder::alternative || h == holder::alternative_up));
    }

    // What a case gives: the code ran and no destroyed record was given to
    // it; an emptied optional or a switched variant is the open value gone,
    // a std::logic_error naming the walk; a grown vector's element is found
    // where it lies now, and the walk goes on
    bool holds(const outcome& o, holder h, const char* walk) {
        if (!o.fired || o.dead != 0 || o.other) {
            return false;
        }
        if (h == holder::vector) {
            return !o.logic;
        }
        return o.logic && o.what.rfind(walk, 0) == 0 && o.what.find("gone") != std::string::npos;
    }

    const char* walk_name(bool writing, bool json_form) {
        return writing ? (json_form ? "protobuf::to_json" : "protobuf::encode") : (json_form ? "protobuf::from_json" : "protobuf::decode");
    }

    template<bool Frames>
    outcome run_case(bool writing, bool json_form, code k, holder h) {
        if (k == code::describe) {
            return writing ? write_case<leafd, Frames>(json_form, k, h) : read_case<leafd, Frames>(json_form, k, h);
        }
        return writing ? write_case<leaf, Frames>(json_form, k, h) : read_case<leaf, Frames>(json_form, k, h);
    }

    template<bool Frames>
    void each_case(bool writing, int& cases) {
        for (bool json_form : {false, true}) {
            for (code k : Codes) {
                for (holder h : Holders) {
                    if (!applies(k, h, writing)) {
                        continue;
                    }
                    ++cases;
                    const char* walk = walk_name(writing, json_form);
                    const std::string how = std::string(walk) + (Frames ? " frames " : " calls ") + name_of(k) + ", " + name_of(h);
                    EXPECT_EXIT(
                        {
                            const outcome o = run_case<Frames>(writing, json_form, k, h);
                            const bool held = holds(o, h, walk);
                            std::fprintf(stderr, "OPEN %s: fired %d dead %d logic %d other %d %s\n", how.c_str(), int(o.fired), o.dead, int(o.logic), int(o.other),
                                         o.what.c_str());
                            std::fflush(stderr);
                            std::_Exit(held ? 0 : 1);
                        },
                        ::testing::ExitedWithCode(0), "")
                        << how;
                }
            }
        }
    }

    // The record of containers by value, read: its holders an optional and a
    // variant's alternative, one level up and two (an element of a vector
    // being read is made apart by core, or found again by index); the
    // writers' iteration of a container its element's code destroys is
    // core's own, not these cases'
    constexpr code CCodes[] = {code::accessor, code::value_form, code::own_text, code::key_text, code::own_sequence, code::own_pointers, code::own_bytes, code::own_rbytes};
    constexpr holder CHolders[] = {holder::optional, holder::optional_up, holder::alternative, holder::alternative_up};

    template<bool Frames>
    outcome read_container_case(bool json_form, code k, holder h) {
        return read_case<leafc, Frames>(json_form, k, h);
    }

    template<bool Frames>
    void each_container_case(int& cases) {
        for (bool json_form : {false, true}) {
            for (code k : CCodes) {
                for (holder h : CHolders) {
                    if (!applies(k, h, false)) {
                        continue;
                    }
                    ++cases;
                    const char* walk = walk_name(false, json_form);
                    const std::string how = std::string(walk) + (Frames ? " frames " : " calls ") + "container by value, " + name_of(k) + ", " + name_of(h);
                    EXPECT_EXIT(
                        {
                            const outcome o = read_container_case<Frames>(json_form, k, h);
                            const bool held = holds(o, h, walk);
                            std::fprintf(stderr, "OPEN %s: fired %d dead %d logic %d other %d %s\n", how.c_str(), int(o.fired), o.dead, int(o.logic), int(o.other),
                                         o.what.c_str());
                            std::fflush(stderr);
                            std::_Exit(held ? 0 : 1);
                        },
                        ::testing::ExitedWithCode(0), "")
                        << how;
                }
            }
        }
    }
}

// The writers, encode and to_json, by calls (the top record the call's)
// and by frames (three records around it): 29 cases a walk each
TEST(ProtobufOpenValues, WritersFindTheOpenValueAgain) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    int cases = 0;
    pb_open::each_case<false>(true, cases);
    pb_open::each_case<true>(true, cases);
    EXPECT_EQ(cases, 116);
}

// The readers, decode and from_json, by calls and by frames: 26 cases a
// walk each
TEST(ProtobufOpenValues, ReadersFindTheOpenValueAgain) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    int cases = 0;
    pb_open::each_case<false>(false, cases);
    pb_open::each_case<true>(false, cases);
    EXPECT_EQ(cases, 104);
}

// A container by value in the record (a sequence of records, of a type's
// own text, of the program's own records, pointers or bytes, bytes with
// resize, a map, a value form's object): the program's code inside core's
// filling of it destroys it, and the readers throw inside core's callback,
// nothing written into it after: 28 cases a walk each, by calls and by
// frames
TEST(ProtobufOpenValues, ReadersFindAContainerByValueAgain) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    int cases = 0;
    pb_open::each_container_case<false>(cases);
    pb_open::each_container_case<true>(cases);
    EXPECT_EQ(cases, 112);
}

namespace pb_open_depth {
    // a chain whose every link holds the next through an optional's value
    // (anchored at every level) and a pointer: two messages a link
    struct node;
    struct hop {
        tracked_ptr<node> next;
        void describe(field_list& f);
    };
    struct node {
        int64_t v = 0;
        sgcl::optional<hop> o;

        void describe(field_list& f) {
            f.add("v", v).number(1);
            f.add("o", o).number(2);
        }
    };
    void hop::describe(field_list& f) {
        f.add("next", next).number(1);
    }

    // n links; the first is the outer message
    node chain(int n) {
        node top;
        top.v = 1;
        node* at = &top;
        for (int k = 1; k < n; ++k) {
            tracked_ptr<node> next = make_tracked<node>();
            next->v = k + 1;
            at->o.emplace();
            at->o->next = next;
            at = next.get();
        }
        return top;
    }

    int links(const node& n) {
        int count = 1;
        for (const node* at = &n; at->o && at->o->next; at = at->o->next.get()) {
            ++count;
        }
        return count;
    }

    // The control of the memory test: the same chain, the same messages
    // and wire, each link's hop held by a pointer instead of an optional's
    // value, so no level is anchored
    struct plain_node;
    struct plain_hop {
        tracked_ptr<plain_node> next;
        void describe(field_list& f);
    };
    struct plain_node {
        int64_t v = 0;
        tracked_ptr<plain_hop> o;

        void describe(field_list& f) {
            f.add("v", v).number(1);
            f.add("o", o).number(2);
        }
    };
    void plain_hop::describe(field_list& f) {
        f.add("next", next).number(1);
    }

    plain_node plain_chain(int n) {
        plain_node top;
        top.v = 1;
        plain_node* at = &top;
        for (int k = 1; k < n; ++k) {
            tracked_ptr<plain_node> next = make_tracked<plain_node>();
            next->v = k + 1;
            at->o = make_tracked<plain_hop>();
            at->o->next = next;
            at = next.get();
        }
        return top;
    }

    // The bound of what a link's anchor adds to a walk's memory, n links
    // against 4n: an anchor is 64 bytes (sgcl/encoding/detail/anchors.h,
    // its struct Anchor), the first eight inside the walk's object, the
    // deeper ones in blocks of 8, 16, 32 … anchors, each made when its first
    // level is reached and kept to the call's end, so the blocks for d
    // anchors hold fewer than 2d - 8 (the eight inside excluded). At 4n
    // they hold fewer than 8n - 8 anchors, at n at least n - 8: the excess
    // is under 7n · 64 bytes over the 3n links added, 64 · 7 / 3 = 149.3
    // bytes a link; the list of the blocks (a word a block, doubling) adds
    // less than 8 bytes a link at these sizes: 160 bytes a link
    constexpr double AnchorBytesALink = 160;

    // decode's anchored chain also lets go of each anchor by an act (its
    // Act, 64 bytes, in a std::vector of the call that doubles), which the
    // control's chain of pointers no longer matches since DESIGN 1609: a
    // call whose types reach no code of the program takes no hold on what a
    // pointer leads to, and so no act for it. The blocks for d acts hold
    // fewer than 4d (doubling from one), at least d: at 4n fewer than 16n,
    // at n at least n, the excess under 15n · 64 bytes over the 3n links
    // added: 320 bytes a link more for decode
    constexpr double ActBytesALink = 320;

    // A walk's plain memory (unmanaged: where the anchors' blocks lie) a
    // link, the chain anchored at every link against the control at the
    // same n: the difference is what the anchors cost, at most
    // AnchorBytesALink and more than nothing
    template<class Gen, class PlainGen, class F, class PlainF>
    void anchors_cost(const char* what, size_t n, Gen gen, PlainGen plain_gen, F f, PlainF plain_f, double bound = AnchorBytesALink) {
        const memory_linearity::Options o{.n = n, .peak_per_unit = 1e9, .allocated_per_unit = 1e9, .which = memory_linearity::memory::unmanaged};
        const memory_linearity::Result r = memory_linearity::measure(gen, f, o);
        const memory_linearity::Result c = memory_linearity::measure(plain_gen, plain_f, o);
        if (r.skipped || c.skipped) {
            GTEST_SKIP() << r.reason << c.reason;
        }
        const double peak = r.peak_per_unit - c.peak_per_unit;
        const double allocated = r.allocated_per_unit - c.allocated_per_unit;
        std::printf("%s: anchored %s control %s anchors a link: peak %.1f B, allocated %.1f B\n", what, r.describe().c_str(), c.describe().c_str(),
                    peak, allocated);
        EXPECT_TRUE(r.ok) << what << ": " << r.describe();
        EXPECT_TRUE(c.ok) << what << " (control): " << c.describe();
        EXPECT_GT(peak, 0) << what;
        EXPECT_LE(peak, bound) << what;
        EXPECT_GT(allocated, 0) << what;
        EXPECT_LE(allocated, bound) << what;
    }
}

// The four walks through a chain of optionals' values on a thread of 128 KB
// (RULES §7, the walks' frames and their anchors changed by DESIGN 1515):
// 50 links, 99 messages inside the outer one, within decode's and
// from_json's 100 and the writers' 128; each link's optional is anchored,
// the anchors in blocks of the call's own beyond the first eight
TEST(ProtobufOpenValues, AChainOfOptionalsOnASmallStack) {
    const pb_open_depth::node top = pb_open_depth::chain(50);
    ASSERT_EQ(pb_open_depth::links(top), 50);
    int read = 0;
    int from = 0;
    bool same_json = false;
    small_stack::on_stack([&] {
        const sgcl::vector<byte> wire = protobuf::encode(top);
        auto back = protobuf::decode<pb_open_depth::node>(wire.as_span());
        if (back) {
            read = pb_open_depth::links(*back);
        }
        const json j = protobuf::to_json(top);
        auto again = protobuf::from_json<pb_open_depth::node>(j);
        if (again) {
            from = pb_open_depth::links(*again);
            same_json = protobuf::to_json(*again) == j;
        }
    }, 128 * 1024);
    EXPECT_EQ(read, 50);
    EXPECT_EQ(from, 50);
    EXPECT_TRUE(same_json);
}

// The anchors' stack grows with the depth of the open values (RULES §7
// "Memory per unit", DESIGN 1515): each of the four walks through a chain of
// n links anchored at every link, against the same chain held by pointers
// alone, 12 links against 48 (95 messages within decode's and from_json's
// 100 and the writers' 128); the plain memory a link adds, the control's
// taken out, within the bound derived from an anchor's 64 bytes and the
// blocks' doubling (pb_open_depth::AnchorBytesALink; decode's with its
// acts, ActBytesALink). Measured: 85.8 B peak and 86.7 B allocated a link
// in encode, to_json and from_json: 12 anchors put 4 in a block of 8, 48 put
// 40 in blocks of 8, 16 and 32, (56 - 8) · 64 B over the 36 links added, and
// the list of the blocks; in decode 171.1 B and 257.3 B since DESIGN 1609,
// the control's chain of pointers taking no hold and no act, the anchored
// chain an act an anchor (127 - 31 acts' blocks of 64 B over the 36 links
// allocated). Run in Debug with the other memory tests of the walks (it
// counts plain memory, Release too)
TEST(ProtobufOpenValues, AnchorsMemoryIsLinearInTheDepth) {
    using namespace pb_open_depth;
    auto chain_of = [](size_t n) { return chain(int(n)); };
    auto plain_of = [](size_t n) { return plain_chain(int(n)); };
    anchors_cost("encode", 12, chain_of, plain_of, [](const node& c) { return protobuf::encode(c).size(); },
                 [](const plain_node& c) { return protobuf::encode(c).size(); });
    auto wire_of = [](size_t n) { return protobuf::encode(chain(int(n))); };
    auto plain_wire_of = [](size_t n) { return protobuf::encode(plain_chain(int(n))); };
    anchors_cost("decode", 12, wire_of, plain_wire_of, [](const sgcl::vector<byte>& w) { return protobuf::decode<node>(w.as_span()).has_value(); },
                 [](const sgcl::vector<byte>& w) { return protobuf::decode<plain_node>(w.as_span()).has_value(); }, AnchorBytesALink + ActBytesALink);
    anchors_cost("to_json", 12, chain_of, plain_of, [](const node& c) { return protobuf::to_json(c).is_object(); },
                 [](const plain_node& c) { return protobuf::to_json(c).is_object(); });
    auto json_of = [](size_t n) { return protobuf::to_json(chain(int(n))); };
    auto plain_json_of = [](size_t n) { return protobuf::to_json(plain_chain(int(n))); };
    anchors_cost("from_json", 12, json_of, plain_json_of, [](const json& j) { return protobuf::from_json<node>(j).has_value(); },
                 [](const json& j) { return protobuf::from_json<plain_node>(j).has_value(); });
}

namespace pb_open_bytes {
    using pb_open::Alive;

    // A bytes field of the program's own contiguous byte type with resize
    // (DESIGN 1515, round 4): where nothing the program's code can empty or
    // move holds it (a member, at any depth of records, of the call's value)
    // decode sets it at once, by its resize and one copy; in its own
    // optional or as a oneof's alternative, which its code may empty or
    // switch, the readers fill it a byte at a time (its clear, then its
    // push_back) and ask after each. Its resize and its push_back run the
    // case's change once, and are counted; every call on it once destroyed is
    // counted, data() included
    struct run_state {
        void (*act)() = nullptr;
        bool armed = false;
        bool fired = false;
        int dead = 0;
        int resizes = 0;
        int pushes = 0;
    };
    run_state rs;
    struct bmsg;
    bmsg* kept = nullptr;

    void fire() {
        if (rs.armed && rs.act && kept) {
            rs.armed = false;
            rs.fired = true;
            rs.act();
            collector::force_collect(true);
            collector::force_collect(true);
        }
    }

    struct crb {
        using value_type = std::byte;
        using iterator = std::byte*;
        using const_iterator = const std::byte*;

        std::byte buf[16] = {};
        size_t n = 0;
        uint64_t magic = Alive;

        crb() = default;
        crb(const crb& o) : n(o.n) {
            std::memcpy(buf, o.buf, sizeof(buf));
        }
        crb& operator=(const crb& o) {
            if (magic != Alive) {
                ++rs.dead;
                return *this;
            }
            n = o.n;
            std::memcpy(buf, o.buf, sizeof(buf));
            return *this;
        }
        ~crb() {
            *static_cast<volatile uint64_t*>(&magic) = 0xDEADull;
        }

        std::byte* begin() {
            return buf;
        }

        std::byte* end() {
            return buf + n;
        }

        const std::byte* begin() const {
            return buf;
        }

        const std::byte* end() const {
            return buf + n;
        }

        std::byte* data() {
            if (magic != Alive) {
                ++rs.dead;
            }
            return buf;
        }

        const std::byte* data() const {
            return buf;
        }

        size_t size() const {
            return n;
        }

        void resize(size_t k) {
            if (magic != Alive) {
                ++rs.dead;
                return;
            }
            ++rs.resizes;
            n = k < sizeof(buf) ? k : sizeof(buf);
            fire();
        }

        void push_back(std::byte x) {
            if (magic != Alive) {
                ++rs.dead;
                return;
            }
            ++rs.pushes;
            if (n < sizeof(buf)) {
                buf[n++] = x;
            }
            fire();   // after the byte is in
        }

        void clear() {
            if (magic != Alive) {
                ++rs.dead;
                return;
            }
            n = 0;
        }
    };
    static_assert(std::ranges::contiguous_range<crb>);

    // a record by value of the message, its bytes field the last
    struct inner {
        int64_t a = 0;
        crb b;
    };

    // The message read: its tag set first by a setter that keeps it; the
    // bytes field at the root, in a record by value, in its own optional, as
    // a oneof's alternative
    struct bmsg {
        int64_t k = 0;
        int64_t other = 0;
        inner in;
        sgcl::optional<crb> ob;
        sgcl::optional<sgcl::variant<int64_t, crb>> v;
        crb rb;
    };

    mapper<bmsg> bmsg_mapper() {
        const mapper<inner> im({
            {"a", &inner::a, {.number = 1}},
            {"b", &inner::b, {.number = 2}},
        });
        return mapper<bmsg>({
            {"k", [](bmsg& m, int64_t x) {
                 kept = &m;
                 m.k = x;
             },
             {.number = 1}},
            {"other", &bmsg::other, {.number = 2}},
            {"in", &bmsg::in, im, {.number = 3}},
            {"ob", &bmsg::ob, {.number = 4}},
            {"v", &bmsg::v, {.names = {"vn", "vb"}, .oneof = {5, 6}}},
            {"rb", &bmsg::rb, {.number = 7}},
        });
    }

    // The message written: the same numbers and names, its bytes a library
    // vector's
    struct winner {
        int64_t a = 0;
        sgcl::vector<std::byte> b;

        void describe(field_list& f) {
            f.add("a", a).number(1);
            f.add("b", b).number(2);
        }
    };

    struct wmsg {
        int64_t k = 0;
        int64_t other = 0;
        winner in;
        sgcl::optional<sgcl::vector<std::byte>> ob;
        sgcl::optional<sgcl::variant<int64_t, sgcl::vector<std::byte>>> v;
        sgcl::vector<std::byte> rb;

        void describe(field_list& f) {
            f.add("k", k).number(1);
            f.add("other", other).number(2);
            f.add("in", in).number(3);
            f.add("ob", ob).number(4);
            f.add("v", v).oneof({"vn", "vb"}, {5, 6});
            f.add("rb", rb).number(7);
        }
    };

    sgcl::vector<std::byte> abc() {
        sgcl::vector<std::byte> b;
        for (char c : {'A', 'B', 'C'}) {
            b.push_back(std::byte(c));
        }
        return b;
    }

    // Where the bytes stand and what the code at them changes: the root's
    // field (the code sets the field before it), a record's by value (the
    // code sets that record's other field), its own optional (emptied), a
    // oneof's alternative (switched)
    enum class place : uint8_t { root, record, own_optional, alternative };

    struct result {
        bool fired = false;
        bool logic = false;
        bool other = false;
        bool ok = false;
        int dead = 0;
        int resizes = 0;
        int pushes = 0;
        int64_t other_field = 0;
        int64_t a = 0;
        std::string rb;
        std::string in_b;
        std::string what;
    };

    SGCL_NOINLINE result read_at(bool json_form, place at) {
        result r;
        off_frame([&] {
            wmsg w;
            w.k = 1;
            w.other = 5;
            w.in.a = 3;
            switch (at) {
                case place::root: w.rb = abc(); break;
                case place::record: w.in.b = abc(); break;
                case place::own_optional: w.ob = abc(); break;
                default: w.v = sgcl::variant<int64_t, sgcl::vector<std::byte>>(abc()); break;
            }
            const vector<byte> wire = protobuf::encode(w);
            const json doc = protobuf::to_json(w);
            const mapper<bmsg> m = bmsg_mapper();
            rs = run_state{};
            rs.armed = true;
            switch (at) {
                case place::root: rs.act = [] { kept->other = -1; }; break;
                case place::record: rs.act = [] { kept->in.a = -1; }; break;
                case place::own_optional: rs.act = [] { kept->ob.reset(); }; break;
                default: rs.act = [] { kept->v = sgcl::variant<int64_t, crb>(int64_t(9)); }; break;
            }
            kept = nullptr;
            try {
                auto got = json_form ? protobuf::from_json<bmsg>(doc, m) : protobuf::decode<bmsg>(wire.as_span(), m);
                r.ok = got.has_value();
                if (!got) {
                    r.other = true;
                    r.what = std::string(got.error().message().as_string_view());
                } else {
                    r.other_field = got->other;
                    r.a = got->in.a;
                    r.rb.assign(reinterpret_cast<const char*>(got->rb.buf), got->rb.n);
                    r.in_b.assign(reinterpret_cast<const char*>(got->in.b.buf), got->in.b.n);
                }
            } catch (const std::logic_error& e) {
                r.logic = true;
                r.what = e.what();
            }
            r.fired = rs.fired;
            r.dead = rs.dead;
            r.resizes = rs.resizes;
            r.pushes = rs.pushes;
            rs = run_state{};
            kept = nullptr;
        });
        collector::force_collect(true);
        return r;
    }
}

// A bytes field of the program's own type with resize, read by decode and
// from_json. Where no optional's value or oneof's alternative holds it (the
// message's own field, a record's by value) decode sets it at once: its
// resize once, no push_back, the program's code at the resize free to change
// the message around it, which stands; from_json fills it a byte at a time
// from the base64 it decodes, as before. In its own optional or as a oneof's
// alternative, which the code at it empties or switches, both readers fill
// it a byte at a time and throw after its first push_back, nothing called on
// it after (dead 0). On round 3 (f5c25263f) such a value, which opens no
// frame, was anchored to nothing: the readers went on pushing into the
// destroyed sequence (dead 2) and returned a value; and decode filled the
// message's own field a byte at a time (DESIGN 1515, round 4). Since package
// 1564 decode sets the type at once wherever it lies, through core's
// assign_bytes_checked: its resize, then the reader's test of the places it
// stands in before core reads data() (DESIGN 1564); in an optional or an
// alternative the code at the resize emptied, decode throws after that one
// resize, nothing called on the type after it
TEST(ProtobufOpenValues, ABytesFieldOfTheProgramsOwnTypeIsSetAtOnceAndItsPlacesTested) {
    using pb_open_bytes::place;
    for (bool json_form : {false, true}) {
        for (place at : {place::root, place::record, place::own_optional, place::alternative}) {
            const pb_open_bytes::result r = pb_open_bytes::read_at(json_form, at);
            const char* walk = json_form ? "protobuf::from_json" : "protobuf::decode";
            std::printf("%s, bytes of the program's own type at %d: fired %d logic %d other %d ok %d dead %d resizes %d push_backs %d %s\n", walk, int(at),
                        int(r.fired), int(r.logic), int(r.other), int(r.ok), r.dead, r.resizes, r.pushes, r.what.c_str());
            EXPECT_TRUE(r.fired) << walk << " " << int(at);
            EXPECT_EQ(r.dead, 0) << walk << " " << int(at) << ": a call on the destroyed sequence";
            if (at == place::root || at == place::record) {
                EXPECT_TRUE(r.ok) << walk << " " << int(at) << " " << r.what;
                EXPECT_FALSE(r.logic) << r.what;
                EXPECT_EQ(at == place::root ? r.rb : r.in_b, "ABC") << walk << " " << int(at);
                if (at == place::root) {
                    EXPECT_EQ(r.other_field, -1) << walk << ": the code at the bytes changed the field before";
                } else {
                    EXPECT_EQ(r.a, -1) << walk << ": the code at the bytes changed the record's field before";
                }
                if (json_form) {
                    EXPECT_EQ(r.resizes, 0) << "from_json: a byte at a time";
                    EXPECT_EQ(r.pushes, 3) << "from_json: a byte at a time";
                } else {
                    EXPECT_EQ(r.resizes, 1) << "decode: set at once";
                    EXPECT_EQ(r.pushes, 0) << "decode: set at once";
                }
            } else {
                EXPECT_TRUE(r.logic) << walk << " " << int(at) << " " << r.what;
                EXPECT_EQ(r.what.rfind(walk, 0), 0u) << r.what;
                EXPECT_NE(r.what.find("gone"), std::string::npos) << r.what;
                if (json_form) {
                    EXPECT_EQ(r.resizes, 0) << walk << " " << int(at) << ": never through the resize";
                    EXPECT_EQ(r.pushes, 1) << walk << " " << int(at) << ": the throw after the first push_back";
                } else {
                    EXPECT_EQ(r.resizes, 1) << walk << " " << int(at) << ": the throw after its one resize";
                    EXPECT_EQ(r.pushes, 0) << walk << " " << int(at) << ": never a byte at a time";
                }
            }
        }
    }
}

namespace pb_open_wbytes {
    using pb_open::Alive;

    // A bytes value of the program's own contiguous byte type written by
    // encode and to_json (DESIGN 1515, round 5): its size() and its data()
    // are the program's code, which here runs the case's change once at the
    // call the case names and collects; every read of it once destroyed is
    // counted. Core reads the bytes of such a type with resize through its
    // data() (ValueOps::byte_data), of one without resize through its
    // iteration (its begin(), inside core's for_each)
    enum class at : uint8_t { size, data, begin };

    struct wstate {
        void (*act)() = nullptr;
        at where = at::size;
        bool armed = false;
        bool fired = false;
        int dead = 0;
    };
    wstate ws;

    void wfire(at a) {
        if (ws.armed && ws.act && ws.where == a) {
            ws.armed = false;
            ws.fired = true;
            ws.act();
            collector::force_collect(true);
            collector::force_collect(true);
        }
    }

    template<bool Resize>
    struct wbt {
        using value_type = std::byte;
        using iterator = std::byte*;
        using const_iterator = const std::byte*;

        std::byte buf[16] = {};
        size_t n = 0;
        uint64_t magic = Alive;

        wbt() = default;
        wbt(const wbt& o) : n(o.n) {
            std::memcpy(buf, o.buf, sizeof(buf));
        }
        wbt& operator=(const wbt& o) {
            n = o.n;
            std::memcpy(buf, o.buf, sizeof(buf));
            return *this;
        }
        ~wbt() {
            *static_cast<volatile uint64_t*>(&magic) = 0xDEADull;
        }
        // a read of it: counted when it is destroyed, else the change at a
        void touch(at a) const {
            if (magic != Alive) {
                ++ws.dead;
                return;
            }
            wfire(a);
        }
        void check() const {
            if (magic != Alive) {
                ++ws.dead;
            }
        }
        std::byte* begin() {
            touch(at::begin);
            return buf;
        }
        std::byte* end() {
            check();
            return buf + n;
        }
        const std::byte* begin() const {
            touch(at::begin);
            return buf;
        }
        const std::byte* end() const {
            check();
            return buf + n;
        }
        std::byte* data() {
            touch(at::data);
            return buf;
        }
        const std::byte* data() const {
            touch(at::data);
            return buf;
        }
        size_t size() const {
            touch(at::size);
            return n;
        }
        void resize(size_t k) requires Resize {
            n = k < sizeof(buf) ? k : sizeof(buf);
        }
        void push_back(std::byte x) {
            if (n < sizeof(buf)) {
                buf[n++] = x;
            }
        }
        void clear() {
            n = 0;
        }
    };
    using wb = wbt<true>;     // with resize: its count and its data()
    using wbn = wbt<false>;   // without: its count and its iteration
    static_assert(std::ranges::contiguous_range<wb>);
    static_assert(std::ranges::contiguous_range<wbn>);

    template<class B>
    void put_abc(B& b) {
        for (char c : {'A', 'B', 'C'}) {
            b.push_back(std::byte(c));
        }
    }

    template<class B>
    struct wrec {
        int64_t a = 0;
        B b;

        void describe(field_list& f) {
            f.add("a", a).number(1);
            f.add("b", b).number(2);
        }
    };

    // The message written: the bytes in its own optional, as a oneof's
    // alternative, in a record that is a vector's element, or the
    // message's own field
    template<class B>
    struct wm {
        int64_t k = 0;
        sgcl::optional<B> ob;
        sgcl::optional<sgcl::variant<int64_t, B>> v;
        sgcl::vector<wrec<B>> list;
        B rb;

        void describe(field_list& f) {
            f.add("k", k).number(1);
            f.add("ob", ob).number(2);
            f.add("v", v).oneof({"vn", "vb"}, {3, 4});
            f.add("list", list).number(5);
            f.add("rb", rb).number(6);
        }
    };

    // The message's own field read back by the library's types
    struct back {
        int64_t k = 0;
        sgcl::vector<std::byte> rb;

        void describe(field_list& f) {
            f.add("k", k).number(1);
            f.add("rb", rb).number(6);
        }
    };

    void* kept = nullptr;

    enum class place : uint8_t { own_optional, alternative, element, root };

    const char* name_of(place p) {
        switch (p) {
            case place::own_optional: return "its own optional emptied";
            case place::alternative: return "the oneof switched";
            case place::element: return "the vector cleared";
            default: return "the message's field, another field changed";
        }
    }

    struct result {
        bool fired = false;
        bool logic = false;
        int dead = 0;
        int64_t k = 0;
        std::string rb;
        std::string what;
    };

    template<class B>
    SGCL_NOINLINE result write_at(bool json_form, place p, at a) {
        result r;
        off_frame([&] {
            wm<B> w;
            w.k = 1;
            switch (p) {
                case place::own_optional:
                    w.ob.emplace();
                    put_abc(*w.ob);
                    break;
                case place::alternative:
                    w.v.emplace();
                    w.v->template emplace<1>();
                    put_abc(sgcl::get<1>(*w.v));
                    break;
                case place::element:
                    w.list.push_back(wrec<B>{});
                    w.list[0].a = 2;
                    put_abc(w.list[0].b);
                    break;
                default:
                    put_abc(w.rb);
                    break;
            }
            kept = &w;
            ws = wstate{};
            ws.where = a;
            switch (p) {
                case place::own_optional: ws.act = [] { static_cast<wm<B>*>(kept)->ob.reset(); }; break;
                case place::alternative: ws.act = [] { static_cast<wm<B>*>(kept)->v->template emplace<0>(int64_t(7)); }; break;
                case place::element: ws.act = [] { static_cast<wm<B>*>(kept)->list.clear(); }; break;
                default: ws.act = [] { static_cast<wm<B>*>(kept)->k = -1; }; break;
            }
            ws.armed = true;
            try {
                if (json_form) {
                    const json j = protobuf::to_json(w);
                    ws.armed = false;
                    auto got = protobuf::from_json<back>(j);
                    if (got) {
                        r.k = got->k;
                        r.rb.assign(reinterpret_cast<const char*>(got->rb.data()), got->rb.size());
                    }
                } else {
                    const vector<byte> wire = protobuf::encode(w);
                    ws.armed = false;
                    auto got = protobuf::decode<back>(wire.as_span());
                    if (got) {
                        r.k = got->k;
                        r.rb.assign(reinterpret_cast<const char*>(got->rb.data()), got->rb.size());
                    }
                }
            } catch (const std::logic_error& e) {
                r.logic = true;
                r.what = e.what();
            }
            r.fired = ws.fired;
            r.dead = ws.dead;
            ws = wstate{};
            kept = nullptr;
        });
        collector::force_collect(true);
        return r;
    }
}

// A bytes value of the program's own type written by encode and to_json: its
// size() and its data() (its begin(), for a type without resize, whose bytes
// core reads through its iteration) are the program's code.
// In its own optional, as a oneof's alternative or in a vector's element,
// which that code empties, switches or clears, the writers find the place
// again after each call and throw, nothing of the destroyed value read after
// (dead 0): after its size(), and, for a type with resize, after its data();
// the message's own field, around which the code changes another field, is
// written whole, its bytes as they are. On round 4 (6b0354538) encode called
// the destroyed value's data() or begin() after the size() that destroyed it
// (dead 1 to 3) and wrote its bytes, in its own optional, as an alternative
// and in the vector's element, and after a data() that destroyed it read its
// block with no word; to_json, which took the bytes through the type's
// iteration and never called data(), threw for the vector's element alone and
// wrote the optional's and the alternative's bytes with their holder gone
// (DESIGN 1515, round 5)
TEST(ProtobufOpenValues, WritersReadABytesValueOfTheProgramsOwnTypeAgainAfterItsCode) {
    using pb_open_wbytes::at;
    using pb_open_wbytes::place;
    int cases = 0;
    auto expect = [&](bool json_form, place p, at a, bool by_data, const pb_open_wbytes::result& r) {
        ++cases;
        const char* walk = json_form ? "protobuf::to_json" : "protobuf::encode";
        const char* call = a == at::size ? "size()" : a == at::data ? "data()" : "begin()";
        std::printf("%s, bytes of the program's own type (%s), code at %s, %s: fired %d logic %d dead %d %s\n", walk, by_data ? "data()" : "its iteration", call,
                    pb_open_wbytes::name_of(p), int(r.fired), int(r.logic), r.dead, r.what.c_str());
        EXPECT_TRUE(r.fired) << walk << " " << call << " " << pb_open_wbytes::name_of(p);
        EXPECT_EQ(r.dead, 0) << walk << " " << call << " " << pb_open_wbytes::name_of(p) << ": a read of the destroyed bytes";
        if (p == place::root) {
            EXPECT_FALSE(r.logic) << walk << " " << r.what;
            EXPECT_EQ(r.rb, "ABC") << walk << " " << call;
            EXPECT_EQ(r.k, 1) << walk << ": the field before written as it was";
        } else {
            EXPECT_TRUE(r.logic) << walk << " " << call << " " << pb_open_wbytes::name_of(p);
            EXPECT_EQ(r.what.rfind(walk, 0), 0u) << r.what;
            EXPECT_NE(r.what.find("gone"), std::string::npos) << r.what;
        }
    };
    for (bool json_form : {false, true}) {
        for (place p : {place::own_optional, place::alternative, place::element, place::root}) {
            expect(json_form, p, at::size, true, pb_open_wbytes::write_at<pb_open_wbytes::wb>(json_form, p, at::size));
            expect(json_form, p, at::data, true, pb_open_wbytes::write_at<pb_open_wbytes::wb>(json_form, p, at::data));
            expect(json_form, p, at::size, false, pb_open_wbytes::write_at<pb_open_wbytes::wbn>(json_form, p, at::size));
        }
    }
    EXPECT_EQ(cases, 24);
}
