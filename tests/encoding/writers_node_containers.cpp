//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The typed writers over a std node container of plain values (std::list,
// std::forward_list, std::set, std::multiset, std::unordered_set, std::map,
// std::unordered_map; the sets and maps also under the program's own order,
// hash and equality, and a list over the program's allocator) whose element
// type has a view's value form, a getter of the program's (package 1564): the getter erases the element it was
// called for, at the first element and at the fourth. Core walks std's node
// containers on std's own iteration, which holds no element, so on
// 361f9c5fc each writer ran the getter on the element in place and std's
// iteration stepped from the freed node: killed by signal 11 (json, cbor,
// protobuf::encode, xml; by calls and by frames alike). The writers now copy
// a list's and a set's elements first, by core's plain walk, and run the
// program's code on their copies; a map's entries are copied the same way,
// keys and values, and written in the map's own order (package 1576; core's
// found form before it, which found each entry again by its key). Each case
// runs in a child process of its own.
#include <tests/types.h>
#include <tests/common/memory_meter.h>

#include <sgcl/core/collector.h>
#include <sgcl/core/mapper.h>
#include <sgcl/encoding/avro.h>
#include <sgcl/encoding/cbor.h>
#include <sgcl/encoding/detail/typed_walks.h>
#include <sgcl/encoding/json.h>
#include <sgcl/encoding/protobuf.h>
#include <sgcl/encoding/xml.h>

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <forward_list>
#include <list>
#include <map>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <gtest/gtest.h>

using namespace sgcl;
using namespace sgcl::encoding;

namespace writers_node {
    constexpr int Elements = 8;

    // plain data of the test's own
    struct state_t {
        void* c = nullptr;
        const void* (*erase)(void* c, const std::string& key) = nullptr;   // the erased element's place in the container
        std::string victim;
        bool armed = false;
        bool fired = false;
        int seen_dead = 0;        // the getter given the element it erased, where it lay in the container
        const void* erased = nullptr;
        int getters = 0;
    };
    state_t st;

    std::string key_of(int i) {
        return "k" + std::to_string(1000 + i);
    }

    // the value the view gives: 5000 + i for key_of(i)
    int64_t value_of(const std::string& s) {
        return int64_t(s.size()) * 1000 + std::atoi(s.c_str() + 1) % 1000;
    }

    int64_t getter(const std::string& s) {
        ++st.getters;
        if (st.erased == &s) {
            ++st.seen_dead;
            return 0;
        }
        const int64_t v = value_of(s);
        if (st.armed && s == st.victim) {
            st.armed = false;
            st.fired = true;
            const std::string key = st.victim;   // s may die in the erase
            st.erased = st.erase(st.c, key);
            collector::force_collect(true);
            collector::force_collect(true);
        }
        return v;
    }

    template<class C>
    struct bag {
        C c;
        int64_t z = 7;
    };

    template<class C>
    void fill(C& c, int n) {
        for (int i = n - 1; i >= 0; --i) {
            if constexpr (requires { c.push_front(key_of(i)); }) {
                c.push_front(key_of(i));
            } else if constexpr (requires { typename C::mapped_type; }) {
                c.emplace(key_of(i), key_of(i));
            } else {
                c.insert(key_of(i));
            }
        }
    }

    template<class C>
    const void* erase_of(void* p, const std::string& key) {
        C& c = *static_cast<C*>(p);
        const void* at = nullptr;
        for (auto& e : c) {
            if constexpr (requires { e.second; }) {
                if (e.first == key) {
                    at = &e.second;
                }
            } else if (e == key) {
                at = &e;
            }
        }
        if constexpr (requires { c.remove(key); }) {
            c.remove(key);
        } else {
            c.erase(key);
        }
        return at;
    }

    template<class C>
    mapper_view<bag<C>> view() {
        const mapper_view<std::string> by(getter);
        return mapper_view<bag<C>>({
            {"c", &bag<C>::c, by, {.number = 1}},
            {"z", &bag<C>::z, {.number = 2}},
        });
    }

