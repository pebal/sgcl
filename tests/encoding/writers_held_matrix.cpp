//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The typed writers' own walks of a library node container's elements
// across the program's code (package 1576), writer by container by what the
// code does: json::stringify, cbor::encode, protobuf::encode,
// avro::encode, protobuf::to_json and xml::stringify over a list, a sorted
// set, a hashed set, a sorted map and a hashed map (xml: the list and the
// sets, a map having no form in XML) of records whose fields a view gives
// through getters. The
// getter of the fourth element's id (the victim), at its call fire_at,
// erases the element after it or the one before it, erases every other
// element, makes the container grow by 300, re-keys the next entry of a map
// through its node handle, destroys the container's holder (the vector
// holding it emptied), erases the victim itself while its tail is still to
// be read (erase_open) or as its last read (erase_open_last), clears the
// container, moves the victim (a list's node spliced to the back, a set's
// or a map's node extracted, re-keyed and inserted again), or grows the
// vector of holders, which moves the container with its nodes (the walk
// goes on in the container where it lies then) or, where the holder's move
// may throw, copies it into new nodes and destroys the old (holder_copies:
// every walk throws, json's and cbor's too since round 1), or erases and
// moves in one run of the code (EraseAndMove: the victim and every element
// after it erased, or the last element erased, then the container moved
// with its nodes; the victim or the first element erased, then the
// container copied: every walk throws). Every cell's
// destructor writes a canary the getters read: nothing destroyed may be
// given to the program's code (dead 0), an element added is not given by
// the walk it was added under (added 0), and the open element erased or the
// holder destroyed throws std::logic_error (DESIGN 1514), as the graph
// tools' walks do since DESIGN 1568 (graph_checked_matrix.cpp). What a
// writer writes stays well formed: cbor's bytes parse, avro's read back by
// the schema. Each case runs in a child process of its own. On 4d40850c1
// the writers walked a library set, list or map of records on its own
// iteration: a sorted container stepped from the erased victim's node (a
// signal), a hashed set was written short with no error, the victim's
// second getter was given its destroyed cell (package 1568's finding R1-O3).
// cbor's first call of a getter is its count pass, a graph tool's walk
// (graph_checked_matrix.cpp): its writer's walk is the getter's second call
// (fire_at 2). json, cbor and xml run each case by calls and by frames.
// protobuf::to_json and xml::stringify joined the package by the
// coordinator's word: on 4d40850c1 they walked the same containers on their
// own iteration too.
#include <tests/common/small_stack.h>
#include <tests/types.h>

#include <sgcl/core/collector.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/field_list.h>
#include <sgcl/core/list.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/map.h>
#include <sgcl/core/mapper.h>
#include <sgcl/core/set.h>
#include <sgcl/core/sorted_map.h>
#include <sgcl/core/sorted_set.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/avro.h>
#include <sgcl/encoding/cbor.h>
#include <sgcl/encoding/detail/typed_walks.h>
#include <sgcl/encoding/json.h>
#include <sgcl/encoding/protobuf.h>
#include <sgcl/encoding/xml.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

using namespace sgcl;
using namespace sgcl::encoding;

namespace writers_held_matrix {
    constexpr uint64_t Alive = 0xA11CEA11CEull;
    constexpr int64_t First = 1000;
    constexpr int64_t Entries = 8;
    constexpr int64_t Victim = First + 3;
    constexpr int64_t Added = 300;
    constexpr int64_t Moved = 9000;   // the victim's id after a move re-keys it

    enum class writer : uint8_t { json, cbor, protobuf, avro, pb_json, xml };
    enum class kind : uint8_t { list, sorted_set, hashed_set, sorted_map, hashed_map };
    enum class act : uint8_t { erase_next, erase_prev, erase_all, grow, rekey, holder, erase_open, erase_open_last, clear, move_open, holder_moves, holder_copies, erase_rest_move,
                               erase_last_move, erase_open_copy, erase_first_copy };

