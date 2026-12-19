//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The writers' walks over a map in its own order where the program's code
// runs for an entry (package 1558): a value's getter, or a key's to_text,
// that erases the entry the walk stands on, erases the other entries, or
// makes the map grow (300 entries added: a hashed map rehashes). Core's own
// iteration kept its place in the map across that code and went on from a
// node that was gone; the writers now hold every entry's node (core's
// for_each_held_entry) and ask whether it is still linked before they give
// it out and while they read it. What the pages promise and the cases
// check: nothing destroyed is read (a cell's destructor marks it); an entry
// erased meanwhile is passed over, one added is not given, each entry
// written once with its own value; an entry whose getter erased it while
// its fields were read, or whose value's text erased it (the entry written
// whole, the walk's test after it: package 1576, as the graph tools' walks
// answer since DESIGN 1568), ends the call in std::logic_error (DESIGN
// 1514). Each
// case is a test of its own, so that a case the old code crashes in is one
// run's result. A map of std's and a program's own map have no form core
// holds them by: those cases are kept out of the suite (DISABLED_) and say
// what the own iteration does.
#include <tests/common/memory_meter.h>
#include <tests/expected_access.h>
#include <tests/types.h>

#include <sgcl/core/collector.h>
#include <sgcl/core/field_list.h>
#include <sgcl/core/map.h>
#include <sgcl/core/mapper.h>
#include <sgcl/core/ordered_map.h>
#include <sgcl/core/sorted_map.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/avro.h>
#include <sgcl/encoding/cbor.h>
#include <sgcl/encoding/detail/typed_walks.h>
#include <sgcl/encoding/json.h>
#include <sgcl/encoding/protobuf.h>
#include <sgcl/encoding/xml.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <map>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

using namespace sgcl;
using namespace sgcl::encoding;

namespace walks_held {
    constexpr uint64_t Alive = 0xA11CEA11CEull;
    constexpr int64_t First = 1000;
    constexpr int64_t Entries = 8;
    constexpr int64_t Victim = First + 3;   // the entry whose code acts
    constexpr int64_t Added = 300;          // the entries a growth adds

    enum class fmt : uint8_t { json_calls, json_frames, json_unsorted, cbor, protobuf, pb_json, avro };
    enum class kind : uint8_t { sorted, hashed, ordered, own_map };
    enum class act : uint8_t { erase_open, erase_other, grow };
    enum class trig : uint8_t { getter, key_text, value_text };

    // The state of one run, plain data of the test's own
    struct state_t {
        void* map = nullptr;                    // the map being written
        void (*act)(void*, int64_t) = nullptr;  // what the victim's code does to it
        bool armed = false;
        int calls = 0;
        int fire_at = 1;
        bool fired = false;
        int seen_dead = 0;
    };
    state_t st;

    void fire(int64_t id) {
        if (st.armed && id == Victim && ++st.calls == st.fire_at) {
            st.armed = false;
            st.fired = true;
            st.act(st.map, id);
            collector::force_collect(true);
            collector::force_collect(true);
        }
    }

    // A value whose destructor marks it (a volatile store, kept in Release)
    struct cell {
        int64_t id = 0;
        int64_t tail = 0;
        uint64_t magic = Alive;

        cell() = default;
        cell(int64_t i, int64_t t) : id(i), tail(t) {
        }
        cell(const cell&) = default;
        cell(cell&&) = default;
        cell& operator=(const cell&) = default;
        cell& operator=(cell&&) = default;
        ~cell() {
            *static_cast<volatile uint64_t*>(&magic) = 0xDEADull;
        }

        void describe(field_list& f) {
            f.add("id", id).number(1);
            f.add("tail", tail).number(2);
        }
    };

    // A key whose text is the program's code; its to_text acts for the victim
    struct tkey {
        std::string s;

        string to_text() const {
            string r(s);   // made before the code acts: it may erase this key
            if (s == "k" + std::to_string(Victim)) {
                fire(Victim);
            }
            return r;
        }
        static optional<tkey> from_text(string_view t) {
            return tkey{std::string(t)};
        }
        bool operator==(const tkey&) const = default;
        auto operator<=>(const tkey&) const = default;
    };

    // A value whose text is the program's code; its to_text acts for the
    // victim (avro reads no view of a map's values: its values' code is theirs)
    struct vtext {
        int64_t v = 0;

        string to_text() const {
            string r(std::to_string(v));   // made before the code acts: it may erase this value
            if (v == Victim + 4000) {
                fire(Victim);
            }
            return r;
        }
        static optional<vtext> from_text(string_view t) {
            return vtext{std::stoll(std::string(t))};
        }
    };

    struct tkey_hash {
        size_t operator()(const tkey& k) const noexcept {
            return std::hash<std::string>()(k.s);
        }
    };

    // A program's own map: std's under its own name
    struct own_map : std::map<std::string, cell> {
        using std::map<std::string, cell>::map;
    };

    struct own_vmap : std::map<std::string, vtext> {
        using std::map<std::string, vtext>::map;
    };

    template<class M>
    struct holder {
        M m;

        void describe(field_list& f) {
            f.add("m", m).number(1);
        }
    };

    // What decodes the text back: the keys as strings, a cell as its fields
    struct pcell {
        int64_t id = 0;
        int64_t tail = 0;

        void describe(field_list& f) {
            f.add("id", id).number(1);
            f.add("tail", tail).number(2);
        }
    };

    template<class M>
    using key_of_t = typename M::key_type;

    template<class K>
    K make_key(int64_t id) {
        const std::string s = (id >= First ? "k" : "n") + std::to_string(id);
        if constexpr (std::is_same_v<K, tkey>) {
            return tkey{s};
        } else if constexpr (std::is_same_v<K, string>) {
            return string(s);
        } else {
            return s;
        }
    }

    template<class M>
    constexpr bool Cells = std::is_same_v<typename M::mapped_type, cell>;

    template<class M>
    constexpr bool Texts = std::is_same_v<typename M::mapped_type, vtext>;

    template<class M>
    typename M::mapped_type value_for(int64_t id) {
        if constexpr (Cells<M>) {
            return cell(id, id + 4000);
        } else if constexpr (Texts<M>) {
            return vtext{id + 4000};
        } else {
            return id + 4000;
        }
    }

    template<class M>
    void fill(M& m) {
        for (int64_t i = 0; i < Entries; ++i) {
            const int64_t id = First + i;
            m.insert_or_assign(make_key<key_of_t<M>>(id), value_for<M>(id));
        }
    }