    enum class writer : uint8_t { json, cbor, protobuf, xml, protobuf_json, avro };
    const char* name_of(writer w) {
        switch (w) {
        case writer::json: return "json";
        case writer::cbor: return "cbor";
        case writer::protobuf: return "protobuf";
        case writer::xml: return "xml";
        case writer::protobuf_json: return "protobuf_json";
        case writer::avro: return "avro";
        }
        return "?";
    }

    struct walks_by_frames {
        bool was;
        explicit walks_by_frames(bool on) : was(encoding::detail::typed_walks_by_frames) {
            encoding::detail::typed_walks_by_frames = on;
        }
        ~walks_by_frames() {
            encoding::detail::typed_walks_by_frames = was;
        }
    };

    // the text written, for the writers of text: every element's value
    bool holds_every_value(const std::string& text) {
        for (int i = 0; i < Elements; ++i) {
            if (text.find(std::to_string(5000 + i)) == std::string::npos) {
                return false;
            }
        }
        return true;
    }

    // exit codes: 0 every element written from what the container held,
    // the victim's value by its getter, nothing dead given; 1 a dead
    // element given; 2 the getter never fired; 3 the writer refused or
    // threw; 4 a getter called other than once an element; 5 a value
    // missing from the text
    template<class C>
    int run(writer w, bool frames, int victim, const char* kind) {
        walks_by_frames hook(frames);
        bag<C> b;
        fill(b.c, Elements);
        const auto v = view<C>();
        st = state_t{};
        st.c = &b.c;
        st.erase = &erase_of<C>;
        st.victim = key_of(victim);
        st.armed = true;
        std::string what;
        std::string text;
        bool threw = false;
        try {
            switch (w) {
            case writer::json: {
                auto r = json::stringify(b, v);
                if (r) {
                    text = std::string(r->as_string_view());
                } else {
                    threw = true;
                    what = std::string(r.error().message().as_string_view());
                }
                break;
            }
            case writer::cbor: {
                auto r = cbor::encode(b, v);
                if (!r) {
                    threw = true;
                    what = std::string(r.error().message().as_string_view());
                }
                break;
            }
            case writer::protobuf:
                (void)protobuf::encode(b, v);
                break;
            case writer::protobuf_json:
                text = std::string(protobuf::to_json(b, v).to_string().as_string_view());
                break;
            case writer::avro: {
                // of() reads the form's type from a value it makes, through the getter
                const avro_schema s = avro_schema::of<bag<C>>(v, "bag");
                st.getters = 0;
                const vector<byte> data = avro::encode(b, s, v);
                auto r = avro::to_json_text(span<const byte>(data.data(), data.size()), s);
                if (r) {
                    text = std::string(r->as_string_view());
                } else {
                    threw = true;
                    what = std::string(r.error().message().as_string_view());
                }
                break;
            }
            case writer::xml: {
                auto r = xml::stringify("bag", b, v);
                if (r) {
                    text = std::string(r->as_string_view());
                } else {
                    threw = true;
                    what = std::string(r.error().message().as_string_view());
                }
                break;
            }
            }
        } catch (const std::exception& e) {
            threw = true;
            what = e.what();
        }
        std::printf("NODE %s %s %s element %d: fired %d getters %d dead %d%s%s\n", name_of(w), kind, frames ? "frames" : "calls", victim,
                    int(st.fired), st.getters, st.seen_dead, threw ? " threw: " : "", what.c_str());
        std::fflush(stdout);
        if (st.seen_dead) {
            return 1;
        }
        if (threw) {
            return 3;
        }
        if (!st.fired) {
            return 2;
        }
        if (st.getters != Elements) {
            return 4;
        }
        if ((w == writer::json || w == writer::xml || w == writer::protobuf_json || w == writer::avro) && !holds_every_value(text)) {
            return 5;
        }
        return 0;
    }

