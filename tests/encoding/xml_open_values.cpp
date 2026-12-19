//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The open value of xml's typed walks (package 1515). A record being
// written or read field by field lies in its holder: an optional's value, a
// vector's element. The program's code a walk runs between its fields (a
// getter or a setter, a value form, a type's own text, a describe run on
// each object, a sequence of the program's, a getter's value destroyed after
// the walk's callback) may empty that holder, one level up or two, or move
// the vector's element. A walk then finds the value again after that code:
// gone (an optional emptied, an element past the count) it throws
// std::logic_error naming the walk (DESIGN 1514); moved (the vector grown)
// it goes on where the value lies now. Never a field read from or written
// into the destroyed value, never a silent end. xml has no form for a
// variant nor for a map (unsupported_value), so no alternative is open and
// no map key's text runs.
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
#include <sgcl/core/mapper.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/detail/typed_walks.h>
#include <sgcl/encoding/xml.h>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

using namespace sgcl;
using namespace sgcl::encoding;

namespace xml_open {
    constexpr uint64_t Alive = 0xA11CEA11CEull;

    // The hook of encoding/detail/typed_walks.h for a scope: the typed
    // walks by frames from their first level (true), or by calls for their
    // first 32 levels (false)
    struct walks_by_frames {
        bool was;
        explicit walks_by_frames(bool on) : was(encoding::detail::typed_walks_by_frames) {
            encoding::detail::typed_walks_by_frames = on;
        }
        ~walks_by_frames() {
            encoding::detail::typed_walks_by_frames = was;
        }
        walks_by_frames(const walks_by_frames&) = delete;
        walks_by_frames& operator=(const walks_by_frames&) = delete;
    };

    // The program's code at the open value: a getter (writing) or a setter
    // (reading), a value form, a type's own text, a describe run on each
    // object, a sequence of the program's (its begin(), size(),
    // push_back()), a getter's value destroyed after the walk's callback
    // (own_pointers: a sequence of pointers of the program's, read in a
    // record of containers by value alone)
    enum class code : uint8_t { accessor, value_form, own_text, describe, own_sequence, value_dtor, own_pointers };
    constexpr code Codes[] = {code::accessor, code::value_form, code::own_text, code::describe, code::own_sequence, code::value_dtor};

    // What that code does: empties the optional the record lies in, the
    // optional of the record that holds that optional, or grows the vector
    // the record is an element of
    enum class holder : uint8_t { optional, optional_up, vector };
    constexpr holder Holders[] = {holder::optional, holder::optional_up, holder::vector};

    const char* name_of(code k) {
        switch (k) {
            case code::accessor: return "accessor";
            case code::value_form: return "value form";
            case code::own_text: return "own text";
            case code::describe: return "describe";
            case code::own_sequence: return "own sequence";
            case code::own_pointers: return "own sequence of pointers";
            default: return "getter's value destroyed";
        }
    }