    // What the victim's code does
    template<class M>
    void do_act(act a, void* p) {
        M& m = *static_cast<M*>(p);
        switch (a) {
            case act::erase_open:
                m.erase(make_key<key_of_t<M>>(Victim));
                break;
            case act::erase_other:
                for (int64_t i = 0; i < Entries; ++i) {
                    if (First + i != Victim) {
                        m.erase(make_key<key_of_t<M>>(First + i));
                    }
                }
                break;
            case act::grow:
                for (int64_t i = 0; i < Added; ++i) {
                    m.insert_or_assign(make_key<key_of_t<M>>(i), value_for<M>(i));
                }
                break;
        }
    }

    act g_act = act::erase_open;

    template<class M>
    void act_now(void* p, int64_t) {
        do_act<M>(g_act, p);
    }

    std::string key_str(const tkey& k) {
        return k.s;
    }

    std::string key_str(const string& k) {
        return std::string(k.as_string_view());
    }

    std::string key_str(const std::string& k) {
        return k;
    }

    // The ids an own-order walk meets up to the victim, the victim included
    template<class M>
    std::vector<int64_t> met_up_to_victim() {
        std::vector<int64_t> out;
        off_frame([&] {
            M m;
            fill(m);
            for (const auto& kv : m) {
                const int64_t id = std::stoll(key_str(kv.first).substr(1));
                out.push_back(id);
                if (id == Victim) {
                    break;
                }
            }
        });
        return out;
    }

    template<class M>
    mapper_view<holder<M>> view_of(trig t) {
        if constexpr (Cells<M>) {
            if (t == trig::getter) {
                const mapper_view<cell> cv({
                    {"id", [](const cell& c) {
                         if (c.magic != Alive) {
                             ++st.seen_dead;
                         }
                         const auto read_first = c.id;   // read first: the code below may destroy it (DESIGN 1667)
                         fire(c.id);
                         return read_first;
                     }, {.number = 1}},
                    {"tail", [](const cell& c) {
                         if (c.magic != Alive) {
                             ++st.seen_dead;
                         }
                         return c.tail;
                     }, {.number = 2}},
                });
                return mapper_view<holder<M>>({{"m", &holder<M>::m, cv, {.number = 1}}});
            }
        }
        return mapper_view<holder<M>>({{"m", &holder<M>::m, {.number = 1}}});
    }

    const char* const CellSchema = R"({"type":"record","name":"holder","fields":[{"name":"m","type":{"type":"map","values":{"type":"record","name":"cell","fields":[{"name":"id","type":"long"},{"name":"tail","type":"long"}]}}}]})";
    const char* const LongSchema = R"({"type":"record","name":"holder","fields":[{"name":"m","type":{"type":"map","values":"long"}}]})";
    const char* const TextSchema = R"({"type":"record","name":"holder","fields":[{"name":"m","type":{"type":"map","values":"string"}}]})";

    template<class M>
    const char* schema_text() {
        return Cells<M> ? CellSchema : Texts<M> ? TextSchema : LongSchema;
    }

    // A number of a json member: proto3's JSON writes a 64-bit one as a string
    int64_t num(const json& j) {
        if (j.is_string()) {
            return std::stoll(std::string(j.as_string().as_string_view()));
        }
        return j.as<int64_t>().value_or(-1);
    }

    struct outcome {
        bool threw = false;
        bool fired = false;
        int seen_dead = 0;
        std::string what;
        std::vector<std::pair<std::string, int64_t>> entries;   // key, tail (or the value)
    };

    template<class M>
    void read_back(fmt f, const json* j, const vector<byte>* b, outcome& o) {
        auto add = [&](std::string k, int64_t v) { o.entries.emplace_back(std::move(k), v); };
        if (j) {
            for (const json::member& m : (*j)["m"].members()) {
                add(std::string(m.key.as_string_view()), Cells<M> ? num(m.value["tail"]) : num(m.value));
            }
            return;
        }
        const span<const byte> in = b->as_span();
        if constexpr (Cells<M>) {
            using back_t = holder<sorted_map<string, pcell>>;
            expected<back_t, error> r = f == fmt::cbor ? cbor::decode<back_t>(in)
                                      : f == fmt::protobuf ? protobuf::decode<back_t>(in)
                                      : avro::decode<back_t>(in, value_of(avro_schema::parse(string(CellSchema))));
            ASSERT_TRUE(r.has_value()) << r.error().message();
            for (const auto& [k, v] : r->m) {
                add(std::string(k.as_string_view()), v.tail);
            }
        } else if constexpr (Texts<M>) {
            using back_t = holder<sorted_map<string, string>>;
            expected<back_t, error> r = f == fmt::cbor ? cbor::decode<back_t>(in)
                                      : f == fmt::protobuf ? protobuf::decode<back_t>(in)
                                      : avro::decode<back_t>(in, value_of(avro_schema::parse(string(TextSchema))));
            ASSERT_TRUE(r.has_value()) << r.error().message();
            for (const auto& [k, v] : r->m) {
                add(std::string(k.as_string_view()), std::stoll(std::string(v.as_string_view())));
            }
        } else {
            using back_t = holder<sorted_map<string, int64_t>>;
            expected<back_t, error> r = f == fmt::cbor ? cbor::decode<back_t>(in)
                                      : f == fmt::protobuf ? protobuf::decode<back_t>(in)
                                      : avro::decode<back_t>(in, value_of(avro_schema::parse(string(LongSchema))));
            ASSERT_TRUE(r.has_value()) << r.error().message();
            for (const auto& [k, v] : r->m) {
                add(std::string(k.as_string_view()), v);
            }
        }
    }

    template<class M>
    outcome run(fmt f, act a, trig t) {
        outcome o;
        const mapper_view<holder<M>> v = view_of<M>(t);
        const avro_schema schema = value_of(avro_schema::parse(string(schema_text<M>())));
        json text;
        vector<byte> bytes;
        bool is_text = false;
        off_frame([&] {
            holder<M> h;
            fill(h.m);
            st = state_t{};
            st.map = &h.m;
            g_act = a;
            st.act = &act_now<M>;
            st.fire_at = (f == fmt::cbor && t == trig::getter) ? 2 : 1;   // cbor's count pass calls the getter first
            st.armed = true;
            const bool frames = encoding::detail::typed_walks_by_frames;
            encoding::detail::typed_walks_by_frames = f == fmt::json_frames;
            try {
                switch (f) {
                    case fmt::json_calls:
                    case fmt::json_frames:
                    case fmt::json_unsorted: {
                        json::style s;
                        s.sort_keys = f != fmt::json_unsorted;
                        auto r = json::stringify(h, v, s);
                        if (r) {
                            text = value_of(json::parse(string_view(r->as_string_view())));
                            is_text = true;
                        } else {
                            o.what = std::string(r.error().message().as_string_view());
                        }
                        break;
                    }
                    case fmt::cbor: {
                        auto r = cbor::encode(h, v);
                        if (r) {
                            bytes = *r;
                        } else {
                            o.what = std::string(r.error().message().as_string_view());
                        }
                        break;
                    }
                    case fmt::protobuf:
                        bytes = protobuf::encode(h, v);
                        break;
                    case fmt::pb_json:
                        text = protobuf::to_json(h, v);
                        is_text = true;
                        break;
                    case fmt::avro:
                        bytes = avro::encode(h, schema, v);
                        break;
                }
            } catch (const std::logic_error& e) {
                o.threw = true;
                o.what = e.what();
            }
            encoding::detail::typed_walks_by_frames = frames;
            st.armed = false;
            o.fired = st.fired;
            o.seen_dead = st.seen_dead;
            st.map = nullptr;
        });
        collector::force_collect(true);
        if (!o.threw && o.what.empty()) {
            read_back<M>(f, is_text ? &text : nullptr, is_text ? nullptr : &bytes, o);
        }
        return o;
    }