    using list_t = std::list<std::string>;
    using flist_t = std::forward_list<std::string>;
    using set_t = std::set<std::string>;
    using mset_t = std::multiset<std::string>;
    using uset_t = std::unordered_set<std::string>;
    using map_t = std::map<std::string, std::string>;
    using umap_t = std::unordered_map<std::string, std::string>;

    // The same containers under the program's own order, hash and equality,
    // and a list over the program's allocator (core's table then says the
    // container may run the program's code, calls_program, while its
    // elements stay plain std::string; review of package 1560): none of them
    // touches the test's state
    struct my_less {
        bool operator()(const std::string& a, const std::string& b) const noexcept {
            return a < b;
        }
    };
    struct my_hash {
        size_t operator()(const std::string& s) const noexcept {
            uint64_t h = 1469598103934665603ull;   // FNV-1a over the bytes
            for (char c : s) {
                h = (h ^ uint8_t(c)) * 1099511628211ull;
            }
            return size_t(h);
        }
    };
    struct my_equal {
        bool operator()(const std::string& a, const std::string& b) const noexcept {
            return a == b;
        }
    };
    template<class T>
    struct my_alloc {
        using value_type = T;
        my_alloc() = default;
        template<class U>
        my_alloc(const my_alloc<U>&) noexcept {
        }
        T* allocate(size_t n) {
            return std::allocator<T>().allocate(n);
        }
        void deallocate(T* q, size_t n) noexcept {
            std::allocator<T>().deallocate(q, n);
        }
        template<class U>
        bool operator==(const my_alloc<U>&) const noexcept {
            return true;
        }
    };
    using set_less_t = std::set<std::string, my_less>;
    using uset_hash_t = std::unordered_set<std::string, my_hash, my_equal>;
    using map_less_t = std::map<std::string, std::string, my_less>;
    using umap_hash_t = std::unordered_map<std::string, std::string, my_hash, my_equal>;
    using list_alloc_t = std::list<std::string, my_alloc<std::string>>;

    constexpr int Kinds = 12;
    const char* kind_of(int k) {
        const char* names[Kinds] = {"list", "forward_list", "set", "multiset", "unordered_set", "map", "unordered_map", "set under the program's less",
                                    "unordered_set under the program's hash", "map under the program's less", "unordered_map under the program's hash",
                                    "list over the program's allocator"};
        return names[k];
    }

    bool is_map(int k) {
        return k == 5 || k == 6 || k == 9 || k == 10;
    }

    int run_kind(int k, writer w, bool frames, int victim) {
        switch (k) {
        case 0: return run<list_t>(w, frames, victim, kind_of(k));
        case 1: return run<flist_t>(w, frames, victim, kind_of(k));
        case 2: return run<set_t>(w, frames, victim, kind_of(k));
        case 3: return run<mset_t>(w, frames, victim, kind_of(k));
        case 4: return run<uset_t>(w, frames, victim, kind_of(k));
        case 5: return run<map_t>(w, frames, victim, kind_of(k));
        case 6: return run<umap_t>(w, frames, victim, kind_of(k));
        case 7: return run<set_less_t>(w, frames, victim, kind_of(k));
        case 8: return run<uset_hash_t>(w, frames, victim, kind_of(k));
        case 9: return run<map_less_t>(w, frames, victim, kind_of(k));
        case 10: return run<umap_hash_t>(w, frames, victim, kind_of(k));
        default: return run<list_alloc_t>(w, frames, victim, kind_of(k));
        }
    }