    // plain data of the test's own
    struct state_t {
        std::function<void()> act;
        int calls = 0;
        int fire_at = 1;
        int64_t victim = Victim;   // the element whose getter acts: the fourth, or the last (erase_last_move)
        bool armed = false;
        bool fired = false;
        int seen_dead = 0;
        int added_seen = 0;
        bool nodes_new = false;   // the container's first node another after the act (copied, not moved)
    };
    state_t st;

    struct cell {
        int64_t id = 0;
        int64_t tail = 0;
        uint64_t magic = Alive;

        cell() = default;
        explicit cell(int64_t i) : id(i), tail(i + 4000) {}
        cell(const cell&) = default;
        cell& operator=(const cell&) = default;
        ~cell() {
            *static_cast<volatile uint64_t*>(&magic) = 0xDEADull;
        }

        void describe(field_list& f) {
            f.add("id", id);
            f.add("tail", tail);
        }

        friend bool operator==(const cell& a, const cell& b) noexcept {
            return a.id == b.id;
        }
        friend bool operator<(const cell& a, const cell& b) noexcept {
            return a.id < b.id;
        }
    };

    struct cell_hash {
        size_t operator()(const cell& c) const noexcept {
            return std::hash<int64_t>()(c.id);
        }
    };

    void look(const cell& c) {
        if (*static_cast<const volatile uint64_t*>(&c.magic) != Alive) {
            ++st.seen_dead;
        }
    }

    int64_t id_of(const cell& c) {
        look(c);
        const int64_t id = c.id;
        if (id < First) {
            ++st.added_seen;
        }
        if (st.armed && id == st.victim && ++st.calls == st.fire_at) {
            st.armed = false;
            st.fired = true;
            st.act();
            collector::force_collect(true);
            collector::force_collect(true);
        }
        return id;
    }

    int64_t tail_of(const cell& c) {
        look(c);
        return c.tail;
    }

    template<class C, bool Copies = false>
    struct holder {
        C c;

        void describe(field_list& f) {
            f.add("c", c);
        }
    };

    // A holder whose move may throw: the vector's growth copies it
    // (move_if_noexcept), the container copied into new nodes and the old
    // one destroyed with the old holder
    template<class C>
    struct holder<C, true> {
        C c;

        holder() = default;
        holder(const holder&) = default;
        holder(holder&& o) noexcept(false) : c(o.c) {}
        holder& operator=(const holder&) = default;
        holder& operator=(holder&& o) noexcept(false) {
            c = o.c;
            return *this;
        }

        void describe(field_list& f) {
            f.add("c", c);
        }
    };

    static_assert(!std::is_nothrow_move_constructible_v<holder<list<cell>, true>> && std::is_copy_constructible_v<holder<list<cell>, true>>);

    template<class C, bool Copies = false>
    struct root {
        vector<holder<C, Copies>> hs;

        void describe(field_list& f) {
            f.add("hs", hs);
        }
    };

    // the getter of id alone (last: the victim's last read is the getter
    // that erases it), or id and tail; every entry numbered (protobuf)
    template<class C, bool Copies = false>
    mapper_view<root<C, Copies>> view(bool last) {
        const mapper_view<cell> cv = last ? mapper_view<cell>({{"id", [](const cell& c) { return id_of(c); }, {.number = 1}}})
                                          : mapper_view<cell>({
                                                {"id", [](const cell& c) { return id_of(c); }, {.number = 1}},
                                                {"tail", [](const cell& c) { return tail_of(c); }, {.number = 2}},
                                            });
        const mapper_view<holder<C, Copies>> hv({{"c", &holder<C, Copies>::c, cv, {.number = 1}}});
        return mapper_view<root<C, Copies>>({{"hs", &root<C, Copies>::hs, hv, {.number = 1}}});
    }

    std::string key_of(int64_t id) {
        return (id >= First ? "k" : "n") + std::to_string(id);
    }

    // Each container kind: an element added, erased, moved by id
    template<class C>
    struct ops;