    const char* fmt_name(fmt f) {
        switch (f) {
            case fmt::json_calls: return "json_calls";
            case fmt::json_frames: return "json_frames";
            case fmt::json_unsorted: return "json_unsorted";
            case fmt::cbor: return "cbor";
            case fmt::protobuf: return "protobuf";
            case fmt::pb_json: return "pb_json";
            case fmt::avro: return "avro";
        }
        return "?";
    }

    const char* kind_name(kind k) {
        switch (k) {
            case kind::sorted: return "sorted";
            case kind::hashed: return "hashed";
            case kind::ordered: return "ordered";
            case kind::own_map: return "own_map";
        }
        return "?";
    }

    const char* act_name(act a) {
        switch (a) {
            case act::erase_open: return "erase_open";
            case act::erase_other: return "erase_other";
            case act::grow: return "grow";
        }
        return "?";
    }

    struct one {
        fmt f;
        kind k;
        act a;
        trig t;
    };

    std::string name_of(const one& c) {
        return std::string(fmt_name(c.f)) + "_" + kind_name(c.k) + "_" + (c.t == trig::getter ? "getter" : c.t == trig::key_text ? "keytext" : "valuetext") + "_" + act_name(c.a);
    }

    // The case checked: what the pages promise
    template<class M>
    void check(const one& c) {
        const outcome o = run<M>(c.f, c.a, c.t);
        const std::string how = name_of(c);
        std::printf("HELD %s: fired %d threw %d dead %d entries %zu%s%s\n", how.c_str(), int(o.fired), int(o.threw), o.seen_dead, o.entries.size(),
                    o.what.empty() ? "" : " what: ", o.what.substr(0, 120).c_str());
        EXPECT_TRUE(o.fired) << how;
        EXPECT_EQ(o.seen_dead, 0) << how << ": the program's code was given a destroyed value";
        if (c.a == act::erase_open && (c.t == trig::getter || c.t == trig::value_text)) {
            // the open entry erased while its fields were read, or by its
            // value's text (the test after the entry, package 1576)
            EXPECT_TRUE(o.threw) << how << ": " << o.what;
            return;
        }
        ASSERT_FALSE(o.threw) << how << ": " << o.what;
        ASSERT_TRUE(o.what.empty()) << how << ": " << o.what;
        // each entry once, its own value, none added
        std::vector<int64_t> ids;
        for (const auto& [k, v] : o.entries) {
            ASSERT_EQ(k[0], 'k') << how << ": an entry the code added was given: " << k;
            const int64_t id = std::stoll(k.substr(1));
            EXPECT_EQ(v, id + 4000) << how << " " << k;
            ids.push_back(id);
        }
        std::sort(ids.begin(), ids.end());
        EXPECT_TRUE(std::adjacent_find(ids.begin(), ids.end()) == ids.end()) << how << ": an entry given twice";
        std::vector<int64_t> want;
        if (c.a == act::erase_other) {
            want = met_up_to_victim<M>();   // the others erased: those met before the victim written, the rest passed over
            std::sort(want.begin(), want.end());
        } else {
            for (int64_t i = 0; i < Entries; ++i) {
                // grown: the entries it had; its key's text erased the victim
                // before it was written: passed over, the rest written
                if (c.a == act::grow || First + i != Victim) {
                    want.push_back(First + i);
                }
            }
        }
        EXPECT_EQ(ids, want) << how;
    }

    void dispatch(const one& c) {
        if (c.t == trig::getter) {
            switch (c.k) {
                case kind::sorted: return check<sorted_map<string, cell>>(c);
                case kind::hashed: return check<map<string, cell>>(c);
                case kind::ordered: return check<ordered_map<string, cell>>(c);
                case kind::own_map: return check<own_map>(c);
            }
        } else if (c.t == trig::value_text) {
            switch (c.k) {
                case kind::sorted: return check<sorted_map<string, vtext>>(c);
                case kind::hashed: return check<map<string, vtext>>(c);
                case kind::ordered: return check<ordered_map<string, vtext>>(c);
                case kind::own_map: return check<own_vmap>(c);
            }
        } else {
            switch (c.k) {
                case kind::sorted: return check<sorted_map<tkey, int64_t>>(c);
                case kind::hashed: return check<map<tkey, int64_t, tkey_hash>>(c);
                case kind::ordered: return check<ordered_map<tkey, int64_t, tkey_hash>>(c);
                default: return;
            }
        }
    }

    // messages: protobuf's and protobuf's JSON's maps whose values are
    // messages (the getter's cells) alone, else every other case
    std::vector<one> cases(std::initializer_list<kind> kinds, std::initializer_list<trig> trigs, bool messages = false) {
        std::vector<one> out;
        for (fmt f : {fmt::json_calls, fmt::json_frames, fmt::json_unsorted, fmt::cbor, fmt::protobuf, fmt::pb_json, fmt::avro}) {
            for (kind k : kinds) {
                for (trig t : trigs) {
                    if (f == fmt::avro && t == trig::getter) {
                        continue;   // avro reads no view of a map's values: value_text is its value's code
                    }
                    if (((f == fmt::protobuf || f == fmt::pb_json) && t == trig::getter) != messages) {
                        continue;
                    }
                    for (act a : {act::erase_open, act::erase_other, act::grow}) {
                        out.push_back(one{f, k, a, t});
                    }
                }
            }
        }
        return out;
    }
}

using namespace walks_held;

class WalksHeld : public ::testing::TestWithParam<one> {};

TEST_P(WalksHeld, MapInItsOwnOrder) {
    dispatch(GetParam());
}