    int every_case(writer w) {
        GTEST_FLAG_SET(death_test_style, "threadsafe");
        int cases = 0;
        for (int k = 0; k < Kinds; ++k) {
            if (w == writer::xml && is_map(k)) {
                continue;   // a map has no form in XML
            }
            for (bool frames : {false, true}) {
                for (int victim : {0, 3}) {
                    EXPECT_EXIT(std::_Exit(run_kind(k, w, frames, victim)), ::testing::ExitedWithCode(0), "")
                        << name_of(w) << " " << kind_of(k) << (frames ? " frames" : " calls") << " element " << victim;
                    ++cases;
                }
            }
        }
        return cases;
    }
}

TEST(WritersNodeContainers, JsonGetterErasesItsOwnElement) {
    EXPECT_EQ(writers_node::every_case(writers_node::writer::json), 48);   // 12 kinds x calls, frames x elements 0, 3
}

TEST(WritersNodeContainers, CborGetterErasesItsOwnElement) {
    EXPECT_EQ(writers_node::every_case(writers_node::writer::cbor), 48);   // 12 kinds x calls, frames x elements 0, 3
}

TEST(WritersNodeContainers, ProtobufGetterErasesItsOwnElement) {
    EXPECT_EQ(writers_node::every_case(writers_node::writer::protobuf), 48);   // 12 kinds x calls, frames x elements 0, 3
}

// protobuf::to_json writes the elements through the value form as encode
// does (package 1565): a list's, a set's and a map's of std's from copies
// made first (a map's since package 1576). On 0f1c59b08 it
// passed the form over (the getter never ran: exit 2 in every case)
TEST(WritersNodeContainers, ProtobufToJsonGetterErasesItsOwnElement) {
    EXPECT_EQ(writers_node::every_case(writers_node::writer::protobuf_json), 48);   // 12 kinds x calls, frames x elements 0, 3
}

// avro::encode writes the elements through the value form (package 1565)
// as protobuf::encode does: a list's, a set's and a map's of std's from
// copies made first (a map's since package 1576). On
// f798ce56b it ran the getter inside std's own iteration (review of package
// 1565, D1: killed by signal 11)
TEST(WritersNodeContainers, AvroGetterErasesItsOwnElement) {
    EXPECT_EQ(writers_node::every_case(writers_node::writer::avro), 48);   // 12 kinds x calls, frames x elements 0, 3
}

TEST(WritersNodeContainers, XmlGetterErasesItsOwnElement) {
    EXPECT_EQ(writers_node::every_case(writers_node::writer::xml), 32);   // 8 kinds (no map) x calls, frames x elements 0, 3
}

namespace writers_node {
    // n elements of a list, the texts long enough to leave the string's
    // own room (each one block of the ordinary allocator), as a program's
    // list of names
    bag<list_t> long_names(size_t n) {
        bag<list_t> b;
        for (size_t i = 0; i < n; ++i) {
            b.c.push_back("name-of-the-element-" + std::to_string(1000000 + i));
        }
        return b;
    }

    int64_t size_of(const std::string& s) {
        return int64_t(s.size());
    }

    mapper_view<bag<list_t>> sized_view() {
        const mapper_view<std::string> by(size_of);
        return mapper_view<bag<list_t>>({{"c", &bag<list_t>::c, by}, {"z", &bag<list_t>::z}});
    }

    mapper_view<bag<list_t>> plain_view() {
        return mapper_view<bag<list_t>>({{"c", &bag<list_t>::c}, {"z", &bag<list_t>::z}});
    }
}

// What the gathering costs: the texts' bytes end to end in one plain
// buffer of the call grown by doubling (27 bytes an element, at most twice
// that allocated over the growth), where each text ends (8 bytes an
// element, reserved once), one scratch string, and the text written, a
// number of two digits and a comma an element; no object and no
// allocation per element. Measured (Debug, the final code) 82.9 B at the
// peak and 106.9 B allocated an element; the bounds about 20 % above
TEST(WritersNodeContainers, CopiesMemoryPerElement) {
    using namespace writers_node;
    EXPECT_MEMORY_LINEAR(long_names, [](const bag<list_t>& b) { return json::stringify(b, sized_view()).has_value(); },
                         memory_linearity::Options{.n = 4096, .peak_per_unit = 100, .allocated_per_unit = 128});
}