    template<>
    struct ops<list<cell>> {
        static void add(list<cell>& c, int64_t id) {
            c.push_back(cell(id));
        }
        static void erase(list<cell>& c, int64_t id) {
            c.remove_if([id](const cell& x) { return x.id == id; });
        }
        static void move(list<cell>& c, int64_t id) {
            for (auto it = c.begin(); it != c.end(); ++it) {
                if (it->id == id) {
                    c.splice(c.end(), c, it);   // the same node, linked at the back
                    return;
                }
            }
        }
    };

    template<class S>
    struct set_ops {
        static void add(S& c, int64_t id) {
            c.insert(cell(id));
        }
        static void erase(S& c, int64_t id) {
            c.erase(cell(id));
        }
        static void move(S& c, int64_t id) {
            auto nh = c.extract(cell(id));
            nh.value().id = Moved;   // re-keyed: the same node, linked again
            c.insert(std::move(nh));
        }
    };

    template<>
    struct ops<sorted_set<cell>> : set_ops<sorted_set<cell>> {};
    template<>
    struct ops<set<cell, cell_hash>> : set_ops<set<cell, cell_hash>> {};

    template<class M>
    struct map_ops {
        static void add(M& c, int64_t id) {
            c.insert_or_assign(string(key_of(id)), cell(id));
        }
        static void erase(M& c, int64_t id) {
            c.erase(string(key_of(id)));
        }
        static void move(M& c, int64_t id) {
            auto nh = c.extract(string(key_of(id)));
            nh.key() = string("m" + std::to_string(id));   // re-keyed: the same node, linked again
            c.insert(std::move(nh));
        }
    };

    template<>
    struct ops<sorted_map<string, cell>> : map_ops<sorted_map<string, cell>> {};
    template<>
    struct ops<map<string, cell>> : map_ops<map<string, cell>> {};

    template<class C>
    constexpr bool Keyed = requires { typename C::key_type; typename C::mapped_type; };

    template<class C, bool Copies>
    void fill(root<C, Copies>& r) {
        r.hs.resize(1);
        for (int64_t i = 0; i < Entries; ++i) {
            ops<C>::add(r.hs[0].c, First + i);
        }
    }

    // What the victim's code does to its container
    template<class C, bool Copies>
    void do_act(act a, root<C, Copies>& r) {
        C& c = r.hs[0].c;
        switch (a) {
            case act::erase_next:
                ops<C>::erase(c, Victim + 1);
                break;
            case act::erase_prev:
                ops<C>::erase(c, Victim - 1);
                break;
            case act::erase_all:
                for (int64_t i = 0; i < Entries; ++i) {
                    if (First + i != Victim) {
                        ops<C>::erase(c, First + i);
                    }
                }
                break;
            case act::grow:
                for (int64_t i = 0; i < Added; ++i) {
                    ops<C>::add(c, i);
                }
                break;
            case act::rekey:
                if constexpr (Keyed<C>) {
                    auto nh = c.extract(string(key_of(Victim + 1)));
                    nh.key() = string(key_of(Victim + 1) + "x");
                    c.insert(std::move(nh));
                }
                break;
            case act::holder:
                r.hs.clear();
                break;
            case act::erase_open:
            case act::erase_open_last:
                ops<C>::erase(c, Victim);
                break;
            case act::clear:
                c.clear();
                break;
            case act::move_open:
                ops<C>::move(c, Victim);
                break;
            case act::holder_moves:
            case act::holder_copies:
            case act::erase_rest_move:
            case act::erase_last_move:
            case act::erase_open_copy:
            case act::erase_first_copy: {
                // erased first in the same run of the program's code: the
                // victim and every element after it (erase_rest_move), the
                // last element, which is the victim (erase_last_move), the
                // victim (erase_open_copy) or the first element
                // (erase_first_copy); then the vector's growth moves the
                // holder, the container with its nodes, or copies it
                // (holder<C, true>), the nodes new
                if (a == act::erase_rest_move) {
                    for (int64_t id = Victim; id < First + Entries; ++id) {
                        ops<C>::erase(c, id);
                    }
                } else if (a == act::erase_last_move) {
                    ops<C>::erase(c, First + Entries - 1);
                } else if (a == act::erase_open_copy) {
                    ops<C>::erase(c, Victim);
                } else if (a == act::erase_first_copy) {
                    ops<C>::erase(c, First);
                }
                const void* first = &*c.begin();
                r.hs.reserve(r.hs.capacity() * 4 + 8);
                st.nodes_new = &*r.hs[0].c.begin() != first;
                break;
            }
        }
    }