// The library's node maps: core holds their entries
INSTANTIATE_TEST_SUITE_P(Library, WalksHeld, ::testing::ValuesIn(cases({kind::sorted, kind::hashed, kind::ordered}, {trig::getter, trig::key_text, trig::value_text})),
                         [](const ::testing::TestParamInfo<one>& i) { return name_of(i.param); });

// protobuf's and protobuf's JSON's maps whose values are messages: their
// writers run a value's frames inside the map's walk, by calls. Held since
// package 1576 where the values' writing may run the program's code (a
// getter here: value_runs_code); a map of messages that runs none keeps
// its own iteration, its stack a level (the depth tests on 128 KB)
INSTANTIATE_TEST_SUITE_P(Messages, WalksHeld, ::testing::ValuesIn(cases({kind::sorted, kind::hashed, kind::ordered}, {trig::getter}, true)),
                         [](const ::testing::TestParamInfo<one>& i) { return name_of(i.param); });

// A program's own map (std's under its own name; a map of std's holds only
// plain values, which run no code): no form core holds it by (the entry of
// core that would: an own-order walk that finds each entry again by its
// copied key, as core's key-ordered found form does); kept out of the suite,
// run by name to see what its own iteration does
INSTANTIATE_TEST_SUITE_P(DISABLED_Calls, WalksHeld, ::testing::ValuesIn(cases({kind::own_map}, {trig::getter, trig::value_text})),
                         [](const ::testing::TestParamInfo<one>& i) { return name_of(i.param); });

// ======================================================================
// avro's encoder, a program's own sequence or map that is not bytes
// (package 1515's review, O10): its size() is the program's code, and its
// begin() ran next with nothing asked between. A size() that empties the
// optional holding the container, or clears the vector whose element holds
// it, left the iteration running on the destroyed container. The writer now
// finds what holds the container good after its count (DESIGN 1558): the
// write throws std::logic_error and nothing of the destroyed container is
// read (dead 0); the root's container, around which the code changes
// another field, is written whole
namespace walks_held_count {
    constexpr uint64_t Alive = 0xA11CEA11CEull;
    constexpr uint64_t Dead = 0xDEADDEADull;

    bool armed = false;
    int fired = 0;
    int dead = 0;
    std::function<void()> act;

    void fire() {
        if (armed) {
            armed = false;
            ++fired;
            act();
            collector::force_collect(true);
            collector::force_collect(true);
        }
    }

    // A program's own sequence: its size(), begin() and end() its code
    struct pseq {
        using value_type = int64_t;
        sgcl::vector<int64_t> v;
        uint64_t magic = Alive;

        pseq() = default;
        pseq(const pseq&) = default;
        pseq& operator=(const pseq&) = default;
        template<class It>
        pseq(It b, It e) {
            for (; b != e; ++b) {
                v.push_back(*b);
            }
        }
        ~pseq() {
            *static_cast<volatile uint64_t*>(&magic) = Dead;
        }

        void look() const {
            if (*static_cast<const volatile uint64_t*>(&magic) != Alive) {
                ++dead;
            }
        }
        size_t size() const {
            look();
            const size_t n = v.size();   // read first: the code after may destroy this container
            fire();
            return n;
        }
        const int64_t* begin() const {
            look();
            return v.data();
        }
        const int64_t* end() const {
            look();
            return v.data() + v.size();
        }
        void push_back(int64_t x) {
            v.push_back(x);
        }
        void clear() {
            v.clear();
        }
    };

    // A program's own map (std's under its own name): the same
    struct pmap : std::map<std::string, int64_t> {
        uint64_t magic = Alive;

        pmap() = default;
        pmap(const pmap&) = default;
        pmap& operator=(const pmap&) = default;
        ~pmap() {
            *static_cast<volatile uint64_t*>(&magic) = Dead;
        }

        void look() const {
            if (*static_cast<const volatile uint64_t*>(&magic) != Alive) {
                ++dead;
            }
        }
        size_t size() const {
            look();
            const size_t n = std::map<std::string, int64_t>::size();
            fire();
            return n;
        }
        const_iterator begin() const {
            look();
            return std::map<std::string, int64_t>::begin();
        }
        const_iterator end() const {
            look();
            return std::map<std::string, int64_t>::end();
        }
    };

    struct pnode {
        int64_t a = 0;
        pseq xs;

        void describe(field_list& f) {
            f.add("a", a);
            f.add("xs", xs);
        }
    };

    struct pholder {
        int64_t k = 0;
        sgcl::optional<pnode> o;
        sgcl::vector<pnode> l;
        sgcl::optional<pseq> ox;
        sgcl::optional<pmap> om;
        pseq rx;

        void describe(field_list& f) {
            f.add("k", k);
            f.add("o", o);
            f.add("l", l);
            f.add("ox", ox);
            f.add("om", om);
            f.add("rx", rx);
        }
    };

    struct bnode {
        int64_t a = 0;
        sgcl::vector<int64_t> xs;

        void describe(field_list& f) {
            f.add("a", a);
            f.add("xs", xs);
        }
    };

    struct back {
        int64_t k = 0;
        sgcl::optional<bnode> o;
        sgcl::vector<bnode> l;
        sgcl::optional<sgcl::vector<int64_t>> ox;
        sgcl::optional<sgcl::sorted_map<string, int64_t>> om;
        sgcl::vector<int64_t> rx;

        void describe(field_list& f) {
            f.add("k", k);
            f.add("o", o);
            f.add("l", l);
            f.add("ox", ox);
            f.add("om", om);
            f.add("rx", rx);
        }
    };