// The control: the same list with no view, written on std's iteration with
// no copy: the text alone, each element's 27 characters quoted, in a text
// grown by doubling. Measured (Debug, the final code) 116.0 B at the peak
// and 132.0 B allocated an element; the bounds about 20 % above
TEST(WritersNodeContainers, NoViewNoCopiesMemoryPerElement) {
    using namespace writers_node;
    EXPECT_MEMORY_LINEAR(long_names, [](const bag<list_t>& b) { return json::stringify(b, plain_view()).has_value(); },
                         memory_linearity::Options{.n = 4096, .peak_per_unit = 140, .allocated_per_unit = 160});
}

namespace writers_node {
    using names_map_t = std::map<std::string, std::string>;

    // n entries of a std map, keys of 20 characters and values of 27 (past
    // what the string keeps inside: each one block of the ordinary
    // allocator), as a program's map of names
    bag<names_map_t> long_entries(size_t n) {
        bag<names_map_t> b;
        for (size_t i = 0; i < n; ++i) {
            const std::string d = std::to_string(1000000 + i);
            b.c.emplace("key-of-the-entry" + d.substr(3), "name-of-the-element-" + d);
        }
        return b;
    }

    mapper_view<bag<names_map_t>> sized_map_view() {
        const mapper_view<std::string> by(size_of);
        return mapper_view<bag<names_map_t>>({{"c", &bag<names_map_t>::c, by}, {"z", &bag<names_map_t>::z}});
    }

    mapper_view<bag<names_map_t>> plain_map_view() {
        return mapper_view<bag<names_map_t>>({{"c", &bag<names_map_t>::c}, {"z", &bag<names_map_t>::z}});
    }
}

// What a std map's copies cost (package 1576: PlainEntries): the keys'
// texts end to end in one plain buffer grown by doubling (20 bytes an
// entry, at most twice that allocated over the growth), where each key ends
// (8 bytes an entry, reserved once), the values' texts and ends as a list's
// (27 and 8), one scratch string, and the text written, a key and a number
// of two digits an entry; no object and no allocation per entry (60
// allocations at 4096 entries, 64 at 4 times that). Measured in Debug on
// the final code: a peak of 74.7 bytes an entry, 120.0 allocated; the
// bounds about a fifth above
TEST(WritersNodeContainers, MapCopiesMemoryPerEntry) {
    using namespace writers_node;
    EXPECT_MEMORY_LINEAR(long_entries, [](const bag<names_map_t>& b) { return json::stringify(b, sized_map_view()).has_value(); },
                         memory_linearity::Options{.n = 4096, .peak_per_unit = 90, .allocated_per_unit = 145});
}

// The control: the same map with no view, written on std's iteration with
// no copy of its entries, each key and value quoted in a text grown by
// doubling. Measured in Debug on the final code: a peak of 140.0 bytes an
// entry, 172.0 allocated, in 4123 allocations at 4096 entries (one an
// entry, which the copies above do not make); the bounds about a fifth
// above
TEST(WritersNodeContainers, MapNoViewNoCopiesMemoryPerEntry) {
    using namespace writers_node;
    EXPECT_MEMORY_LINEAR(long_entries, [](const bag<names_map_t>& b) { return json::stringify(b, plain_map_view()).has_value(); },
                         memory_linearity::Options{.n = 4096, .peak_per_unit = 170, .allocated_per_unit = 210});
}

namespace writers_node {
    // a std::list and a std::vector of a number protobuf packs, under a
    // view whose value form over the number would give it ten times
    struct packed_bag {
        std::list<int32_t> a;
        std::vector<int32_t> b;
    };

    int32_t tenfold(const int32_t& v) {
        return v * 10;
    }
}