    struct outcome {
        bool threw = false;
        bool fired = false;
        bool well_formed = true;
        int seen_dead = 0;
        int added_seen = 0;
        bool nodes_new = false;
        size_t bytes = 0;
        std::string what;
        std::string text;   // json's
    };

    // The hook of encoding/detail/typed_walks.h for a scope: json's and
    // cbor's walks by frames from their first level (true)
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

    template<class C, bool Copies = false>
    outcome run(writer w, act a, int fire_at, bool frames) {
        outcome o;
        walks_by_frames hook(frames);
        off_frame([&] {
            // the victim's getter its last read where the act erases it and
            // moves the container: the test after the element alone tells
            const mapper_view<root<C, Copies>> v = view<C, Copies>(a == act::erase_open_last || a == act::erase_rest_move || a == act::erase_last_move);
            root<C, Copies> r;
            fill(r);
            // of() before the getters are armed: it reads the form's types
            const avro_schema s = w == writer::avro ? avro_schema::of<root<C, Copies>>(v, "root") : avro_schema();
            st = state_t{};
            st.act = [a, &r] { do_act(a, r); };
            st.fire_at = fire_at;
            st.victim = a == act::erase_last_move ? First + Entries - 1 : Victim;
            st.armed = true;
            try {
                switch (w) {
                    case writer::json: {
                        auto t = json::stringify(r, v);
                        o.well_formed = bool(t);
                        if (t) {
                            o.bytes = t->size();
                            o.text = std::string(t->as_string_view());
                        } else {
                            o.what = std::string(t.error().message().as_string_view());
                        }
                        break;
                    }
                    case writer::cbor: {
                        auto b = cbor::encode(r, v);
                        o.well_formed = bool(b) && bool(cbor::parse(span<const byte>(b->data(), b->size())));
                        if (b) {
                            o.bytes = b->size();
                        } else {
                            o.what = std::string(b.error().message().as_string_view());
                        }
                        break;
                    }
                    case writer::protobuf: {
                        const vector<byte> b = protobuf::encode(r, v);
                        o.bytes = b.size();
                        break;
                    }
                    case writer::avro: {
                        const vector<byte> b = avro::encode(r, s, v);
                        o.bytes = b.size();
                        o.well_formed = bool(avro::decode_json(span<const byte>(b.data(), b.size()), s));
                        break;
                    }
                    case writer::pb_json: {
                        const json j = protobuf::to_json(r, v);
                        o.bytes = j.to_string().size();
                        break;
                    }
                    case writer::xml: {
                        auto t = xml::stringify("root", r, v);
                        o.well_formed = bool(t) && bool(xml::parse(t->as_string_view()));
                        if (t) {
                            o.bytes = t->size();
                        } else {
                            o.what = std::string(t.error().message().as_string_view());
                        }
                        break;
                    }
                }
            } catch (const std::logic_error& e) {
                o.threw = true;
                o.what = e.what();
            }
            st.armed = false;
            st.act = nullptr;
            o.fired = st.fired;
            o.seen_dead = st.seen_dead;
            o.added_seen = st.added_seen;
            o.nodes_new = st.nodes_new;
        });
        return o;
    }

    const char* writer_name(writer w) {
        switch (w) {
            case writer::json: return "json";
            case writer::cbor: return "cbor";
            case writer::protobuf: return "protobuf";
            case writer::avro: return "avro";
            case writer::pb_json: return "pb_json";
            case writer::xml: return "xml";
        }
        return "?";
    }