    const char* const Schema = R"({"type":"record","name":"pholder","fields":[
        {"name":"k","type":"long"},
        {"name":"o","type":["null",{"type":"record","name":"pnode","fields":[{"name":"a","type":"long"},{"name":"xs","type":{"type":"array","items":"long"}}]}]},
        {"name":"l","type":{"type":"array","items":"pnode"}},
        {"name":"ox","type":["null",{"type":"array","items":"long"}]},
        {"name":"om","type":["null",{"type":"map","values":"long"}]},
        {"name":"rx","type":{"type":"array","items":"long"}}]})";

    enum class holder : uint8_t { own_optional, optional, element, map_optional, root };

    struct outcome {
        bool threw = false;
        int fired = 0;
        int dead = 0;
        int64_t k = 0;
        size_t rx = 0;
        std::string what;
    };

    pholder* kept = nullptr;

    SGCL_NOINLINE outcome write_with(holder h) {
        const avro_schema s = value_of(avro_schema::parse(string(Schema)));
        outcome o;
        off_frame([&] {
            pholder w;
            w.k = 1;
            pseq three;
            for (int64_t x : {int64_t(5), int64_t(6), int64_t(7)}) {
                three.push_back(x);
            }
            switch (h) {
                case holder::own_optional:
                    w.ox = three;
                    act = [] { kept->ox.reset(); };
                    break;
                case holder::optional:
                    w.o.emplace();
                    w.o->a = 7;
                    w.o->xs = three;
                    act = [] { kept->o.reset(); };
                    break;
                case holder::element:
                    w.l.push_back(pnode{7, three});
                    act = [] { kept->l.clear(); };
                    break;
                case holder::map_optional:
                    w.om.emplace();
                    (*w.om)["a"] = 1;
                    (*w.om)["b"] = 2;
                    act = [] { kept->om.reset(); };
                    break;
                default:
                    w.rx = three;
                    act = [] { kept->k = -1; };
                    break;
            }
            kept = &w;
            fired = 0;
            dead = 0;
            armed = true;
            try {
                const vector<byte> bytes = avro::encode(w, s);
                armed = false;
                auto r = avro::decode<back>(bytes.as_span(), s);
                if (r) {
                    o.k = r->k;
                    o.rx = r->rx.size();
                } else {
                    o.what = std::string(r.error().message().as_string_view());
                }
            } catch (const std::logic_error& e) {
                o.threw = true;
                o.what = e.what();
            }
            armed = false;
            kept = nullptr;
            act = nullptr;
            o.fired = fired;
            o.dead = dead;
        });
        collector::force_collect(true);
        return o;
    }
}

TEST(WalksHeldFindings, AvroFindsAProgramsContainerGoodAfterItsCount) {
    using walks_held_count::holder;
    int cases = 0;
    for (holder h : {holder::own_optional, holder::optional, holder::element, holder::map_optional, holder::root}) {
        ++cases;
        const walks_held_count::outcome o = walks_held_count::write_with(h);
        std::printf("avro::encode, a program's own container, its size() acting, holder %d: fired %d threw %d dead %d %s\n", int(h), o.fired, int(o.threw), o.dead, o.what.c_str());
        EXPECT_EQ(o.fired, 1) << int(h);
        EXPECT_EQ(o.dead, 0) << int(h) << ": the destroyed container's iteration ran";
        if (h == holder::root) {
            EXPECT_FALSE(o.threw) << o.what;
            EXPECT_EQ(o.k, 1) << "the field before written as it was";
            EXPECT_EQ(o.rx, 3u);
        } else {
            EXPECT_TRUE(o.threw) << int(h);
            EXPECT_NE(o.what.find("changed by the program's code while it was written"), std::string::npos) << o.what;
        }
    }
    EXPECT_EQ(cases, 5);
}

// ======================================================================
// xml's reader, an optional of a text type (package 1515's review, O9): the
// type's from_text, the program's code, empties the optional its value is
// read into. Core assigns the text into the value right after from_text
// returns (core's limit, DESIGN 1521: the type's members here are plain);
// the reader then went on with the record's next field silently, where
// protobuf's and avro's readers throw. It now finds the optional again after
// the text and throws std::logic_error before the next field is read
// (DESIGN 1558), as an element and as an attribute, by calls and by frames
namespace walks_held_xml {
    struct oholder;
    oholder* g_holder = nullptr;
    bool armed = false;
    int fired = 0;
    int after = 0;   // the next field's setter run after the emptying

    struct otext {
        int64_t id = 0;
        otext() = default;
        explicit otext(int64_t i) noexcept : id(i) {
        }
        string to_text() const {
            return string(std::to_string(id));
        }
        static optional<otext> from_text(const string& s);
    };

    struct oholder {
        int64_t k = 0;
        sgcl::optional<otext> ot;
        int64_t tail = 0;
    };

    optional<otext> otext::from_text(const string& s) {
        int64_t v = 0;
        const std::string_view t = s.as_string_view();
        std::from_chars(t.data(), t.data() + t.size(), v);
        if (armed && g_holder) {
            armed = false;
            ++fired;
            g_holder->ot.reset();
        }
        return otext(v);
    }

    mapper<oholder> holder_mapper(bool attribute) {
        return mapper<oholder>({
            {"k",
             [](oholder& h, int64_t v) {
                 g_holder = &h;
                 h.k = v;
             },
             [](const oholder& h) { return h.k; }},
            {"ot", &oholder::ot, &oholder::ot, {.attribute = attribute}},
            {"tail",
             [](oholder& h, int64_t v) {
                 if (!h.ot) {
                     ++after;
                 }
                 h.tail = v;
             },
             [](const oholder& h) { return h.tail; }},
        });
    }

    struct outcome {
        int fired = 0;
        int after = 0;
        bool threw = false;
        bool ok = false;
        std::string what;
    };

    SGCL_NOINLINE outcome read_with(bool attribute, bool frames) {
        const bool was = encoding::detail::typed_walks_by_frames;
        encoding::detail::typed_walks_by_frames = frames;
        const std::string text = attribute ? std::string("<h ot=\"5\"><k>1</k><tail>3</tail></h>") : std::string("<h><k>1</k><ot>5</ot><tail>3</tail></h>");
        outcome o;
        off_frame([&] {
            const mapper<oholder> m = holder_mapper(attribute);
            fired = 0;
            after = 0;
            armed = true;
            try {
                auto r = xml::parse<oholder>(text, m);
                o.ok = r.has_value();
                if (!r) {
                    o.what = std::string(r.error().message().as_string_view());
                }
            } catch (const std::logic_error& e) {
                o.threw = true;
                o.what = e.what();
            }
            armed = false;
            g_holder = nullptr;
            o.fired = fired;
            o.after = after;
        });
        encoding::detail::typed_walks_by_frames = was;
        return o;
    }
}

TEST(WalksHeldFindings, XmlThrowsAfterATextEmptiedItsOwnOptional) {
    int cases = 0;
    for (bool attribute : {false, true}) {
        for (bool frames : {false, true}) {
            ++cases;
            const walks_held_xml::outcome o = walks_held_xml::read_with(attribute, frames);
            std::printf("xml::parse, an optional's text emptying it, %s, %s: fired %d after %d ok %d threw %d %s\n", attribute ? "attribute" : "element", frames ? "frames" : "calls",
                        o.fired, o.after, int(o.ok), int(o.threw), o.what.c_str());
            EXPECT_EQ(o.fired, 1);
            EXPECT_EQ(o.after, 0) << "the next field was read after the emptying";
            EXPECT_TRUE(o.threw);
            EXPECT_NE(o.what.find("emptied an optional while its value was read"), std::string::npos) << o.what;
        }
    }
    EXPECT_EQ(cases, 4);
}