// protobuf::encode packs a repeated number through the view's value form
// over it, the same bytes whatever the container (DESIGN 1565: the elements
// are of the form's value type, packed when it is packable): both fields are
// one LEN record of the varints 10, 20, 30 (proto3's packed encoding: the
// tag 0x0a, field 1 wire type 2, then 0x12 for field 2, each length 3). On
// 8603b015b the std::list went to the writer's copies first, which wrote each
// copy through the value form as an element of its own, unpacked; on
// 0f1c59b08 both were packed as they lay, 1, 2, 3, the form passed over
TEST(WritersNodeContainers, ProtobufPacksTheFormsNumbersInEveryContainer) {
    using namespace writers_node;
    packed_bag p;
    p.a = {1, 2, 3};
    p.b = {1, 2, 3};
    const mapper_view<int32_t> by(tenfold);
    const mapper_view<packed_bag> v({
        {"a", &packed_bag::a, by, {.number = 1}},
        {"b", &packed_bag::b, by, {.number = 2}},
    });
    const vector<byte> wire = protobuf::encode(p, v);
    const uint8_t expected[] = {0x0a, 0x03, 0x0a, 0x14, 0x1e, 0x12, 0x03, 0x0a, 0x14, 0x1e};
    ASSERT_EQ(wire.size(), sizeof(expected));
    for (size_t i = 0; i < sizeof(expected); ++i) {
        EXPECT_EQ(uint8_t(wire[i]), expected[i]) << "byte " << i;
    }
}

namespace writers_node {
    // A std map whose value is a pair or a tuple of texts under a view of
    // named entries over the value (DESIGN 1528), each entry a getter of
    // one part, or an array of texts under a view whose value form stands
    // over the text: the writer reads the value's parts one after another;
    // the first part's getter erases the map's entry and takes the freed
    // blocks back
    struct parts_state {
        void* m = nullptr;
        void (*erase)(void* m, const std::string& key) = nullptr;
        std::string victim;   // the victim's key
        bool armed = false;
        bool fired = false;
        const char* lo = nullptr;   // the erased value's place in its node
        const char* hi = nullptr;
        int seen_dead = 0;          // a part given from the erased value's place
        int getters = 0;
    };
    parts_state ps;

    std::string first_of(const std::string& key) {
        return "first-" + key;
    }

    std::string second_of(const std::string& key) {
        return "second-" + key;
    }

    // the freed blocks taken back, filled: blocks of the sizes of a node
    // and of its texts, kept to the child's end
    void take_back() {
        static void* kept[256];
        for (int i = 0; i < 256; ++i) {
            const size_t n = size_t(16 + (i % 8) * 16);
            char* q = static_cast<char*>(std::malloc(n));
            for (size_t j = 0; q && j < n; ++j) {
                q[j] = 0x5a;
            }
            kept[i] = q;
        }
    }

    int64_t part_getter(const std::string& s) {
        ++ps.getters;
        const char* at = reinterpret_cast<const char*>(&s);
        if (at >= ps.lo && at < ps.hi) {
            ++ps.seen_dead;
            return 0;
        }
        const int64_t v = int64_t(s.size());
        if (ps.armed && s == first_of(ps.victim)) {
            ps.armed = false;
            ps.fired = true;
            const std::string key = ps.victim;
            ps.erase(ps.m, key);
            take_back();
            collector::force_collect(true);
        }
        return v;
    }

    template<class V>
    int64_t first_part(const V& v) {
        return part_getter(std::get<0>(v));
    }

    template<class V>
    int64_t second_part(const V& v) {
        return part_getter(std::get<1>(v));
    }

    template<class V>
    V parts_value(const std::string& key) {
        if constexpr (requires { std::tuple_size<V>::value; } && !requires { typename V::first_type; } && requires { V{}[0]; }) {
            return V{first_of(key), second_of(key)};
        } else {
            return V(first_of(key), second_of(key));
        }
    }