    const char* kind_name(kind k) {
        switch (k) {
            case kind::list: return "list";
            case kind::sorted_set: return "sorted_set";
            case kind::hashed_set: return "hashed_set";
            case kind::sorted_map: return "sorted_map";
            case kind::hashed_map: return "hashed_map";
        }
        return "?";
    }

    const char* act_name(act a) {
        switch (a) {
            case act::erase_next: return "erase_next";
            case act::erase_prev: return "erase_prev";
            case act::erase_all: return "erase_all";
            case act::grow: return "grow";
            case act::rekey: return "rekey";
            case act::holder: return "holder";
            case act::erase_open: return "erase_open";
            case act::erase_open_last: return "erase_open_last";
            case act::clear: return "clear";
            case act::move_open: return "move_open";
            case act::holder_moves: return "holder_moves";
            case act::holder_copies: return "holder_copies";
            case act::erase_rest_move: return "erase_rest_move";
            case act::erase_last_move: return "erase_last_move";
            case act::erase_open_copy: return "erase_open_copy";
            case act::erase_first_copy: return "erase_first_copy";
        }
        return "?";
    }

    struct one {
        writer w;
        kind k;
        act a;
        int fire_at;
        bool frames;
    };

    std::string name_of(const one& c) {
        return std::string(writer_name(c.w)) + "_" + kind_name(c.k) + "_" + act_name(c.a) + "_at" + std::to_string(c.fire_at) + (c.frames ? "_frames" : "");
    }

    // What the pages promise
    void check(const one& c, const outcome& o) {
        const std::string how = name_of(c);
        std::printf("WRITERS %s: fired %d threw %d dead %d added %d formed %d bytes %zu%s%s\n", how.c_str(), int(o.fired), int(o.threw), o.seen_dead, o.added_seen,
                    int(o.well_formed), o.bytes, o.what.empty() ? "" : " what: ", o.what.substr(0, 100).c_str());
        EXPECT_TRUE(o.fired) << how;
        EXPECT_EQ(o.seen_dead, 0) << how << ": the program's code was given a destroyed value";
        if (c.a == act::holder || c.a == act::erase_open || c.a == act::erase_open_last || c.a == act::clear) {
            EXPECT_TRUE(o.threw) << how << ": the holder destroyed, or the open element erased, under the walk";
            return;
        }
        if (c.a == act::holder_copies || c.a == act::erase_open_copy || c.a == act::erase_first_copy) {
            // the container moved by a copy while one of its elements is
            // written: every walk throws, json's and cbor's too (no copy's
            // element is taken for a gathered one, by its position neither,
            // since the code may have erased elements before it copied)
            EXPECT_TRUE(o.nodes_new) << how << ": the vector's growth copied the holder, its container's nodes new";
            EXPECT_TRUE(o.threw) << how << ": the container moved by a copy under the walk";
            return;
        }
        if (c.a == act::erase_rest_move || c.a == act::erase_last_move) {
            // the open element (its getter its last read) erased with every
            // element after it, then the container moved with its nodes:
            // the open element erased by its own code, the walk's error
            EXPECT_FALSE(o.nodes_new) << how << ": the vector's growth moved the holder, its container's nodes with it";
            EXPECT_TRUE(o.threw) << how << ": the open element erased by its own code, the container moved with its nodes";
            return;
        }
        if (c.a == act::holder_moves) {
            EXPECT_FALSE(o.nodes_new) << how << ": the vector's growth moved the holder, its container's nodes with it";
        }
        if (c.a == act::holder_moves && (c.w == writer::avro || (c.w == writer::cbor && c.fire_at == 1))) {
            // avro's walk and cbor's count (a graph tool's walk) hold the
            // open element of the vector of holders where it lay: moved by
            // the growth, it is gone (avro::encode's page, the graph tools'
            // test of the open values)
            EXPECT_TRUE(o.threw) << how << ": the open holder moved by the vector's growth";
            return;
        }
        EXPECT_FALSE(o.threw) << how << ": " << o.what;
        EXPECT_TRUE(o.well_formed) << how << ": " << o.what;
        // cbor's count pass (its first call) walks the container before
        // its writer does: the elements added there are the writer's, once
        // each
        const bool second_walk = c.w == writer::cbor && c.fire_at == 1 && c.a == act::grow;
        EXPECT_EQ(o.added_seen, second_walk ? int(Added) : 0) << how << ": an element the code added was given by the walk it was added under";
    }