// ======================================================================
// protobuf's readers, the object a pointer leads to whose value is flat and
// runs the program's code (package 1515's review, O7, doubtful): a text
// type's from_text lets go of the pointer, the last word of the object, and
// collects; core then assigns the text into that object. Before package
// 1558 nothing the walk owned held the object across that code (a raw place
// keeps nothing alive, RULES 3.5); the readers now hold it in the frame that
// reads it. Nothing destroyed is written into (dead 0): the pointer null in
// the value read, the object alive at the assignment, decode and from_json
namespace walks_held_pointed {
    constexpr uint64_t Alive = 0xA11CEA11CEull;
    constexpr uint64_t Dead = 0xDEADDEADull;

    struct pholder;
    pholder* g_holder = nullptr;
    bool armed = false;
    int fired = 0;
    int dead = 0;

    struct ptext {
        int64_t id = 0;
        uint64_t magic = Alive;

        ptext() = default;
        explicit ptext(int64_t i) noexcept : id(i) {
        }
        ptext(const ptext& o) noexcept : id(o.id) {
        }
        ptext& operator=(const ptext& o) noexcept {
            if (*static_cast<volatile uint64_t*>(&magic) != Alive) {
                ++dead;   // assigned into a destroyed object
            }
            id = o.id;
            return *this;
        }
        ~ptext() {
            *static_cast<volatile uint64_t*>(&magic) = Dead;
        }
        string to_text() const {
            return string(std::to_string(id));
        }
        static optional<ptext> from_text(const string& s);
    };

    struct pholder {
        int64_t k = 0;
        tracked_ptr<ptext> p;
        int64_t tail = 0;
    };

    optional<ptext> ptext::from_text(const string& s) {
        int64_t v = 0;
        const std::string_view t = s.as_string_view();
        std::from_chars(t.data(), t.data() + t.size(), v);
        if (armed && g_holder) {
            armed = false;
            ++fired;
            g_holder->p.reset();
            collector::force_collect(true);
            collector::force_collect(true);
        }
        return ptext(v);
    }

    mapper<pholder> holder_mapper() {
        return mapper<pholder>({
            {"k",
             [](pholder& h, int64_t v) {
                 g_holder = &h;
                 h.k = v;
                 h.p = make_tracked<ptext>();   // the object the pointer leads to, there before its text is read
             },
             [](const pholder& h) { return h.k; }, {.number = 1}},
            {"p", &pholder::p, &pholder::p, {.number = 2}},
            {"tail", &pholder::tail, &pholder::tail, {.number = 3}},
        });
    }

    // the same message by the library's types
    struct plain {
        int64_t k = 0;
        string p;
        int64_t tail = 0;

        void describe(field_list& f) {
            f.add("k", k).number(1);
            f.add("p", p).number(2);
            f.add("tail", tail).number(3);
        }
    };

    struct outcome {
        int fired = 0;
        int dead = 0;
        bool ok = false;
        bool null = false;
        int64_t tail = 0;
        std::string what;
    };

    SGCL_NOINLINE outcome read_with(bool from_json) {
        outcome o;
        off_frame([&] {
            plain in;
            in.k = 1;
            in.p = string("5");
            in.tail = 3;
            const mapper<pholder> m = holder_mapper();
            fired = 0;
            dead = 0;
            armed = true;
            if (from_json) {
                const json j = value_of(json::parse(string_view(R"({"k":"1","p":"5","tail":"3"})")));
                auto r = protobuf::from_json<pholder>(j, m);
                o.ok = r.has_value();
                if (r) {
                    o.null = !r->p;
                    o.tail = r->tail;
                } else {
                    o.what = std::string(r.error().message().as_string_view());
                }
            } else {
                const vector<byte> bytes = protobuf::encode(in);
                auto r = protobuf::decode<pholder>(bytes.as_span(), m);
                o.ok = r.has_value();
                if (r) {
                    o.null = !r->p;
                    o.tail = r->tail;
                } else {
                    o.what = std::string(r.error().message().as_string_view());
                }
            }
            armed = false;
            g_holder = nullptr;
            o.fired = fired;
            o.dead = dead;
        });
        collector::force_collect(true);
        return o;
    }
}

TEST(WalksHeldFindings, ProtobufReadersHoldAPointersFlatObject) {
    for (bool from_json : {false, true}) {
        const walks_held_pointed::outcome o = walks_held_pointed::read_with(from_json);
        std::printf("protobuf::%s, a pointer's text letting go of the pointer: fired %d dead %d ok %d null %d tail %lld %s\n", from_json ? "from_json" : "decode", o.fired, o.dead,
                    int(o.ok), int(o.null), static_cast<long long>(o.tail), o.what.c_str());
        EXPECT_EQ(o.fired, 1);
        EXPECT_EQ(o.dead, 0) << "the text was assigned into a destroyed object";
        EXPECT_TRUE(o.ok) << o.what;
        EXPECT_TRUE(o.null) << "the pointer the program let go of";
        EXPECT_EQ(o.tail, 3);
    }
}

// ------------------------------------------------- the key's text and the moved map (fix round 1)
// The held walk holds an entry's node, not its key's characters: a string
// key's text the program's code destroys (it erases the entry) or replaces
// (it takes the node out through its handle, gives it another key and puts
// it back: the same node, linked again, the old characters freed) was read
// after that code, into an error's path (the review's D1). The walk now
// copies a key's text while its node answers linked (HeldKey), and every
// path names that copy. A map the program's code moves by a copy (a vector
// it lies in grown, its items copied) while one of its entries is open was
// taken up by position in the copy, and an entry added ahead made another
// entry's fields be read for it (D2): the open entry is gone, a
// std::logic_error (DESIGN 1514 point 1), and so is a map moved by a copy
// between entries, since which entries of the copy were written the walk
// cannot tell.
namespace walks_held_keys {
    std::vector<std::string> junk;   // plain test data: freed blocks taken again by the program
    void* the_map = nullptr;
    bool armed = false;

    // 48 characters: a block of its own in a std::string
    std::string long_key(int i) {
        return "k" + std::to_string(i) + std::string(46, 'q');
    }

    void retake(size_t n) {
        for (int i = 0; i < 4000; ++i) {
            junk.emplace_back(n, 'Z');
        }
    }

    // avro: the entry erased by its value's text, the next field's place gone
    struct atext {
        int64_t v = 0;
        string to_text() const;
        static optional<atext> from_text(string_view t) {
            int64_t r = 0;
            std::from_chars(t.data(), t.data() + t.size(), r);
            return atext{r};
        }
    };