    template<class M>
    void erase_parts(void* p, const std::string& key) {
        M& m = *static_cast<M*>(p);
        auto it = m.find(key);
        if (it != m.end()) {
            ps.lo = reinterpret_cast<const char*>(&it->second);
            ps.hi = ps.lo + sizeof(it->second);
            m.erase(it);
        }
    }

    template<class M>
    struct parts_bag {
        M m;
        int64_t z = 7;
    };

    // exit codes: 0 every part written from what the map held, nothing of
    // the erased value given; 1 a part given from the erased value's place;
    // 2 the getter never fired; 3 the writer refused or threw; 4 a getter
    // called other than once a part (two entries a value)
    template<class M>
    int run_parts(writer w, bool frames, int victim, const char* kind) {
        walks_by_frames hook(frames);
        parts_bag<M> b;
        for (int i = 0; i < Elements; ++i) {
            b.m.emplace(key_of(i), parts_value<typename M::mapped_type>(key_of(i)));
        }
        using V = typename M::mapped_type;
        auto view = [] {
            if constexpr (requires { V{}[0]; }) {
                // an array: an entry's view is of what it holds, its texts
                const mapper_view<std::string> by(part_getter);
                return mapper_view<parts_bag<M>>({{"m", &parts_bag<M>::m, by}, {"z", &parts_bag<M>::z}});
            } else {
                const mapper_view<V> by({{"a", [](const V& x) { return first_part(x); }}, {"b", [](const V& x) { return second_part(x); }}});
                return mapper_view<parts_bag<M>>({{"m", &parts_bag<M>::m, by}, {"z", &parts_bag<M>::z}});
            }
        };
        const mapper_view<parts_bag<M>> v = view();
        ps = parts_state{};
        ps.m = &b.m;
        ps.erase = &erase_parts<M>;
        ps.victim = key_of(victim);
        ps.armed = true;
        bool threw = false;
        std::string what;
        try {
            if (w == writer::json) {
                auto r = json::stringify(b, v);
                if (!r) {
                    threw = true;
                    what = std::string(r.error().message().as_string_view());
                }
            } else {
                auto r = cbor::encode(b, v);
                if (!r) {
                    threw = true;
                    what = std::string(r.error().message().as_string_view());
                }
            }
        } catch (const std::exception& e) {
            threw = true;
            what = e.what();
        }
        std::printf("PARTS %s %s %s element %d: fired %d getters %d dead %d%s%s\n", name_of(w), kind, frames ? "frames" : "calls", victim, int(ps.fired),
                    ps.getters, ps.seen_dead, threw ? " threw: " : "", what.c_str());
        std::fflush(stdout);
        if (ps.seen_dead) {
            return 1;
        }
        if (threw) {
            return 3;
        }
        if (!ps.fired) {
            return 2;
        }
        if (ps.getters != 2 * Elements) {
            return 4;
        }
        return 0;
    }

    using pair_v = std::pair<std::string, std::string>;
    using tuple_v = std::tuple<std::string, std::string>;
    using array_v = std::array<std::string, 2>;

    constexpr int PartKinds = 6;
    const char* part_kind_of(int k) {
        const char* names[PartKinds] = {"map of pairs", "map of tuples", "map of arrays", "unordered_map of pairs", "unordered_map of tuples", "unordered_map of arrays"};
        return names[k];
    }

    int run_part_kind(int k, writer w, bool frames, int victim) {
        switch (k) {
        case 0: return run_parts<std::map<std::string, pair_v>>(w, frames, victim, part_kind_of(k));
        case 1: return run_parts<std::map<std::string, tuple_v>>(w, frames, victim, part_kind_of(k));
        case 2: return run_parts<std::map<std::string, array_v>>(w, frames, victim, part_kind_of(k));
        case 3: return run_parts<std::unordered_map<std::string, pair_v>>(w, frames, victim, part_kind_of(k));
        case 4: return run_parts<std::unordered_map<std::string, tuple_v>>(w, frames, victim, part_kind_of(k));
        default: return run_parts<std::unordered_map<std::string, array_v>>(w, frames, victim, part_kind_of(k));
        }
    }