    template<class C>
    void dispatch_kind(const one& c) {
        if (c.a == act::holder_copies || c.a == act::erase_open_copy || c.a == act::erase_first_copy) {
            check(c, run<C, true>(c.w, c.a, c.fire_at, c.frames));
        } else {
            check(c, run<C>(c.w, c.a, c.fire_at, c.frames));
        }
    }

    void dispatch(const one& c) {
        switch (c.k) {
            case kind::list: return dispatch_kind<list<cell>>(c);
            case kind::sorted_set: return dispatch_kind<sorted_set<cell>>(c);
            case kind::hashed_set: return dispatch_kind<set<cell, cell_hash>>(c);
            case kind::sorted_map: return dispatch_kind<sorted_map<string, cell>>(c);
            case kind::hashed_map: return dispatch_kind<map<string, cell>>(c);
        }
    }

    constexpr std::initializer_list<kind> NodeKinds = {kind::list, kind::sorted_set, kind::hashed_set, kind::sorted_map, kind::hashed_map};

    std::vector<one> cases(std::initializer_list<act> acts) {
        std::vector<one> out;
        for (writer w : {writer::json, writer::cbor, writer::protobuf, writer::avro, writer::pb_json, writer::xml}) {
            for (kind k : NodeKinds) {
                for (act a : acts) {
                    const bool map = k == kind::sorted_map || k == kind::hashed_map;
                    if ((a == act::rekey && !map) || (map && w == writer::xml)) {
                        continue;
                    }
                    for (bool frames : {false, true}) {
                        if (frames && (w == writer::protobuf || w == writer::avro || w == writer::pb_json)) {
                            continue;   // no hook: their walks of these containers are by calls
                        }
                        out.push_back(one{w, k, a, w == writer::cbor ? 2 : 1, frames});
                        if (w == writer::cbor && !frames) {
                            out.push_back(one{w, k, a, 1, frames});   // the count pass's call, the control
                        }
                    }
                }
            }
        }
        return out;
    }
}

using namespace writers_held_matrix;

class WritersHeldMatrix : public ::testing::TestWithParam<one> {};

TEST_P(WritersHeldMatrix, ProgramsCodeChangesTheContainer) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    const one c = GetParam();
    EXPECT_EXIT(([c] {
                    dispatch(c);
                    std::fflush(stdout);
                    std::_Exit(::testing::Test::HasFailure() ? 1 : 0);
                }()),
                ::testing::ExitedWithCode(0), "");
}

INSTANTIATE_TEST_SUITE_P(Walks, WritersHeldMatrix,
                         ::testing::ValuesIn(cases({act::erase_next, act::erase_prev, act::erase_all, act::grow, act::rekey, act::holder, act::move_open, act::holder_moves})),
                         [](const ::testing::TestParamInfo<one>& i) { return name_of(i.param); });

// The open element erased under the walk: its tail still to read
// (erase_open), as its last read (erase_open_last), or with every other
// element (clear): a logic_error at the test after the getter (DESIGN 1514)
INSTANTIATE_TEST_SUITE_P(OpenElement, WritersHeldMatrix, ::testing::ValuesIn(cases({act::erase_open, act::erase_open_last, act::clear})),
                         [](const ::testing::TestParamInfo<one>& i) { return name_of(i.param); });

// The container moved by a copy while one of its elements is written: the
// vector of holders grown, its holders copied (their move may throw), the old
// container destroyed with the old holder: every walk throws
INSTANTIATE_TEST_SUITE_P(MovedByACopy, WritersHeldMatrix, ::testing::ValuesIn(cases({act::holder_copies})),
                         [](const ::testing::TestParamInfo<one>& i) { return name_of(i.param); });