    struct arec {
        atext a;
        int64_t b = 0;
        void describe(field_list& f) {
            f.add("a", a);
            f.add("b", b);
        }
    };

    struct aholder {
        sorted_map<std::string, arec> m;
        void describe(field_list& f) {
            f.add("m", m);
        }
    };

    string atext::to_text() const {
        string r(std::to_string(v));
        if (armed && v == 3) {
            armed = false;
            auto& m = *static_cast<sorted_map<std::string, arec>*>(the_map);
            m.erase(long_key(3));
            retake(long_key(3).size());
            collector::force_collect(true);
        }
        return r;
    }

    const char* const ASchema = R"({"type":"record","name":"aholder","fields":[{"name":"m","type":{"type":"map","values":{"type":"record","name":"arec","fields":[{"name":"a","type":"string"},{"name":"b","type":"long"}]}}}]})";

    // json: a node re-keyed by its getter, a later field failing
    struct jcell {
        int64_t id = 0;
        double tail = 0;
        void describe(field_list& f) {
            f.add("id", id);
            f.add("tail", tail);
        }
    };

    struct jholder {
        sorted_map<std::string, jcell> m;
        void describe(field_list& f) {
            f.add("m", m);
        }
    };

    void rekey() {
        auto& m = *static_cast<sorted_map<std::string, jcell>*>(the_map);
        auto nh = m.extract(long_key(3));
        nh.key() = "k3" + std::string(200, 'r');   // a longer key: the old block freed
        m.insert(std::move(nh));
        retake(long_key(3).size());
    }

    // json and cbor: an entry's leaf adds an entry ahead and grows the
    // vector the map lies in (its items copied)
    struct pbag;
    pbag* bag = nullptr;
    int64_t trigger = 0;

    struct pleaf {
        int64_t id = 0;
        json to_json() const;
        static optional<pleaf> from_json(const json& j) {
            return pleaf{j.as_int(0)};
        }
    };

    struct pval {
        pleaf a;
        pleaf c;
        void describe(field_list& f) {
            f.add("a", a);
            f.add("c", c);
        }
    };

    // copied, never moved, by the vector's growth
    struct pitem {
        sorted_map<string, pval> mv;
        pitem() = default;
        pitem(const pitem&) = default;
        pitem& operator=(const pitem&) = default;
        ~pitem() {
        }
        void describe(field_list& f) {
            f.add("mv", mv);
        }
    };

    struct pbag {
        vector<pitem> l;
        void describe(field_list& f) {
            f.add("l", l);
        }
    };

    struct moved {
        bool threw = false;
        std::string what;
        std::string out;
    };

    // k3's leaf a (open: c still to come) or c (the entry closed) moves the map
    moved write_moving(bool cbor, int64_t at) {
        moved m;
        off_frame([&] {
            pbag b;
            pitem e;
            for (int i = 0; i < 6; ++i) {
                e.mv.insert_or_assign(string("k" + std::to_string(i)), pval{pleaf{100 + i}, pleaf{200 + i}});
            }
            b.l.push_back(e);
            bag = &b;
            trigger = at;
            armed = true;
            try {
                if (cbor) {
                    auto r = cbor::encode(b);
                    m.out = r ? "bytes " + std::to_string(r->size()) : "error: " + std::string(r.error().message().as_string_view());
                } else {
                    auto r = json::stringify(b);
                    m.out = r ? std::string(r->as_string_view()) : "error: " + std::string(r.error().message().as_string_view());
                }
            } catch (const std::logic_error& x) {
                m.threw = true;
                m.what = x.what();
            }
            armed = false;
            bag = nullptr;
        });
        collector::force_collect(true);
        return m;
    }

    json pleaf::to_json() const {
        const int64_t v = id;
        if (armed && v == trigger) {
            armed = false;
            bag->l[0].mv.insert_or_assign(string("a0"), pval{pleaf{900}, pleaf{901}});   // ahead of every k
            const pitem extra;
            for (int k = 0; k < 4096; ++k) {
                bag->l.push_back(extra);
            }
            collector::force_collect(true);
            collector::force_collect(true);
        }
        return json(v);
    }
}

// avro: the value's text erases its own entry and the program takes the
// freed block again; the record's next field finds the entry gone. The
// message's path names the walk's copy of the key, never the freed block.
// On d7625982e the path read the destroyed key ("/m/ZZZ...")
TEST(WalksHeldFindings, AvroPathOfAnErasedEntryNamesTheKeyCopied) {
    using namespace walks_held_keys;
    std::string what;
    bool threw = false;
    off_frame([&] {
        aholder h;
        for (int i = 0; i < 6; ++i) {
            h.m.insert_or_assign(long_key(i), arec{atext{i}, i});
        }
        const avro_schema schema = value_of(avro_schema::parse(string(ASchema)));
        junk.clear();
        the_map = &h.m;
        armed = true;
        try {
            (void)avro::encode(h, schema);
        } catch (const std::logic_error& e) {
            threw = true;
            what = e.what();
        }
        armed = false;
        the_map = nullptr;
    });
    junk.clear();
    std::printf("avro, an entry erased by its value's text: threw %d: %s\n", int(threw), what.c_str());
    EXPECT_TRUE(threw);
    EXPECT_EQ(what.find("ZZZZ"), std::string::npos) << "the erased key's freed block read: " << what;
    EXPECT_NE(what.find("/m/" + long_key(3)), std::string::npos) << what;
}

// json: a getter re-keys its own node (the same node linked again, its old
// key's block freed and taken again), and the entry's next field fails (NaN).
// The error's path names the key as it was written, the walk's copy. On
// d7625982e the path read the freed block
TEST(WalksHeldFindings, JsonPathOfARekeyedNodeNamesTheKeyCopied) {
    using namespace walks_held_keys;
    std::string what;
    off_frame([&] {
        jholder h;
        for (int i = 0; i < 6; ++i) {
            h.m.insert_or_assign(long_key(i), jcell{i, double(i)});
        }
        const mapper_view<jcell> cv({
            {"id", [](const jcell& c) {
                 if (armed && c.id == 3) {
                     armed = false;
                     rekey();
                 }
                 return c.id;
             }},
            {"tail", [](const jcell& c) { return c.id == 3 ? std::nan("") : c.tail; }},
        });
        const mapper_view<jholder> v({{"m", &jholder::m, cv}});
        junk.clear();
        the_map = &h.m;
        armed = true;
        auto r = json::stringify(h, v);
        what = r ? "ok: " + std::string(r->as_string_view()) : std::string(r.error().message().as_string_view());
        armed = false;
        the_map = nullptr;
    });
    junk.clear();
    std::printf("json, a node re-keyed by its getter, the next field failing: %s\n", what.c_str());
    EXPECT_EQ(what.find("ZZZZ"), std::string::npos) << "a re-keyed node's old key read: " << what;
    EXPECT_NE(what.find("/m/" + long_key(3) + "/tail"), std::string::npos) << what;
}