    int every_part_case(writer w) {
        GTEST_FLAG_SET(death_test_style, "threadsafe");
        int cases = 0;
        for (int k = 0; k < PartKinds; ++k) {
            for (bool frames : {false, true}) {
                for (int victim : {0, 3}) {
                    EXPECT_EXIT(std::_Exit(run_part_kind(k, w, frames, victim)), ::testing::ExitedWithCode(0), "")
                        << name_of(w) << " " << part_kind_of(k) << (frames ? " frames" : " calls") << " element " << victim;
                    ++cases;
                }
            }
        }
        return cases;
    }
}

// The review's O1 (package 1564, fix round 1, item 5): a std map whose
// value is a pair or a tuple of texts under a view of named entries or an
// array of texts under a value form of the text, the first part's getter
// erasing the map's entry. On 8603b015b the second part's getter was given
// the part in the erased node (exit 1); the writers copy every entry before
// a part is read (package 1576; the entry's value alone, under core's found
// form, before it)
TEST(WritersNodeContainers, JsonFirstPartsGetterErasesItsEntry) {
    EXPECT_EQ(writers_node::every_part_case(writers_node::writer::json), 24);   // 6 kinds x calls, frames x entries 0, 3
}

TEST(WritersNodeContainers, CborFirstPartsGetterErasesItsEntry) {
    EXPECT_EQ(writers_node::every_part_case(writers_node::writer::cbor), 24);
}

namespace writers_node {
    // a std map of numbers to arrays of texts: its own order is the
    // numbers' ("2" before "10"), the order of the keys' texts the reverse
    struct numbered_bag {
        std::map<int64_t, std::array<std::string, 2>> m;
        int64_t z = 7;

        void describe(field_list& f) {
            f.add("m", m);
            f.add("z", z);
        }
    };

    std::string same(const std::string& s) {
        return s;
    }
}

// A view of the record's members alone stands over no type inside the
// map's value: the map is written in its own order, as the type's default
// view writes it; a view whose value form stands over the array's texts
// copies the entries first and writes them in the map's own order too
// (package 1576). On 8603b015b any view of the call took core's found form
// for a composite value: the members' view wrote "10" first; on 4d40850c1
// the view inside the value did, in the order of the keys' texts
TEST(WritersNodeContainers, EveryViewKeepsTheMapsOwnOrder) {
    using namespace writers_node;
    numbered_bag b;
    b.m.emplace(2, std::array<std::string, 2>{"two", "2"});
    b.m.emplace(10, std::array<std::string, 2>{"ten", "10"});
    const mapper_view<numbered_bag> members({{"m", &numbered_bag::m}, {"z", &numbered_bag::z}});
    const mapper_view<std::string> by(same);
    const mapper_view<numbered_bag> inside({{"m", &numbered_bag::m, by}, {"z", &numbered_bag::z}});
    EXPECT_EQ(json::stringify(b).value(), R"({"m":{"2":["two","2"],"10":["ten","10"]},"z":7})");
    EXPECT_EQ(json::stringify(b, members).value(), R"({"m":{"2":["two","2"],"10":["ten","10"]},"z":7})");
    EXPECT_EQ(json::stringify(b, inside).value(), R"({"m":{"2":["two","2"],"10":["ten","10"]},"z":7})");
    auto d = cbor::encode(b);
    auto m = cbor::encode(b, members);
    auto s = cbor::encode(b, inside);
    ASSERT_TRUE(d.has_value());
    ASSERT_TRUE(m.has_value());
    ASSERT_TRUE(s.has_value());
    EXPECT_TRUE(*m == *d);
    EXPECT_TRUE(*s == *d);   // the map's own order: the same entries, "2" first
}