// An erasure and a move in one run of the program's code (the review's O1):
// the open element erased with every element after it, at the fourth element
// and at the last, then the container moved with its nodes (D2: on 665ce1507
// json's, cbor's, to_json's and xml's walks over lists, sorted sets and
// sorted maps took the move for a copy and wrote the erased element); the
// open element or the first one erased, then the container copied (D1: on
// 665ce1507 json and cbor went on in the copy by position, wrote the open
// element with its successor's tail and left the successor out). Every walk
// throws
INSTANTIATE_TEST_SUITE_P(EraseAndMove, WritersHeldMatrix,
                         ::testing::ValuesIn(cases({act::erase_rest_move, act::erase_last_move, act::erase_open_copy, act::erase_first_copy})),
                         [](const ::testing::TestParamInfo<one>& i) { return name_of(i.param); });

// The held walks on a small stack (round 1's D3): a chain of 128 messages
// (protobuf's and to_json's own limit of nesting) inside one another through
// library lists, every level's v read by a getter, so that every level's
// list is walked held, written by each writer on a thread of 128 KB. The
// getter notes its frame at every level: the stack a level takes, printed
// (WRITERS-DEPTH). On 665ce1507 protobuf::to_json refused the chain ("nested
// too deep for the thread's stack"), which 4d40850c1 wrote: the walk's frame
// held a map's walk too. Bytes a level in Release (arm64, Homebrew clang 23),
// 4d40850c1 / 665ce1507 / package 1576: json 416 / 560 / 400, cbor 688 / 592 /
// 512, protobuf 592 / 736 / 736 (its walk inline, for time: round 2 of
// package 1576), to_json 640 / 864 / 624, xml 1024 / 1024 / 976, avro 768 /
// 1040 / 768. Apple clang 21 laid protobuf's level out in 816 B, past the
// thread (the walk refused near level 118): since package 1660 the elements'
// paths by index and by calls are frames of their own beside _repeated's,
// protobuf 496 B under Homebrew clang 23 and 544 B under Apple clang 21
// (json 416, cbor 528, to_json 672 there). xml refuses the chain by its stack
// net and avro by its limit of 128 levels, on 4d40850c1 as here; the figures
// are printed, not asserted, since another compiler lays the frames out its
// own way
namespace writers_held_depth {
    constexpr size_t Levels = 128;

    struct dnode {
        int64_t v = 0;
        list<tracked_ptr<dnode>> kids;

        void describe(field_list& f) {
            f.add("v", v);
            f.add("kids", kids);
        }
    };

    uintptr_t frame_of[Levels];   // plain data the small-stack thread writes (pitfall 11)

    int64_t noted(const dnode& d) {
        if (d.v >= 0 && size_t(d.v) < Levels) {
            frame_of[size_t(d.v)] = reinterpret_cast<uintptr_t>(__builtin_frame_address(0));
        }
        return d.v;
    }

    tracked_ptr<dnode> chain(size_t n) {
        tracked_ptr<dnode> head;
        for (size_t i = 0; i < n; ++i) {
            tracked_ptr<dnode> c = make_tracked<dnode>();
            c->v = int64_t(i);   // the outermost has the largest v
            if (head) {
                c->kids.push_back(head);
            }
            head = c;
        }
        return head;
    }

    struct result {
        bool written = false;
        bool by_stack = false;   // refused by the writer's stack net (its words: "too deep for" or "past what the thread's stack")
        bool by_limit = false;   // refused by avro's limit of 128 levels
        char what[200] = {};
        size_t per_level = 0;   // the median of the stack a level takes, bytes
    };