// json and cbor: k3's first leaf adds an entry ahead of it and moves the map
// by a copy while k3 is open: k3 is gone, a std::logic_error (DESIGN 1514
// point 1). On d7625982e the copy was taken up by position: json wrote k3
// with k2's second leaf and then k3 again, no exception
TEST(WalksHeldFindings, AnOpenEntryOfAMapMovedByACopyIsGone) {
    for (bool cbor : {false, true}) {
        const walks_held_keys::moved m = walks_held_keys::write_moving(cbor, 103);
        std::printf("%s, k3 open, the map moved by a copy: threw %d %s %s\n", cbor ? "cbor" : "json", int(m.threw), m.what.c_str(), m.out.substr(0, 200).c_str());
        EXPECT_TRUE(m.threw) << (cbor ? "cbor " : "json ") << m.out.substr(0, 400);
        EXPECT_NE(m.what.find("changed"), std::string::npos) << m.what;
    }
}

// The same move made by k3's last leaf, k3 written whole: the next entry
// finds the map moved by a copy, which entries of the copy were written the
// walk cannot tell (one was added ahead): a std::logic_error before any
// entry more is written. On d7625982e the copy was taken up by position and
// k3 written twice
TEST(WalksHeldFindings, AMapMovedByACopyBetweenEntriesIsGone) {
    for (bool cbor : {false, true}) {
        const walks_held_keys::moved m = walks_held_keys::write_moving(cbor, 203);
        std::printf("%s, k3 closed, the map moved by a copy: threw %d %s %s\n", cbor ? "cbor" : "json", int(m.threw), m.what.c_str(), m.out.substr(0, 200).c_str());
        EXPECT_TRUE(m.threw) << (cbor ? "cbor " : "json ") << m.out.substr(0, 400);
        EXPECT_NE(m.what.find("changed"), std::string::npos) << m.what;
    }
}

// ------------------------------------------------- memory per entry (fix round 1, RULES 7 "Memory per unit")
namespace walks_held_memory {
    struct mcell {
        int64_t v = 0;
    };

    struct mholder {
        sorted_map<int64_t, mcell> m;
    };

    // n entries of 7-digit keys, each value read by a getter (the program's
    // code): the map walked held
    mholder entries(size_t n) {
        mholder h;
        for (size_t i = 0; i < n; ++i) {
            h.m.insert_or_assign(int64_t(1000000 + i), mcell{int64_t(1000000 + i)});
        }
        return h;
    }

}

// A stringify and an encode of a map of n entries whose values run the
// program's code (a getter): the walk holds each entry's node on the
// writer's store, a word and two places, 24 bytes an entry, in one managed
// block reserved to the map's count (the library's), which past 65 520 bytes
// is whole 64 KB pages; the output grows by doubling. Bound, an entry:
// json's text `"1000000":{"v":1000000},` is 24 bytes, its builder's blocks
// summed by doubling at most twice that and a size class at most twice
// again (96); cbor's bytes are 13 (key 5, a map of one 1, "v" 2, the value
// 5), 52 so, and its staging of the map's own order (an entry's record and
// its key's text, held in the writer's plain scratch, by doubling) at most
// twice 48 + 8 (112); the store 24 bytes rounded to a page at most twice
// (48). Measured in the comment below each
TEST(WalksHeldMemory, AMapWhoseValuesRunCodeCostsItsEntries) {
    using namespace walks_held_memory;
    const memory_linearity::Options json_bound{.n = 8000, .peak_per_unit = 96 + 48, .allocated_per_unit = 96 + 48};
    const memory_linearity::Options cbor_bound{.n = 8000, .peak_per_unit = 52 + 112 + 48, .allocated_per_unit = 52 + 112 + 48};
    const mapper_view<mcell> cv({{"v", [](const mcell& c) { return c.v; }}});
    const mapper_view<mholder> hv({{"m", &mholder::m, cv}});
    const auto js = [&hv](const mholder& h) { return json::stringify(h, hv).value().size(); };
    const auto cb = [&hv](const mholder& h) { return cbor::encode(h, hv).value().size(); };
    const mholder two = entries(2);
    EXPECT_EQ(std::string(json::stringify(two, hv).value().as_string_view()), R"({"m":{"1000000":{"v":1000000},"1000001":{"v":1000001}}})");
    const memory_linearity::Result rj = memory_linearity::measure(entries, js, json_bound);
    std::printf("json stringify: %s\n", rj.describe().c_str());
    EXPECT_MEMORY_LINEAR(entries, js, json_bound);
    const memory_linearity::Result rc = memory_linearity::measure(entries, cb, cbor_bound);
    std::printf("cbor encode: %s\n", rc.describe().c_str());
    EXPECT_MEMORY_LINEAR(entries, cb, cbor_bound);
    // the controls, printed: the same maps whose values run none of the
    // program's code (a member, no getter), walked by their own iteration
    const mapper_view<mcell> pv({{"v", &mcell::v}});
    const mapper_view<mholder> phv({{"m", &mholder::m, pv}});
    const memory_linearity::Result pj = memory_linearity::measure(entries, [&phv](const mholder& h) { return json::stringify(h, phv).value().size(); }, json_bound);
    std::printf("json stringify, values running no code: %s\n", pj.describe().c_str());
    const memory_linearity::Result pc = memory_linearity::measure(entries, [&phv](const mholder& h) { return cbor::encode(h, phv).value().size(); }, cbor_bound);
    std::printf("cbor encode, values running no code: %s\n", pc.describe().c_str());
    // one call each of 1000 entries, its managed allocations printed
    const mholder thousand = entries(1000);
    for (int code = 1; code >= 0; --code) {
        memory_meter mj;
        (void)json::stringify(thousand, code ? hv : phv);
        mj.stop();
        memory_meter mc;
        (void)cbor::encode(thousand, code ? hv : phv);
        mc.stop();
        std::printf("1000 entries, values %s: json managed %zu B in %zu, plain %zu B in %zu; cbor managed %zu B in %zu, plain %zu B in %zu\n", code ? "by a getter" : "running no code",
                    mj.managed().allocated_bytes, mj.managed().allocations, mj.unmanaged().allocated_bytes, mj.unmanaged().allocations, mc.managed().allocated_bytes,
                    mc.managed().allocations, mc.unmanaged().allocated_bytes, mc.unmanaged().allocations);
    }
}