    const char* name_of(holder h) {
        switch (h) {
            case holder::optional: return "optional emptied";
            case holder::optional_up: return "optional two up emptied";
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
            f.add("v", v);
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

    // The sequence lies in an object a pointer leads to (held by the
    // walks): its code changes the record that points to it, not itself,
    // whose iteration is core's (DESIGN 1510)
    struct sbox {
        own_seq s;

        void describe(field_list& f) {
            f.add("s", s);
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
            f.add("a", a);
            f.add("b", b);
        }
    };

    // --- containers by value in the open record (round 1) ---
    //
    // Core fills a container inside one call of its own: it reads each
    // element into a place of its own (the element's setters, a type's
    // from_text run there) and adds it to the container. The program's code
    // there may destroy the container, with the record it lies in; the walk
    // then throws inside core's callback, before core's next write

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
    };

    // An element record: its setter (through the mapper) the program's code
    struct rel {
        int64_t a = 0;

        void describe(field_list& f) {
            f.add("a", a);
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

    // The record holding its containers by value: each kind of the
    // program's code at one of them (accessor: an element's setter;
    // own_text: an element's from_text; own_sequence: the sequence's
    // push_back; own_pointers: the push_back of a sequence of pointers;
    // value_form: the value's from_text, before core calls the form's
    // setter)
    struct leafc {
        int64_t a = 0;
        sgcl::vector<rel> rs;
        vfc c;
        sgcl::vector<tt_t> ts;
        own_rseq ps;
        own_pseq pp;
        int64_t b = 0;
    };

    // The bytes a destroyed record left in its holder, kept right after the
    // program's code destroyed it and compared when the top record goes: a
    // write into the destroyed record (core's add_element) changes them
    struct left_bytes {
        const void* at = nullptr;
        size_t size = 0;
        unsigned char bytes[256];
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
            f.add("o", o);
            f.add("after", after);
        }
    };

    template<class L>
    struct top {
        int64_t tag = 0;
        sgcl::optional<L> o;
        sgcl::optional<mid<L>> m;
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
            f.add("tag", tag);
            f.add("o", o);
            f.add("m", m);
            f.add("l", l);
            f.add("tail", tail);
        }
    };

    template<class L>
    L make_leaf(int64_t base) {
        L x;
        x.a = base + 1;
        x.b = base + 7;
        if constexpr (std::is_same_v<L, leaf>) {
            x.c.v = base + 2;
            x.t.v = base + 3;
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
            }
            x.c.v = base + 2;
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
            default:
                t.l.push_back(make_leaf<L>(500));
                t.l.push_back(make_leaf<L>(600));
                break;
        }
    }

    template<class L, holder H>
    void act(void* p) {
        top<L>& t = *static_cast<top<L>*>(p);
        const void* at = nullptr;
        if constexpr (std::is_same_v<L, leafc> && H == holder::optional) {
            at = &*t.o;
        } else if constexpr (std::is_same_v<L, leafc> && H == holder::optional_up) {
            at = &*t.m->o;
        }
        if constexpr (H == holder::optional) {
            t.o.reset();
        } else if constexpr (H == holder::optional_up) {
            t.m.reset();
        } else {
            // the buffer moved: every element destroyed in the old one
            for (int k = 0; k < 4096; ++k) {
                t.l.push_back(L());
            }
        }
        if (at) {
            left.at = at;
            left.size = sizeof(L);
            std::memcpy(left.bytes, at, sizeof(L));
        }
    }