    void note(result& r, std::string_view what) {
        r.by_stack = what.find("too deep for the thread's stack") != std::string_view::npos || what.find("past what the thread's stack holds") != std::string_view::npos;
        r.by_limit = what.find("values nested past 128 levels") != std::string_view::npos;
        if (what.size() > sizeof r.what - 1) {
            what = what.substr(what.size() - (sizeof r.what - 1));   // the end, after the path of 128 levels
        }
        std::snprintf(r.what, sizeof r.what, "%.*s", int(what.size()), what.data());
    }

    result write(writer w) {
        result r;
        std::fill(std::begin(frame_of), std::end(frame_of), uintptr_t(0));
        small_stack::on_stack([&] {
            const tracked_ptr<dnode> c = chain(Levels);
            const mapper_view<dnode> v({{"v", [](const dnode& d) { return noted(d); }, {.number = 1}}, {"kids", &dnode::kids, {.number = 2}}});
            try {
                switch (w) {
                    case writer::json: {
                        auto t = json::stringify(*c, v);
                        r.written = bool(t);
                        if (!t) {
                            note(r, t.error().message().as_string_view());
                        }
                        break;
                    }
                    case writer::cbor: {
                        auto t = cbor::encode(*c, v);
                        r.written = bool(t);
                        if (!t) {
                            note(r, t.error().message().as_string_view());
                        }
                        break;
                    }
                    case writer::protobuf:
                        r.written = !protobuf::encode(*c, v).empty();
                        break;
                    case writer::pb_json:
                        r.written = !protobuf::to_json(*c, v).to_string().empty();
                        break;
                    case writer::xml: {
                        auto t = xml::stringify("d", *c, v);
                        r.written = bool(t);
                        if (!t) {
                            note(r, t.error().message().as_string_view());
                        }
                        break;
                    }
                    case writer::avro: {
                        const avro_schema s = avro_schema::of<dnode>(v, "d");
                        r.written = !avro::encode(*c, s, v).empty();
                        break;
                    }
                }
            } catch (const std::exception& e) {
                note(r, e.what());
            }
        }, 128 * 1024);
        std::vector<uintptr_t> steps;
        for (size_t i = 8; i + 1 < Levels - 8; ++i) {
            if (frame_of[i] && frame_of[i + 1] > frame_of[i]) {
                steps.push_back(frame_of[i + 1] - frame_of[i]);   // a level deeper is lower on the stack
            }
        }
        if (!steps.empty()) {
            std::nth_element(steps.begin(), steps.begin() + std::ptrdiff_t(steps.size() / 2), steps.end());
            r.per_level = size_t(steps[steps.size() / 2]);
        }
        return r;
    }
}

TEST(WritersHeldDepth, ChainOfMessagesThroughListsOnASmallStack) {
    using namespace writers_held_depth;
    for (writer w : {writer::json, writer::cbor, writer::protobuf, writer::pb_json, writer::xml, writer::avro}) {
        const result r = write(w);
        std::printf("WRITERS-DEPTH %s: levels %zu written %d per level %zu B%s%s\n", writer_name(w), Levels, int(r.written), r.per_level, r.what[0] ? " what: " : "", r.what);
        if (w == writer::json || w == writer::cbor || w == writer::protobuf || w == writer::pb_json) {
#if defined(NDEBUG) && !defined(SGCL_ASAN) && !defined(SGCL_TSAN)
            EXPECT_TRUE(r.written) << writer_name(w) << ": " << r.what;
#else
            // a build with assertions or a sanitizer, whose calls take more
            // stack, may refuse the chain, in the stack net's own words
            EXPECT_TRUE(r.written || r.by_stack) << writer_name(w) << ": " << r.what;
#endif
        } else if (w == writer::xml) {
            EXPECT_FALSE(r.written);
            EXPECT_TRUE(r.by_stack) << r.what;
        } else {
            EXPECT_FALSE(r.written);
#if defined(NDEBUG) && !defined(SGCL_ASAN) && !defined(SGCL_TSAN)
            EXPECT_TRUE(r.by_limit) << r.what;
#else
            EXPECT_TRUE(r.by_limit || r.by_stack) << r.what;
#endif
        }
    }
}