    template<class L>
    void (*act_for(holder h))(void*) {
        switch (h) {
            case holder::optional: return &act<L, holder::optional>;
            case holder::optional_up: return &act<L, holder::optional_up>;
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
             }},
            {"c", &leaf::c, vf},
            {"t", &leaf::t},
            {"sp", &leaf::sp},
            {"d", [](const leaf& l) { return dt_t(l.d.v, true); }},
            {"b", [](const leaf& l) {
                 look(l);
                 return l.b;
             }},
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
             }},
            {"c", &leaf::c, vf},
            {"t", &leaf::t},
            {"sp", &leaf::sp},
            {"d", &leaf::d},
            {"b", [](leaf& l, int64_t v) {
                 look(l);
                 l.b = v;
             }},
        });
    }

    mapper_view<leafc> leafc_view() {
        const mapper_view<vfc> vf([](const vfc& x) { return vt_t{x.v}; });
        return mapper_view<leafc>({
            {"a", &leafc::a},
            {"rs", &leafc::rs},
            {"c", &leafc::c, vf},
            {"ts", &leafc::ts},
            {"ps", &leafc::ps},
            {"pp", &leafc::pp},
            {"b", &leafc::b},
        });
    }

    mapper<leafc> leafc_mapper() {
        const mapper<rel> rm({{"a", [](rel& e, int64_t v) {
                                   e.a = v;
                                   fire(code::accessor);
                               }}});
        const mapper<vfc> vf([](vfc& x, vt_t v) {
            if (x.magic != Alive) {
                ++st.dead;
                return;
            }
            x.v = v.v;
        });
        return mapper<leafc>({
            {"a", &leafc::a},
            {"rs", &leafc::rs, rm},
            {"c", &leafc::c, vf},
            {"ts", &leafc::ts},
            {"ps", &leafc::ps},
            {"pp", &leafc::pp},
            {"b", &leafc::b},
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
                {"o", &mid<L>::o, lv},
                {"after", &mid<L>::after},
            });
            return mapper_view<top<L>>({
                {"tag", &top<L>::tag},
                {"o", &top<L>::o, lv},
                {"m", &top<L>::m, mv},
                {"l", &top<L>::l, lv},
                {"tail", &top<L>::tail},
            });
        } else {
            return mapper_view<top<L>>({
                {"tag", &top<L>::tag},
                {"o", &top<L>::o},
                {"m", &top<L>::m},
                {"l", &top<L>::l},
                {"tail", &top<L>::tail},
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
                {"o", &mid<L>::o, lm},
                {"after", &mid<L>::after},
            });
            return mapper<top<L>>({
                {"tag", tag},
                {"o", &top<L>::o, lm},
                {"m", &top<L>::m, mm},
                {"l", &top<L>::l, lm},
                {"tail", &top<L>::tail},
            });
        } else {
            return mapper<top<L>>({
                {"tag", tag},
                {"o", &top<L>::o},
                {"m", &top<L>::m},
                {"l", &top<L>::l},
                {"tail", &top<L>::tail},
            });
        }
    }

    // --- the cases ---

    struct outcome {
        bool fired = false;
        bool logic = false;    // std::logic_error
        bool other = false;    // any other exception, or a refusal
        int dead = 0;
        std::string what;
    };

    template<class L>
    outcome write_case(code k, holder h) {
        outcome o;
        off_frame([&] {
            top<L> t;
            fill(t, h);
            const auto view = top_view<L>();
            st = state{&t, act_for<L>(h), k, true, false, 0};
            try {
                auto r = xml::stringify("top", t, view);
                if (!r) {
                    o.other = true;
                    o.what = std::string(r.error().message().as_string_view());
                }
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

    template<class L>
    outcome read_case(code k, holder h) {
        outcome o;
        off_frame([&] {
            top<L> t;
            fill(t, h);
            const string text = value_of(xml::stringify("top", t, top_view<L>()));
            const auto m = top_mapper<L>();
            left.at = nullptr;
            st = state{nullptr, act_for<L>(h), k, true, false, 0};
            try {
                auto got = xml::parse<top<L>>(text.as_string_view(), m);
                if (!got) {
                    o.other = true;
                    o.what = std::string(got.error().message().as_string_view());
                }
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

    outcome run_case(bool writing, code k, holder h) {
        if (k == code::describe) {
            return writing ? write_case<leafd>(k, h) : read_case<leafd>(k, h);
        }
        return writing ? write_case<leaf>(k, h) : read_case<leaf>(k, h);
    }

    // What a case gives: the code ran and no destroyed record was given to
    // it; an emptied optional is the open value gone, a std::logic_error
    // naming the walk; a grown vector's element is found where it lies now,
    // and the walk goes on
    bool holds(const outcome& o, holder h, const char* walk) {
        if (!o.fired || o.dead != 0 || o.other) {
            return false;
        }
        if (h == holder::vector) {
            return !o.logic;
        }
        return o.logic && o.what.rfind(walk, 0) == 0 && o.what.find("gone") != std::string::npos;
    }

    void each_case(bool writing, int& cases) {
        for (bool frames : {false, true}) {
            for (code k : Codes) {
                if (k == code::value_dtor && !writing) {
                    continue;   // a value the walk makes for a setter is the walk's
                }
                for (holder h : Holders) {
                    ++cases;
                    const char* walk = writing ? "xml::stringify" : "xml::parse";
                    const std::string how = std::string(walk) + (frames ? " frames " : " calls ") + name_of(k) + ", " + name_of(h);
                    EXPECT_EXIT(
                        {
                            walks_by_frames hook(frames);
                            const outcome o = run_case(writing, k, h);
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

    // The record of containers by value, read: its holders an optional, one
    // level up and two (an element of a vector being read is made apart by
    // core, or found again by index); the writer's iteration of a container
    // its element's code destroys is core's own, not these cases'
    constexpr code CCodes[] = {code::accessor, code::value_form, code::own_text, code::own_sequence, code::own_pointers};
    constexpr holder CHolders[] = {holder::optional, holder::optional_up};

    void each_container_case(int& cases) {
        for (bool frames : {false, true}) {
            for (code k : CCodes) {
                for (holder h : CHolders) {
                    ++cases;
                    const char* walk = "xml::parse";
                    const std::string how = std::string(walk) + (frames ? " frames " : " calls ") + "container by value, " + name_of(k) + ", " + name_of(h);
                    EXPECT_EXIT(
                        {
                            walks_by_frames hook(frames);
                            const outcome o = read_case<leafc>(k, h);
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

// The writer, by calls and by frames from the first level: 18 cases each
TEST(XmlOpenValues, WriterFindsTheOpenValueAgain) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    int cases = 0;
    xml_open::each_case(true, cases);
    EXPECT_EQ(cases, 36);
}

// The reader, by calls and by frames from the first level: 15 cases each
TEST(XmlOpenValues, ReaderFindsTheOpenValueAgain) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    int cases = 0;
    xml_open::each_case(false, cases);
    EXPECT_EQ(cases, 30);
}

// A container by value in the record (a sequence of records, of a type's
// own text, of the program's own records or pointers, a value form's
// object): the program's code inside core's filling of it destroys it, and
// the reader throws inside core's callback, nothing written into it after:
// 10 cases by calls, 10 by frames
TEST(XmlOpenValues, ReaderFindsAContainerByValueAgain) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    int cases = 0;
    xml_open::each_container_case(cases);
    EXPECT_EQ(cases, 20);
}

namespace xml_open_depth {
    // a chain whose every link holds the next through an optional's value
    // (anchored at every level) and a pointer: two elements a link
    struct node;
    struct hop {
        tracked_ptr<node> next;
        void describe(field_list& f);
    };
    struct node {
        int64_t v = 0;
        sgcl::optional<hop> o;

        void describe(field_list& f) {
            f.add("v", v);
            f.add("o", o);
        }
    };
    void hop::describe(field_list& f) {
        f.add("next", next);
    }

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

    // The control of the memory test: the same chain and the same text,
    // each link's hop held by a pointer instead of an optional's value, so
    // no level is anchored
    struct plain_node;
    struct plain_hop {
        tracked_ptr<plain_node> next;
        void describe(field_list& f);
    };
    struct plain_node {
        int64_t v = 0;
        tracked_ptr<plain_hop> o;

        void describe(field_list& f) {
            f.add("v", v);
            f.add("o", o);
        }
    };
    void plain_hop::describe(field_list& f) {
        f.add("next", next);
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
    // less than 8 bytes a link at these sizes: 160 bytes a link. The writer anchors nothing
    // (an optional's value is a spot on the walk's own stack or frame): its
    // difference is at most the same bound, at least nothing
    constexpr double AnchorBytesALink = 160;

    // A walk's plain memory (unmanaged: where the anchors' blocks lie) a
    // link, the chain anchored at every link against the control at the
    // same n: the difference is what the anchors cost. The walk's own
    // growth is checked (x6 at most for 4n) by frames from the first level
    // alone: by calls the frames begin at level 32, so 25 links (50 levels)
    // hold a few frames and 100 links many, x9 for the walk itself, alike
    // in the control (the walks' own memory tests measure it)
    template<class Gen, class PlainGen, class F, class PlainF>
    void anchors_cost(const char* what, bool anchored, bool frames, size_t n, Gen gen, PlainGen plain_gen, F f, PlainF plain_f) {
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
        if (frames) {
            EXPECT_TRUE(r.ok) << what << ": " << r.describe();
            EXPECT_TRUE(c.ok) << what << " (control): " << c.describe();
        }
        if (anchored) {
            EXPECT_GT(peak, 0) << what;
            EXPECT_GT(allocated, 0) << what;
        }
        EXPECT_LE(peak, AnchorBytesALink) << what;
        EXPECT_LE(allocated, AnchorBytesALink) << what;
    }
}

// xml's typed walks through a chain of optionals' values on a thread of 128
// KB (RULES §7, the frames and their anchors changed by DESIGN 1515): 250
// links, 500 elements deep with their v (within the 512), by calls for the
// first 32 levels and frames below, and by frames from the first level;
// each link's optional anchored, the anchors in blocks of the call's own
// beyond the first eight
TEST(XmlOpenValues, AChainOfOptionalsOnASmallStack) {
    const xml_open_depth::node top = xml_open_depth::chain(250);
    ASSERT_EQ(xml_open_depth::links(top), 250);
    for (bool frames : {false, true}) {
        xml_open::walks_by_frames hook(frames);
        size_t written = 0;
        int read = 0;
        small_stack::on_stack([&] {
            auto text = xml::stringify("n", top);
            if (!text) {
                return;
            }
            written = text->size();
            auto back = xml::parse<xml_open_depth::node>(text->as_string_view());
            if (back) {
                read = xml_open_depth::links(*back);
            }
        }, 128 * 1024);
        EXPECT_GT(written, 0u) << frames;
        EXPECT_EQ(read, 250) << frames;
    }
}

// The anchors' stack grows with the depth of the open values (RULES §7
// "Memory per unit", DESIGN 1515): the reader (as<T> from a tree made
// before) and the writer through a chain of n links anchored at every link,
// against the same chain held by pointers alone, 25 links against 100 (200
// elements and their v within the 512), by calls for the first 32 levels and
// by frames from the first level; the plain memory a link adds, the
// control's taken out, within the bound derived from an anchor's 64 bytes
// and the blocks' doubling (xml_open_depth::AnchorBytesALink). Measured:
// the reader 82.1 B peak and 82.3 B allocated a link (25 anchors: 17 in
// blocks of 8, 16; 100: 92 in blocks of 8, 16, 32, 64), (120 - 24) · 64 B
// over 75 links and the list of the blocks; the writer 0. Run in Debug with
// the other memory tests of the walks (it counts plain memory, Release too)
TEST(XmlOpenValues, AnchorsMemoryIsLinearInTheDepth) {
    using namespace xml_open_depth;
    for (bool frames : {false, true}) {
        xml_open::walks_by_frames hook(frames);
        auto tree_of = [](size_t n) {
            auto t = xml::from("n", chain(int(n)));
            return t ? *t : xml();
        };
        anchors_cost(frames ? "as<T> by frames" : "as<T> by calls", true, frames, 25, tree_of, tree_of,
                     [](const xml& x) { return x.as<node>().has_value(); }, [](const xml& x) { return x.as<plain_node>().has_value(); });
        auto chain_of = [](size_t n) { return chain(int(n)); };
        auto plain_of = [](size_t n) { return plain_chain(int(n)); };
        anchors_cost(frames ? "stringify by frames" : "stringify by calls", false, frames, 25, chain_of, plain_of,
                     [](const node& c) { return xml::stringify("n", c).has_value(); },
                     [](const plain_node& c) { return xml::stringify("n", c).has_value(); });
    }
}
