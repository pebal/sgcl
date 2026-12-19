//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The places of a container's elements json's and cbor's typed walks keep
// across the program's code (package 1507): a getter, a value form or a
// setter of the program runs between the elements, and may erase the
// container's other elements, as std allows for the element it is given.
//
// The writers: a hashed map is written in the order of its keys' texts.
// Core's sorted iteration gathers the place of every value before it calls
// the writer for the first, so the writers now write each entry inside the
// map's own iteration and put the entries in key order after it (json: the
// bytes of the entries moved into order in the text; cbor: the same, the
// shareable objects first met inside the map written when the entries are
// put in order, so that their numbers are those of the order written). The
// vectors and deques the calls wrote by their iteration are written by
// index, the count read again at each element, as the frames write them.
//
// The readers: a vector, a deque and a list of records by value read by the
// frames were made of their count of default elements first, each then read
// where it lay; a setter that erased the later elements left the reading
// filling destroyed ones. Such a sequence is now read inside its own
// read_elements, by the calls' code, which read each element apart and add
// it whole: the frames read what the calls read. A vector or a deque of
// pointers is read by the frames at any depth, the count read again before
// each element is stored: a setter that changes it fails the read.
#include <tests/common/memory_meter.h>
#include <tests/common/small_stack.h>
#include <tests/expected_access.h>
#include <tests/types.h>

#include <sgcl/core/collector.h>
#include <sgcl/core/deque.h>
#include <sgcl/core/field_list.h>
#include <sgcl/core/list.h>
#include <sgcl/core/map.h>
#include <sgcl/core/mapper.h>
#include <sgcl/core/range.h>
#include <sgcl/core/sorted_map.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/cbor.h>
#include <sgcl/encoding/detail/typed_walks.h>
#include <sgcl/encoding/json.h>

#include <algorithm>
#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <iterator>
#include <list>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <tuple>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

using namespace sgcl;
using namespace sgcl::encoding;

namespace kept_places {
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

    constexpr uint64_t Alive = 0xA11CEA11CEull;
    constexpr int64_t First = 1000;   // the smallest id, the element whose code erases the others

    // The state of one run, plain data of the test's own
    int seen_dead = 0;                // a getter or a setter given an element its container destroyed
    bool armed = false;
    int calls = 0;                    // the calls of the program's code at the element First
    int fire_at = 1;                  // armed: the call that erases (cbor's count pass calls a getter first)
    void* bag = nullptr;
    void (*erase)(void*) = nullptr;

    void fire(int64_t id) {
        if (armed && id == First && ++calls == fire_at && bag) {
            armed = false;
            erase(bag);
            collector::force_collect(true);
            collector::force_collect(true);
        }
    }

    void arm(int at) {
        seen_dead = 0;
        calls = 0;
        fire_at = at;
        armed = true;
    }

    void disarm() {
        armed = false;
        bag = nullptr;
    }

    struct sub {
        int64_t x = 0;
        tracked_ptr<sub> next;

        void describe(field_list& f) {
            f.add("x", x);
            f.add("next", next);
        }
    };

    // an element whose destructor marks it (a volatile store, kept in Release)
    struct item {
        tracked_ptr<sub> s;
        int64_t id = 0;
        int64_t tail = 0;
        uint64_t magic = Alive;

        item() = default;
        item(const item&) = default;
        item(item&&) = default;
        item& operator=(const item&) = default;
        item& operator=(item&&) = default;
        ~item() {
            *static_cast<volatile uint64_t*>(&magic) = 0xDEADull;
        }

        void describe(field_list& f) {
            f.add("s", s);
            f.add("id", id);
            f.add("tail", tail);
        }
    };

    void look(const item& i) {
        if (i.magic != Alive) {
            ++seen_dead;
        }
    }

    template<class C>
    struct bag_of {
        int64_t tag = 0;
        C l;

        void describe(field_list& f) {
            f.add("tag", tag);
            f.add("l", l);
        }
    };

    template<class C>
    constexpr bool IsKeyed = requires { typename C::mapped_type; };

    template<class C>
    auto key_of(int64_t id) {
        using K = typename C::key_type;
        if constexpr (std::is_same_v<K, string>) {
            return string("k" + std::to_string(id));
        } else {
            return K(id);
        }
    }

    template<class E>
    int64_t id_of(const E& e) {
        if constexpr (std::is_same_v<E, item>) {
            return e.id;
        } else {
            return e ? e->id.v : -1;
        }
    }

    // every element but First erased: a map's other entries, a list's
    // other nodes, a deque's and a vector's last ones (std leaves the one
    // the code was given valid)
    template<class C>
    void erase_others(void* p) {
        auto& b = *static_cast<bag_of<C>*>(p);
        if constexpr (IsKeyed<C>) {
            for (int64_t id = First + 1; id < First + 256; ++id) {
                b.l.erase(key_of<C>(id));
            }
        } else if constexpr (requires { b.l.remove_if([](const auto&) noexcept { return false; }); }) {
            b.l.remove_if([](const auto& e) noexcept { return id_of(e) != First; });
        } else {
            while (b.l.size() > 1) {
                b.l.pop_back();
            }
        }
    }

    template<class C>
    void fill(bag_of<C>& b, size_t n) {
        b.tag = 5;
        for (size_t i = 0; i < n; ++i) {
            item e;
            e.s = make_tracked<sub>();
            e.s->next = make_tracked<sub>();
            e.id = First + int64_t(i);
            e.tail = 5000 + int64_t(i);
            if constexpr (IsKeyed<C>) {
                b.l.try_emplace(key_of<C>(e.id), e);
            } else {
                b.l.push_back(e);
            }
        }
    }

    // the entries a writing inside the map's own iteration writes before
    // the code of First erases the others: those its iteration meets up to
    // First (the map unchanged before the writing, so its order is this)
    template<class C>
    size_t written_by_its_iteration(const bag_of<C>& b) {
        size_t n = 0;
        for (const auto& kv : b.l) {
            ++n;
            if (kv.second.id == First) {
                break;
            }
        }
        return n;
    }

    // ------------------------------------------------------------ writers

    template<class C>
    mapper_view<bag_of<C>> getter_view() {
        const mapper_view<item> it({
            {"s", &item::s},
            {"id", [](const item& i) {
                 look(i);
                 const auto read_first = i.id;   // read first: the code below may destroy it (DESIGN 1667)
                 fire(i.id);
                 return read_first;
             }},
            {"tail", &item::tail},
        });
        return mapper_view<bag_of<C>>({{"tag", &bag_of<C>::tag}, {"l", &bag_of<C>::l, it}});
    }

    // each element written as its tail, through the value form
    template<class C>
    mapper_view<bag_of<C>> value_form_view() {
        const mapper_view<item> it([](const item& i) {
            look(i);
            const auto read_first = i.tail;   // read first: the code below may destroy it (DESIGN 1667)
            fire(i.id);
            return read_first;
        });
        return mapper_view<bag_of<C>>({{"tag", &bag_of<C>::tag}, {"l", &bag_of<C>::l, it}});
    }

    struct written {
        int dead = -1;
        bool ok = false;
        std::string text;
    };

    template<class C>
    written json_write(size_t n, bool value_form, const json::style& s) {
        written w;
        off_frame([&] {
            bag_of<C> b;
            fill(b, n);
            bag = &b;
            erase = &erase_others<C>;
            arm(1);
            auto r = value_form ? json::stringify(b, value_form_view<C>(), s) : json::stringify(b, getter_view<C>(), s);
            disarm();
            w.dead = seen_dead;
            w.ok = r.has_value();
            w.text = r ? std::string(r->as_string_view()) : std::string(r.error().message().as_string_view());
        });
        collector::force_collect(true);
        return w;
    }

    template<class C>
    size_t expected_written(size_t n) {
        size_t e = 0;
        off_frame([&] {
            bag_of<C> b;
            fill(b, n);
            e = written_by_its_iteration(b);
        });
        return e;
    }

    // The keys of the object "l" of a json text in their order, each with
    // its value's tail (a record's "tail", or the value itself)
    std::vector<std::pair<std::string, int64_t>> json_entries(const std::string& text, bool value_form) {
        std::vector<std::pair<std::string, int64_t>> out;
        auto j = json::parse(string_view(text));
        EXPECT_TRUE(j.has_value()) << text.substr(0, 200);
        if (!j) {
            return out;
        }
        for (const json::member& m : (*j)["l"].members()) {
            const json& v = value_form ? m.value : m.value["tail"];
            auto t = v.as<int64_t>();
            out.emplace_back(std::string(m.key.as_string_view()), t ? *t : -1);
        }
        return out;
    }

    template<class C>
    void json_writer_case(const char* name) {
        for (size_t n : {size_t(8), size_t(64)}) {
            const size_t expected = expected_written<C>(n);
            for (bool value_form : {false, true}) {
                for (bool sorted : {true, false}) {
                    for (uint8_t indent : {uint8_t(0), uint8_t(2)}) {
                        json::style s;
                        s.indent = indent;
                        s.sort_keys = sorted;
                        const written w = json_write<C>(n, value_form, s);
                        const std::string how = std::string(name) + " n=" + std::to_string(n) + (value_form ? " value form" : " getter") +
                                                (sorted ? " sorted" : " unsorted") + (indent ? " pretty" : " compact");
                        std::printf("KEPT json writer %s: seen_dead %d\n", how.c_str(), w.dead);
                        EXPECT_EQ(w.dead, 0) << how << ": the code was given an entry the map had destroyed";
                        ASSERT_TRUE(w.ok) << how << ": " << w.text;
                        const auto es = json_entries(w.text, value_form);
                        EXPECT_EQ(es.size(), expected) << how;
                        for (size_t i = 0; i < es.size(); ++i) {
                            // each entry's value is its own (written from a live element)
                            const std::string id = es[i].first.substr(es[i].first[0] == 'k' ? 1 : 0);
                            EXPECT_EQ(es[i].second, std::stoll(id) + 4000) << how << " " << es[i].first;
                            if (sorted && i) {
                                EXPECT_LT(es[i - 1].first, es[i].first) << how;
                            }
                        }
                    }
                }
            }
        }
    }

    template<class C>
    void cbor_writer_case(const char* name) {
        using K = typename C::key_type;
        for (size_t n : {size_t(8), size_t(64)}) {
            const size_t expected = expected_written<C>(n);
            for (bool value_form : {false, true}) {
                int dead = -1;
                std::vector<byte> bytes;
                std::string failed;
                off_frame([&] {
                    bag_of<C> b;
                    fill(b, n);
                    bag = &b;
                    erase = &erase_others<C>;
                    arm(2);   // the count pass calls the code once first; the writing's call erases
                    auto r = value_form ? cbor::encode(b, value_form_view<C>()) : cbor::encode(b, getter_view<C>());
                    disarm();
                    dead = seen_dead;
                    if (r) {
                        bytes.assign(r->begin(), r->end());
                    } else {
                        failed = std::string(r.error().message().as_string_view());
                    }
                });
                collector::force_collect(true);
                const std::string how = std::string(name) + " n=" + std::to_string(n) + (value_form ? " value form" : " getter");
                std::printf("KEPT cbor writer %s: seen_dead %d\n", how.c_str(), dead);
                EXPECT_EQ(dead, 0) << how << ": the code was given an entry the map had destroyed";
                ASSERT_TRUE(failed.empty()) << how << ": " << failed;
                // a well-formed map (its head the entries written), each
                // value its own
                const span<const byte> in(bytes.data(), bytes.size());
                if (value_form) {
                    auto back = cbor::decode<bag_of<sorted_map<K, int64_t>>>(in);
                    ASSERT_TRUE(back.has_value()) << how << ": " << back.error().message();
                    EXPECT_EQ(back->l.size(), expected) << how;
                    for (const auto& [k, v] : back->l) {
                        (void)k;
                        EXPECT_GE(v, 5000) << how;
                    }
                } else {
                    auto back = cbor::decode<bag_of<sorted_map<K, item>>>(in);
                    ASSERT_TRUE(back.has_value()) << how << ": " << back.error().message();
                    EXPECT_EQ(back->l.size(), expected) << how;
                    for (const auto& [k, v] : back->l) {
                        EXPECT_TRUE(k == key_of<C>(v.id)) << how;
                        EXPECT_EQ(v.tail, v.id + 4000) << how;
                    }
                }
            }
        }
    }

    // ------------------------------------------------------------ readers

    template<class C>
    void set_tag(bag_of<C>& b, int64_t v) {
        b.tag = v;
        bag = &b;
        erase = &erase_others<C>;
    }

    void set_id(item& i, int64_t v) {
        look(i);
        i.id = v;
        fire(v);
    }

    // records by value: the id through a setter that erases the others
    template<class C>
    mapper<bag_of<C>> value_mapper() {
        const mapper<sub> s({{"x", &sub::x, &sub::x}, {"next", &sub::next, &sub::next}});
        const mapper<item> it({
            {"s", &item::s, &item::s, s},
            {"id", set_id, [](const item& i) { return i.id; }},
            {"tail", &item::tail, &item::tail},
        });
        return mapper<bag_of<C>>({
            {"tag", set_tag<C>, [](const bag_of<C>& b) { return b.tag; }},
            {"l", &bag_of<C>::l, &bag_of<C>::l, it},
        });
    }

    template<class C>
    std::string shape(const bag_of<C>& b) {
        std::string s;
        for (const auto& e : b.l) {
            if constexpr (std::is_same_v<std::remove_cvref_t<decltype(e)>, item>) {
                s += std::to_string(e.id) + ":" + std::to_string(e.tail) + " ";
            } else {
                s += e ? std::to_string(e->id.v) + ":" + std::to_string(e->tail) + " " : std::string("null ");
            }
        }
        return s;
    }

    struct read_result {
        int dead = -1;
        bool ok = false;
        errc code{};
        std::string message;
        std::string path;
        std::string shape;
    };

    template<class C, class T>
    void take(read_result& r, const T& got) {
        r.ok = got.has_value();
        if (got) {
            r.shape = shape(*got);
        } else {
            r.code = got.error().code();
            r.message = std::string(got.error().message().as_string_view());
            r.path = std::string(got.error().path().as_string_view());
        }
    }

    enum class reader : uint8_t { parse, as, decode };

    const char* reader_name(reader w) {
        return w == reader::parse ? "json::parse" : w == reader::as ? "json::as" : "cbor::decode";
    }

    // The input of a bag of n elements as each format writes it, and its
    // read by `w` through m, armed when `armed_read` (the erasing setter)
    template<class C, class M>
    read_result read_bag(reader w, size_t n, const M& m, bool erasing) {
        std::string text;
        json doc;
        std::vector<byte> bytes;
        off_frame([&] {
            bag_of<C> src;
            if constexpr (std::is_same_v<typename C::value_type, item>) {
                fill(src, n);
            } else {
                src.tag = 5;
                for (size_t i = 0; i < n; ++i) {
                    typename C::value_type e = make_tracked<typename C::value_type::element_type>();
                    e->id.v = First + int64_t(i);
                    e->tail = 5000 + int64_t(i);
                    src.l.push_back(e);
                }
            }
            text = std::string(value_of(json::stringify(src)).as_string_view());
            doc = value_of(json::parse(string_view(text)));
            auto b = value_of(cbor::encode(src));
            bytes.assign(b.begin(), b.end());
        });
        read_result r;
        off_frame([&] {
            if (erasing) {
                arm(1);
            }
            if (w == reader::parse) {
                take<C>(r, json::parse(string_view(text), m));
            } else if (w == reader::as) {
                take<C>(r, doc.as(m));
            } else {
                take<C>(r, cbor::decode(span<const byte>(bytes.data(), bytes.size()), m));
            }
            disarm();
            r.dead = seen_dead;
        });
        collector::force_collect(true);
        return r;
    }

    template<class C>
    void value_readers_case(const char* name) {
        const mapper<bag_of<C>> m = value_mapper<C>();
        for (reader w : {reader::parse, reader::as, reader::decode}) {
            read_result by[2];
            for (bool frames : {false, true}) {
                walks_by_frames hook(frames);
                by[frames] = read_bag<C>(w, 64, m, true);
                std::printf("KEPT %s %s by %s: seen_dead %d, read %s\n", reader_name(w), name, frames ? "frames" : "calls", by[frames].dead,
                            by[frames].ok ? by[frames].shape.substr(0, 40).c_str() : by[frames].message.c_str());
                EXPECT_EQ(by[frames].dead, 0) << reader_name(w) << " " << name << " " << frames << ": a setter was given an element its container had destroyed";
                EXPECT_TRUE(by[frames].ok) << reader_name(w) << " " << name << " " << frames << ": " << by[frames].message;
            }
            // the calls read each element apart and add it whole: the
            // setter of the first finds no later element to erase, and all
            // 64 are read; the frames read what the calls read
            EXPECT_EQ(by[0].shape.size(), by[1].shape.size()) << reader_name(w) << " " << name;
            EXPECT_EQ(by[0].shape, by[1].shape) << reader_name(w) << " " << name;
            size_t elements = 0;
            for (char c : by[1].shape) {
                elements += c == ' ';
            }
            EXPECT_EQ(elements, 64u) << reader_name(w) << " " << name;
        }
    }

    // ------------------------------------------------------------ pointers

    // An id read from a text whose reading erases the others (from_text:
    // the setter of a type of the program's own, which reaches below a
    // pointer where an entry's view does not: the graph formats read an
    // object under the call's view alone)
    struct fid {
        int64_t v = 0;

        string to_text() const {
            return string(std::to_string(v));
        }

        static optional<fid> from_text(const string& s) {
            fid f{std::stoll(std::string(s.as_string_view()))};
            fire(f.v);
            return f;
        }
    };

    struct pitem {
        fid id;
        int64_t tail = 0;

        void describe(field_list& f) {
            f.add("id", id);
            f.add("tail", tail);
        }
    };

    template<class C>
    mapper<bag_of<C>> pointer_mapper() {
        return mapper<bag_of<C>>({
            {"tag", set_tag<C>, [](const bag_of<C>& b) { return b.tag; }},
            {"l", &bag_of<C>::l, &bag_of<C>::l},
        });
    }

    // A vector or a deque of pointers by frames: the count read again
    // before each element is stored. A setter that changes it fails the
    // read (by calls, its elements read apart, the same setter changes
    // nothing of what is read: the one place where the depth decides the
    // result, stated on the pages); a setter that leaves the container
    // alone reads what the calls read
    template<class C>
    void pointer_readers_case(const char* name, bool indexed) {
        const mapper<bag_of<C>> m = pointer_mapper<C>();
        for (reader w : {reader::parse, reader::as, reader::decode}) {
            read_result erasing[2], calm[2];
            for (bool frames : {false, true}) {
                walks_by_frames hook(frames);
                erasing[frames] = read_bag<C>(w, 64, m, true);
                calm[frames] = read_bag<C>(w, 64, m, false);
                std::printf("KEPT %s %s by %s: %s\n", reader_name(w), name, frames ? "frames" : "calls",
                            erasing[frames].ok ? erasing[frames].shape.substr(0, 40).c_str() : erasing[frames].message.c_str());
            }
            const std::string how = std::string(reader_name(w)) + " " + name;
            EXPECT_TRUE(calm[0].ok) << how << ": " << calm[0].message;
            EXPECT_TRUE(calm[1].ok) << how << ": " << calm[1].message;
            EXPECT_EQ(calm[0].shape, calm[1].shape) << how;
            EXPECT_TRUE(erasing[0].ok) << how << ": " << erasing[0].message;
            EXPECT_EQ(erasing[0].shape, calm[0].shape) << how;
            if (indexed) {
                EXPECT_FALSE(erasing[1].ok) << how << ": read " << erasing[1].shape.substr(0, 60);
                EXPECT_EQ(erasing[1].code, errc::unsupported_value) << how;
                EXPECT_NE(erasing[1].message.find("changed the count of a container being read"), std::string::npos) << how << ": " << erasing[1].message;
                EXPECT_EQ(erasing[1].path, "/l/1") << how;
            } else {
                EXPECT_TRUE(erasing[1].ok) << how << ": " << erasing[1].message;
                EXPECT_EQ(erasing[1].shape, calm[0].shape) << how;
            }
        }
    }
}

namespace kept_places {
    // ------------------------------------------------------------ the writers' vectors by calls

    // A vector or a deque of records whose first element's getter erases
    // the others, written by the calls (the bag at the top: its level by
    // calls) and by the frames (the hook): json writes it to its end, never
    // past it; cbor, whose head says the count already written, fails
    template<class C>
    void writers_by_index_case(const char* name) {
        for (bool frames : {false, true}) {
            walks_by_frames hook(frames);
            json::style s;
            const written j = json_write<C>(64, false, s);
            int dead = -1;
            std::string failed;
            off_frame([&] {
                bag_of<C> b;
                fill(b, 64);
                bag = &b;
                erase = &erase_others<C>;
                arm(2);
                auto r = cbor::encode(b, getter_view<C>());
                disarm();
                dead = seen_dead;
                failed = r ? std::string() : std::string(r.error().message().as_string_view());
            });
            collector::force_collect(true);
            const std::string how = std::string(name) + (frames ? " by frames" : " by calls");
            std::printf("KEPT writers by index %s: json seen_dead %d, cbor seen_dead %d %s\n", how.c_str(), j.dead, dead, failed.c_str());
            EXPECT_EQ(j.dead, 0) << how;
            ASSERT_TRUE(j.ok) << how << ": " << j.text;
            EXPECT_EQ(j.text, "{\"tag\":5,\"l\":[{\"s\":{\"x\":0,\"next\":{\"x\":0,\"next\":null}},\"id\":1000,\"tail\":5000}]}") << how;
            EXPECT_EQ(dead, 0) << how;
            EXPECT_EQ(failed, "a vector shortened while it was written") << how;
        }
    }

    // ------------------------------------------------------------ the bytes of an unchanged map

    struct jrandom {
        uint64_t s;
        uint64_t next() {
            s ^= s << 13;
            s ^= s >> 7;
            s ^= s << 17;
            return s;
        }
        size_t below(size_t n) {
            return size_t(next() % n);
        }
    };

    // a key of the characters whose order or escapes differ: a quote, a
    // backslash, '<' (escaped by escape_html), a control character and
    // two bytes of UTF-8 above 0x7f
    std::string random_key(jrandom& r) {
        static const char* const pieces[] = {"a", "b", "Z", "0", "9", "\"", "\\", "<", "&", "\x01", "\xc3\xa9", "\xe2\x82\xac", " "};
        std::string k;
        const size_t n = r.below(7);
        for (size_t i = 0; i < n; ++i) {
            k += pieces[r.below(sizeof(pieces) / sizeof(pieces[0]))];
        }
        return k;
    }

    template<class M>
    struct dvalue {
        int64_t a = 0;
        string s;
        M inner;   // a hashed map inside a hashed map's entry, or its sorted twin

        void describe(field_list& f) {
            f.add("a", a);
            f.add("s", s);
            f.add("inner", inner);
        }
    };

    template<class M>
    struct dholder {
        M m;
        int64_t z = 7;

        void describe(field_list& f) {
            f.add("m", m);
            f.add("z", z);
        }
    };

    using dvalue_h = dvalue<map<string, int64_t>>;
    using dvalue_s = dvalue<sorted_map<string, int64_t>>;

    template<class D>
    D random_value(jrandom& r, std::vector<std::pair<std::string, int64_t>>& inner) {
        D d;
        d.a = int64_t(r.next() % 2000) - 1000;
        d.s = string(random_key(r));
        for (const auto& [k, v] : inner) {
            d.inner.insert_or_assign(string(k), v);
        }
        return d;
    }

    template<class D>
    mapper_view<D> doubling_view() {
        return mapper_view<D>({
            {"a", [](const D& d) { return d.a * 2; }},
            {"s", &D::s},
            {"inner", &D::inner},
        });
    }
}

// ---------------------------------------------------------------- the writers' hashed maps

// A getter or a value form of an entry of a hashed map that erases the
// other entries while the map is written (64 entries: past the 16 core's
// sorted iteration gathers on the stack; 8 below it), json's typed writer
// with sort_keys (its default) and without, compact and indented, text keys
// and integer keys: no entry is written from a destroyed element. Written
// in key order, the entries are those the map's iteration met up to the
// erasing one. On the base, sorted: 63 of 64 (7 of 8) given destroyed
// entries; unsorted the control, the map's own iteration
TEST(KeptPlaces, JsonWriterThroughAHashedMapAnEntryErasesTheOthers) {
    using namespace kept_places;
    json_writer_case<map<int32_t, item>>("integer keys");
    json_writer_case<map<string, item>>("text keys");
}

// The same for cbor's graph writer: the map's head the entries written, so
// that the bytes read back
TEST(KeptPlaces, CborWriterThroughAHashedMapAnEntryErasesTheOthers) {
    using namespace kept_places;
    cbor_writer_case<map<int32_t, item>>("integer keys");
    cbor_writer_case<map<string, item>>("text keys");
}

// ---------------------------------------------------------------- the readers' sequences

// A setter of the first element of a list, a deque or a vector of records
// that erases the later elements while the sequence is read, by json's two
// typed readers (json::parse<T>: JsonTypedReader; json::as<T>:
// JsonDomReader) and cbor's graph reader, by calls and by frames (the hook):
// no setter is given a destroyed element and the frames read what the calls
// read. On the base the frames gave the setters destroyed elements
TEST(KeptPlaces, ReadersOfRecordsByValueAsTheCalls) {
    using namespace kept_places;
    value_readers_case<sgcl::list<item>>("list");
    value_readers_case<sgcl::deque<item>>("deque");
    value_readers_case<sgcl::vector<item>>("vector");
}

// A vector and a deque of pointers, by frames: a setter that changes the
// count of the container being read fails the read; a list of pointers is
// read by the calls' code, as records by value are
TEST(KeptPlaces, ReadersOfPointersFailWhereASetterChangesTheCount) {
    using namespace kept_places;
    pointer_readers_case<sgcl::vector<tracked_ptr<pitem>>>("vector of pointers", true);
    pointer_readers_case<sgcl::deque<tracked_ptr<pitem>>>("deque of pointers", true);
    pointer_readers_case<sgcl::list<tracked_ptr<pitem>>>("list of pointers", false);
}

// The vectors and deques the writers' calls wrote by their iteration: a
// getter that erases the later elements left the calls writing destroyed
// ones (63 of 64 on the base); by index, the count read again, as the
// frames write them
TEST(KeptPlaces, WritersOfVectorsByIndexAfterAGetterShrinks) {
    using namespace kept_places;
    writers_by_index_case<sgcl::vector<item>>("vector");
    writers_by_index_case<sgcl::deque<item>>("deque");
}

// A hashed map nobody changes is written as the base wrote it: in the
// order of its keys' texts, byte by byte as unsigned characters. The
// oracle is a sorted map of the same entries keyed by the same texts
// (sgcl::less orders a string so: its own iteration), whose bytes do not
// depend on the change. Text keys of quotes, backslashes, '<', control
// characters and UTF-8; integer keys of one to six digits and a sign (the
// text "10" before "9"); 0, 1, 16, 17 and 200 entries; values holding a
// hashed map of their own; compact, indented, escape_html; with a view of
// a getter and without. Run on the base too (the old-code run), where the
// same oracle holds
TEST(KeptPlaces, JsonWriterHashedMapBytesAsTheSortedMap) {
    using namespace kept_places;
    jrandom r{0x2545F4914F6CDD1Dull};
    size_t compared = 0;
    for (int round = 0; round < 60; ++round) {
        static const size_t sizes[] = {0, 1, 16, 17, 200};
        const size_t n = sizes[round % 5];
        dholder<map<string, dvalue_h>> th;
        dholder<sorted_map<string, dvalue_s>> ts;
        dholder<map<int32_t, dvalue_h>> ih;
        dholder<sorted_map<string, dvalue_s>> is;
        for (size_t i = 0; i < n; ++i) {
            std::vector<std::pair<std::string, int64_t>> inner;
            for (size_t k = r.below(20); k-- > 0;) {
                inner.emplace_back(random_key(r), int64_t(r.next() % 100));
            }
            const uint64_t seed = r.next();
            jrandom a{seed | 1}, b{seed | 1};
            const std::string key = random_key(r);
            th.m.insert_or_assign(string(key), random_value<dvalue_h>(a, inner));
            ts.m.insert_or_assign(string(key), random_value<dvalue_s>(b, inner));
            const int32_t ik = int32_t(r.next() % 2000001) - 1000000;
            jrandom c{seed | 1}, d{seed | 1};
            ih.m.insert_or_assign(ik, random_value<dvalue_h>(c, inner));
            is.m.insert_or_assign(string(std::to_string(ik)), random_value<dvalue_s>(d, inner));
        }
        json::style styles[4];
        styles[1].indent = 2;
        styles[2].escape_html = true;
        styles[3].indent = 3;
        styles[3].escape_html = true;
        for (const json::style& s : styles) {
            EXPECT_EQ(value_of(json::stringify(th, s)), value_of(json::stringify(ts, s))) << round;
            EXPECT_EQ(value_of(json::stringify(ih, s)), value_of(json::stringify(is, s))) << round;
            EXPECT_EQ(value_of(json::stringify(th, doubling_view<dvalue_h>(), s)), value_of(json::stringify(ts, doubling_view<dvalue_s>(), s))) << round;
            EXPECT_EQ(value_of(json::stringify(ih, doubling_view<dvalue_h>(), s)), value_of(json::stringify(is, doubling_view<dvalue_s>(), s))) << round;
            compared += 4;
        }
    }
    EXPECT_EQ(compared, 960u);
}

namespace kept_places {
    // objects a graph shares across a hashed map's entries
    struct cobj {
        int64_t v = 0;
        tracked_ptr<cobj> link;

        void describe(field_list& f) {
            f.add("v", v);
            f.add("link", link);
        }
    };

    template<class M>
    struct centry {
        int64_t a = 0;
        tracked_ptr<cobj> p;
        tracked_ptr<cobj> q;
        M inner;   // a hashed map inside a hashed map's entry, or its sorted twin

        void describe(field_list& f) {
            f.add("a", a);
            f.add("p", p);
            f.add("q", q);
            f.add("inner", inner);
        }
    };

    using centry_h = centry<map<string, tracked_ptr<cobj>>>;
    using centry_s = centry<sorted_map<string, tracked_ptr<cobj>>>;

    // an object met before the map, the map, one met after it
    template<class M>
    struct crec {
        tracked_ptr<cobj> before;
        M m;
        tracked_ptr<cobj> after;

        void describe(field_list& f) {
            f.add("before", before);
            f.add("m", m);
            f.add("after", after);
        }
    };

    // The objects of one graph: some linked to others or to themselves
    vector<tracked_ptr<cobj>> pool_of(jrandom& r, size_t n) {
        vector<tracked_ptr<cobj>> pool;
        for (size_t i = 0; i < n; ++i) {
            pool.push_back(make_tracked<cobj>());
            pool.back()->v = int64_t(i);
        }
        for (auto& o : pool) {
            if (r.below(3)) {
                o->link = pool[r.below(n)];
            }
        }
        return pool;
    }

    tracked_ptr<cobj> pick(jrandom& r, const vector<tracked_ptr<cobj>>& pool) {
        const size_t i = r.below(pool.size() + 1);
        return i == pool.size() ? tracked_ptr<cobj>() : pool[i];
    }

    // Whether two graphs are the same graph: every pointer of a leads to the
    // object of b the same pointer of b leads to, one to one
    struct same_graph {
        std::vector<std::pair<const cobj*, const cobj*>> seen;
        bool ok = true;

        void object(const cobj* a, const cobj* b) {
            if (!a || !b) {
                ok = ok && !a && !b;
                return;
            }
            for (auto& [x, y] : seen) {
                if (x == a || y == b) {
                    ok = ok && x == a && y == b;
                    return;
                }
            }
            seen.emplace_back(a, b);
            ok = ok && a->v == b->v;
            object(a->link.get(), b->link.get());
        }
    };
}

// The bytes of a graph whose objects a hashed map's entries share are the
// base's: the shareable objects numbered in the order the bytes hold them
// (tag 28 the first time, tag 29 and its number after). The oracle is the
// same graph with sorted maps (text keys: the same order; integer keys of
// four digits, whose numbers and texts order alike), the same objects:
// first met inside the map and referenced after it, first met before it
// and referenced inside, shared between two entries, inside a hashed map
// of an entry, a cycle. Each read back by cbor's reader into the same
// graph. Run on the base too (the old-code run)
TEST(KeptPlaces, CborWriterHashedMapBytesAsTheSortedMap) {
    using namespace kept_places;
    jrandom r{0x9E3779B97F4A7C15ull};
    size_t shared_graphs = 0;
    for (int round = 0; round < 200; ++round) {
        const auto pool = pool_of(r, 1 + r.below(10));
        crec<map<string, centry_h>> th;
        crec<sorted_map<string, centry_s>> ts;
        crec<map<int32_t, centry_h>> ih;
        crec<sorted_map<int32_t, centry_s>> is;
        th.before = ts.before = ih.before = is.before = pick(r, pool);
        th.after = ts.after = ih.after = is.after = pick(r, pool);
        const size_t n = r.below(4) == 0 ? 20 + r.below(30) : r.below(8);
        for (size_t i = 0; i < n; ++i) {
            centry_h h;
            centry_s s;
            h.a = s.a = int64_t(i);
            h.p = s.p = pick(r, pool);
            h.q = s.q = pick(r, pool);
            for (size_t k = r.below(5); k-- > 0;) {
                const std::string key = random_key(r);
                const tracked_ptr<cobj> o = pick(r, pool);
                h.inner.insert_or_assign(string(key), o);
                s.inner.insert_or_assign(string(key), o);
            }
            const std::string key = random_key(r);
            th.m.insert_or_assign(string(key), h);
            ts.m.insert_or_assign(string(key), s);
            const int32_t ik = int32_t(1000 + r.below(9000));
            ih.m.insert_or_assign(ik, h);
            is.m.insert_or_assign(ik, s);
        }
        const auto bth = value_of(cbor::encode(th));
        const auto bts = value_of(cbor::encode(ts));
        const auto bih = value_of(cbor::encode(ih));
        const auto bis = value_of(cbor::encode(is));
        EXPECT_TRUE(std::equal(bth.begin(), bth.end(), bts.begin(), bts.end())) << round;
        EXPECT_TRUE(std::equal(bih.begin(), bih.end(), bis.begin(), bis.end())) << round;
        shared_graphs += std::find(bth.begin(), bth.end(), byte(0xd8)) != bth.end();
        // read back: the same graph
        auto back = cbor::decode<crec<sorted_map<string, centry_s>>>(span<const byte>(bth.data(), bth.size()));
        ASSERT_TRUE(back.has_value()) << round << ": " << back.error().message();
        same_graph g;
        g.object(ts.before.get(), back->before.get());
        g.object(ts.after.get(), back->after.get());
        ASSERT_EQ(back->m.size(), ts.m.size()) << round;
        auto x = ts.m.begin();
        auto y = back->m.begin();
        for (; x != ts.m.end(); ++x, ++y) {
            EXPECT_EQ(x->first, y->first) << round;
            g.object(x->second.p.get(), y->second.p.get());
            g.object(x->second.q.get(), y->second.q.get());
            ASSERT_EQ(x->second.inner.size(), y->second.inner.size()) << round;
            auto u = x->second.inner.begin();
            auto w = y->second.inner.begin();
            for (; u != x->second.inner.end(); ++u, ++w) {
                g.object(u->second.get(), w->second.get());
            }
        }
        EXPECT_TRUE(g.ok) << round;
    }
    std::printf("KEPT cbor graphs with shared objects: %zu of 200\n", shared_graphs);
    EXPECT_GT(shared_graphs, 100u);
}

namespace kept_places {
    struct nobj {
        int64_t v = 0;
        static inline int made = 0;

        nobj() {
            ++made;
        }
        nobj(const nobj& o) : v(o.v) {
            ++made;
        }
        nobj& operator=(const nobj&) = default;

        void describe(field_list& f) {
            f.add("v", v);
        }
    };
}

// An array of nulls into a vector of pointers makes no object, by frames as
// by calls: an object made before its item is read would be memory the
// input does not hold (a million nulls a million objects)
TEST(KeptPlaces, AnArrayOfNullsMakesNoObject) {
    using namespace kept_places;
    std::string text = "{\"tag\":1,\"l\":[";
    for (int i = 0; i < 1000; ++i) {
        text += i ? ",null" : "null";
    }
    text += "]}";
    const json doc = value_of(json::parse(string_view(text)));
    std::vector<byte> bytes{byte(0xa2), byte(0x63), byte('t'), byte('a'), byte('g'), byte(0x01), byte(0x61), byte('l'), byte(0x99), byte(0x03), byte(0xe8)};
    bytes.insert(bytes.end(), 1000, byte(0xf6));
    (void)value_of(json::stringify(nobj{}));   // the type's table made first (describe on a probe)
    for (bool frames : {false, true}) {
        walks_by_frames hook(frames);
        for (reader w : {reader::parse, reader::as, reader::decode}) {
            nobj::made = 0;
            size_t n = 0;
            if (w == reader::parse) {
                n = value_of(json::parse<bag_of<sgcl::vector<tracked_ptr<nobj>>>>(string_view(text))).l.size();
            } else if (w == reader::as) {
                n = value_of(doc.as<bag_of<sgcl::vector<tracked_ptr<nobj>>>>()).l.size();
            } else {
                n = value_of(cbor::decode<bag_of<sgcl::vector<tracked_ptr<nobj>>>>(span<const byte>(bytes.data(), bytes.size()))).l.size();
            }
            EXPECT_EQ(n, 1000u) << reader_name(w) << " " << frames;
            EXPECT_EQ(nobj::made, 0) << reader_name(w) << " " << frames;
        }
    }
}

// ---------------------------------------------------------------- depth

namespace kept_places {
#if defined(NDEBUG)
    constexpr size_t Small = 128 * 1024;
#else
    constexpr size_t Small = 4 * 128 * 1024;   // a build with assertions keeps every local in a slot of its own
#endif
    constexpr size_t Painted = Small - 28 * 1024;

    // The region below the caller's frame painted, its lowest byte's address
    SGCL_NOINLINE uintptr_t paint() {
        auto* b = static_cast<volatile unsigned char*>(__builtin_alloca(Painted));
        for (size_t i = 0; i < Painted; ++i) {
            b[i] = 0xA5;
        }
        return uintptr_t(b);
    }

#if defined(__has_feature)
#if __has_feature(address_sanitizer)
#define KEPT_PLACES_NO_ASAN __attribute__((no_sanitize("address")))
#endif
#endif
#ifndef KEPT_PLACES_NO_ASAN
#define KEPT_PLACES_NO_ASAN
#endif

    KEPT_PLACES_NO_ASAN size_t untouched(uintptr_t low) {
        const auto* b = reinterpret_cast<const volatile unsigned char*>(low);
        size_t i = 0;
        while (i < Painted && b[i] == 0xA5) {
            ++i;
        }
        return i;
    }

    // The bytes of stack f took below this frame, on the small thread: the
    // painted region's bytes it wrote
    template<class F>
    SGCL_NOINLINE size_t stack_used(F&& f) {
        volatile char here = 0;
        const uintptr_t low = paint();
        f();
        return size_t(uintptr_t(&here) - (low + untouched(low)));
    }

    // records nesting through hashed maps of three entries: one leads on,
    // two are leaves
    struct hnode {
        int32_t v = 0;
        map<int32_t, tracked_ptr<hnode>> by;

        void describe(field_list& f) {
            f.add("v", v);
            f.add("by", by).omit_empty();
        }
    };

    tracked_ptr<hnode> hnode_of(size_t n) {
        tracked_ptr<hnode> head;
        for (size_t i = 0; i < n; ++i) {
            tracked_ptr<hnode> c = make_tracked<hnode>();
            c->v = int32_t(i);
            if (head) {
                c->by.insert_or_assign(int32_t(10), head);
                c->by.insert_or_assign(int32_t(9), make_tracked<hnode>());
                c->by.insert_or_assign(int32_t(100), make_tracked<hnode>());
            }
            head = c;
        }
        return head;
    }

    struct outcome {
        bool ok = false;
        errc code{};
        std::string message;
    };

    template<class T, class E>
    outcome outcome_of(const expected<T, E>& r) {
        outcome o;
        o.ok = r.has_value();
        if (!r) {
            o.code = r.error().code();
            o.message = std::string(r.error().message().as_string_view());
        }
        return o;
    }

    // written, or refused with the depth's words or the stack net's
    void written_or_refused(const outcome& o, const std::string& how) {
        if (!o.ok) {
            EXPECT_EQ(o.code, errc::unsupported_value) << how;
            EXPECT_TRUE(o.message.find("nesting too deep for the thread's stack") != std::string::npos || o.message.find("nesting deeper than") != std::string::npos ||
                        o.message.find("nested deeper than") != std::string::npos)
                << how << ": " << o.message;
        }
    }

    // records nesting through vectors of records by value (read by the
    // calls' code) and through vectors of pointers (read by frames)
    struct vnode {
        sgcl::vector<vnode> kids;

        void describe(field_list& f) {
            f.add("kids", kids);
        }
    };

    struct pnode {
        sgcl::vector<tracked_ptr<pnode>> kids;

        void describe(field_list& f) {
            f.add("kids", kids);
        }
    };

    std::string nested_text(size_t n) {
        std::string t;
        for (size_t i = 0; i < n; ++i) {
            t += "{\"kids\":[";
        }
        t += "{\"kids\":[]}";
        for (size_t i = 0; i < n; ++i) {
            t += "]}";
        }
        return t;
    }

    std::vector<byte> nested_bytes(size_t n) {
        std::vector<byte> b;
        auto head = [&](uint8_t n_items) {
            for (uint8_t x : {uint8_t(0xa1), uint8_t(0x64), uint8_t('k'), uint8_t('i'), uint8_t('d'), uint8_t('s'), n_items}) {
                b.push_back(byte(x));
            }
        };
        for (size_t i = 0; i < n; ++i) {
            head(0x81);
        }
        head(0x80);
        return b;
    }
}

// Writing through hashed maps on 128 KB, sorted (the default): each entry
// written inside the map's own iteration by calls, each level asking for
// the stack left. 40 records (80 levels of json, 120 of cbor) are written,
// compact and indented, by calls and by frames; 400 records past the
// limits (512 levels of json, 1000 of cbor) are refused, and deeper chains
// between are written or refused with the net's words, never past the stack.
// The stack 40 records take is printed, and what a record and its map take
TEST(KeptPlaces, WritersThroughHashedMapsOnASmallStack) {
    using namespace kept_places;
    tracked_ptr<hnode> at = hnode_of(40);
    tracked_ptr<hnode> deep = hnode_of(200);
    tracked_ptr<hnode> past = hnode_of(400);
    for (bool frames : {false, true}) {
        walks_by_frames hook(frames);
        outcome j_at, j_pretty, j_deep, j_past, c_at, c_deep, c_past;
        size_t j_used = 0;
        size_t c_used = 0;
        small_stack::on_stack([&] {
            j_used = stack_used([&] { j_at = outcome_of(json::stringify(*at)); });
            j_pretty = outcome_of(json::stringify(*at, json::pretty));
            j_deep = outcome_of(json::stringify(*deep));
            j_past = outcome_of(json::stringify(*past));
            c_used = stack_used([&] { c_at = outcome_of(cbor::encode(at)); });
            c_deep = outcome_of(cbor::encode(deep));
            c_past = outcome_of(cbor::encode(past));
        }, Small);
        const std::string how = frames ? "frames" : "calls";
        EXPECT_TRUE(j_at.ok) << how << ": " << j_at.message;
        EXPECT_TRUE(j_pretty.ok) << how << ": " << j_pretty.message;
        EXPECT_TRUE(c_at.ok) << how << ": " << c_at.message;
        written_or_refused(j_deep, how + " json deep");
        written_or_refused(c_deep, how + " cbor deep");
        EXPECT_FALSE(j_past.ok) << how;
        written_or_refused(j_past, how + " json past");
        EXPECT_FALSE(c_past.ok) << how;
        written_or_refused(c_past, how + " cbor past");
        // the most records written so, in steps of 10
        size_t j_most = 0;
        size_t c_most = 0;
        for (size_t n = 50; n <= 400 && (j_most == n - 10 || c_most == n - 10 || n == 50); n += 10) {
            tracked_ptr<hnode> h = hnode_of(n);
            bool j_ok = false;
            bool c_ok = false;
            small_stack::on_stack([&] {
                j_ok = bool(json::stringify(*h));
                c_ok = bool(cbor::encode(h));
            }, Small);
            if (j_ok && (n == 50 || j_most == n - 10)) {
                j_most = n;
            }
            if (c_ok && (n == 50 || c_most == n - 10)) {
                c_most = n;
            }
        }
        std::printf("KEPT through hashed maps by %s on %zu KB: at most %zu records json, %zu cbor\n", how.c_str(), Small / 1024, j_most, c_most);
        std::printf("KEPT through hashed maps by %s on %zu KB: 200 records json %s, cbor %s; 40 records take json %.1f KB (%.2f KB a record and its map), cbor %.1f KB (%.2f KB)\n",
                    how.c_str(), Small / 1024, j_deep.ok ? "written" : "refused", c_deep.ok ? "written" : "refused", double(j_used) / 1024, double(j_used) / 1024 / 40,
                    double(c_used) / 1024, double(c_used) / 1024 / 40);
    }
}

// Reading through vectors on 128 KB: of pointers by frames at any depth
// (4000 records under a max_depth raised to 8192, json's two readers and
// cbor's, whose pointer is a level of its own: 2700 records), of records by
// value by the calls' code inside read_elements, each level asking for the
// stack left: read, or refused with depth_limit and the net's words, never
// past the stack
TEST(KeptPlaces, ReadersThroughVectorsOnASmallStack) {
    using namespace kept_places;
    json::options jo;
    jo.max_depth = 8192;
    cbor::options co;
    co.max_depth = 8192;
    const std::string jtext = nested_text(4000);
    const json jdoc = value_of(json::parse(string_view(jtext), jo));
    const std::vector<byte> cbytes = nested_bytes(2700);
    const std::string vtext = nested_text(255);
    const json vdoc = value_of(json::parse(string_view(vtext)));
    const std::vector<byte> vbytes = nested_bytes(255);
    const std::string v50 = nested_text(50);
    const json v50doc = value_of(json::parse(string_view(v50)));
    const std::vector<byte> v50bytes = nested_bytes(50);
    for (bool frames : {false, true}) {
        walks_by_frames hook(frames);
        outcome pp, pa, pd, vp, va, vd;
        size_t used_p = 0;
        size_t used_a = 0;
        size_t used_d = 0;
        small_stack::on_stack([&] {
            // 50 records by value (100 levels): the stack they take
            used_p = stack_used([&] { (void)json::parse<vnode>(string_view(v50)); });
            used_a = stack_used([&] { (void)v50doc.as<vnode>(); });
            used_d = stack_used([&] { (void)cbor::decode<vnode>(span<const byte>(v50bytes.data(), v50bytes.size())); });
            pp = outcome_of(json::parse<pnode>(string_view(jtext), jo));
            pa = outcome_of(jdoc.as<pnode>(jo));
            pd = outcome_of(cbor::decode<pnode>(span<const byte>(cbytes.data(), cbytes.size()), co));
            vp = outcome_of(json::parse<vnode>(string_view(vtext)));
            va = outcome_of(vdoc.as<vnode>());
            vd = outcome_of(cbor::decode<vnode>(span<const byte>(vbytes.data(), vbytes.size())));
        }, Small);
        const std::string how = frames ? "frames" : "calls";
        EXPECT_TRUE(pp.ok) << how << ": " << pp.message;
        EXPECT_TRUE(pa.ok) << how << ": " << pa.message;
        EXPECT_TRUE(pd.ok) << how << ": " << pd.message;
        for (const outcome* o : {&vp, &va, &vd}) {
            if (!o->ok) {
                EXPECT_EQ(o->code, errc::depth_limit) << how;
                EXPECT_NE(o->message.find("nesting too deep for the thread's stack"), std::string::npos) << how << ": " << o->message;
            }
        }
        // the most records read so, in steps of 10
        size_t most[3] = {0, 0, 0};
        for (size_t n = 50; n <= 250; n += 10) {
            const std::string t = nested_text(n);
            const json d = value_of(json::parse(string_view(t)));
            const std::vector<byte> b = nested_bytes(n);
            bool ok[3] = {false, false, false};
            small_stack::on_stack([&] {
                ok[0] = bool(json::parse<vnode>(string_view(t)));
                ok[1] = bool(d.as<vnode>());
                ok[2] = bool(cbor::decode<vnode>(span<const byte>(b.data(), b.size())));
            }, Small);
            for (int k = 0; k < 3; ++k) {
                if (ok[k] && (n == 50 || most[k] == n - 10)) {
                    most[k] = n;
                }
            }
        }
        std::printf("KEPT vectors of records by value by %s on %zu KB: at most %zu records parse, %zu as, %zu decode\n", how.c_str(), Small / 1024, most[0], most[1], most[2]);
        std::printf("KEPT vectors of records by value, 255 records (510 levels) by %s on %zu KB: parse %s, as %s, decode %s; 50 records take parse %.1f KB, as %.1f KB, decode %.1f KB\n",
                    how.c_str(), Small / 1024, vp.ok ? "read" : "refused", va.ok ? "read" : "refused", vd.ok ? "read" : "refused", double(used_p) / 1024,
                    double(used_a) / 1024, double(used_d) / 1024);
    }
}

namespace kept_places {
    struct pvnode;

    // A program's own random-access range (a class of the program's, derived
    // from the library's vector): not on the closed list, so written by its
    // own iteration, by calls, by the frames' walk too (DESIGN 1507, round 3)
    struct pvkids : sgcl::vector<pvnode> {};

    struct pvnode {
        int64_t x = 0;
        pvkids kids;

        void describe(field_list& f) {
            f.add("x", x);
            f.add("kids", kids);
        }
    };

    // n records, each the one element of the range of the record above
    pvnode pvchain(size_t n) {
        pvnode cur;
        for (size_t i = 0; i < n; ++i) {
            pvnode next;
            next.x = int64_t(i);
            next.kids.push_back(std::move(cur));
            cur = std::move(next);
        }
        return cur;
    }
}

// Writing through a program's own range on 128 KB: by calls at every depth
// (the frames' walk takes no container off the closed list by index), each
// level behind the stack's net, so a deep one is refused with the net's
// words or the depth limit's, never a crash: 40 records written, 4000
// refused, 200 written or refused, by calls and by frames, json and cbor
TEST(KeptPlaces, AProgramsRangeIsWrittenByCallsOnASmallStack) {
    using namespace kept_places;
    const pvnode at = pvchain(40);
    const pvnode deep = pvchain(200);
    const pvnode past = pvchain(4000);
    for (bool frames : {false, true}) {
        walks_by_frames hook(frames);
        outcome j_at, j_deep, j_past, c_at, c_deep, c_past;
        size_t j_used = 0;
        size_t c_used = 0;
        small_stack::on_stack([&] {
            j_used = stack_used([&] { j_at = outcome_of(json::stringify(at)); });
            j_deep = outcome_of(json::stringify(deep));
            j_past = outcome_of(json::stringify(past));
            c_used = stack_used([&] { c_at = outcome_of(cbor::encode(at)); });
            c_deep = outcome_of(cbor::encode(deep));
            c_past = outcome_of(cbor::encode(past));
        }, Small);
        const std::string how = frames ? "frames" : "calls";
        EXPECT_TRUE(j_at.ok) << how << ": " << j_at.message;
        EXPECT_TRUE(c_at.ok) << how << ": " << c_at.message;
        written_or_refused(j_deep, how + " json deep");
        written_or_refused(c_deep, how + " cbor deep");
        EXPECT_FALSE(j_past.ok) << how;
        written_or_refused(j_past, how + " json past");
        EXPECT_FALSE(c_past.ok) << how;
        written_or_refused(c_past, how + " cbor past");
        std::printf("KEPT through a program's range by %s on %zu KB: 200 records json %s, cbor %s; 40 records take json %.1f KB (%.2f KB a record and its range), cbor %.1f KB (%.2f KB)\n",
                    how.c_str(), Small / 1024, j_deep.ok ? "written" : "refused", c_deep.ok ? "written" : "refused", double(j_used) / 1024, double(j_used) / 1024 / 40,
                    double(c_used) / 1024, double(c_used) / 1024 / 40);
    }
}

// ---------------------------------------------------------------- memory

namespace kept_places {
    tracked_ptr<dholder<map<int32_t, int64_t>>> int_map_of(size_t n) {
        tracked_ptr<dholder<map<int32_t, int64_t>>> h = make_tracked<dholder<map<int32_t, int64_t>>>();
        for (size_t i = 0; i < n; ++i) {
            h->m.insert_or_assign(int32_t(i * 7919 % 1000003), int64_t(i));
        }
        return h;
    }
}

// What json's and cbor's writers keep a hashed map's entry while they put
// the entries in order: plain memory of the call, lent by the thread, each
// array doubling, and the text itself (a block of plain memory doubling as
// it grows). n is 8000 entries, so that every array is past what a thread
// keeps of a lent one (256 KB) and each call allocates its own, as the
// first does. The bounds: json an entry 32 B, its key's text (at most 7
// digits), its text once more while the entries are moved (about 16 B) and
// in the text (about 16 B), each twice for a doubling: (32 + 8 + 16 + 16) * 2
// = 144 B of peak, twice that allocated; cbor an entry 48 B and the same
// key, its bytes (about 12 B) once more and in the text: (48 + 8 + 12 + 12)
// * 2 = 160 B, twice that allocated
TEST(KeptPlaces, HashedMapStagingBytesAnEntry) {
    using namespace kept_places;
    auto json_r = memory_linearity::measure([](size_t n) { return int_map_of(n); },
                                            [](const tracked_ptr<dholder<map<int32_t, int64_t>>>& h) { return json::stringify(*h); },
                                            memory_linearity::Options{.n = 8000, .peak_per_unit = 144, .allocated_per_unit = 288, .which = memory_linearity::memory::unmanaged});
    std::printf("KEPT json staging: %s", json_r.describe().c_str());
    EXPECT_TRUE(json_r.skipped || json_r.ok) << json_r.describe();
    auto cbor_r = memory_linearity::measure([](size_t n) { return int_map_of(n); },
                                            [](const tracked_ptr<dholder<map<int32_t, int64_t>>>& h) { return cbor::encode(*h); },
                                            memory_linearity::Options{.n = 8000, .peak_per_unit = 160, .allocated_per_unit = 320, .which = memory_linearity::memory::unmanaged});
    std::printf("KEPT cbor staging: %s", cbor_r.describe().c_str());
    EXPECT_TRUE(cbor_r.skipped || cbor_r.ok) << cbor_r.describe();
}

// ---------------------------------------------------------------- the writers' open element

namespace kept_places {
    // A record by value inside an element, whose destructor marks it
    struct opart {
        int64_t v = 0;
        uint64_t magic = Alive;

        opart() = default;
        opart(const opart&) = default;
        opart(opart&&) = default;
        opart& operator=(const opart&) = default;
        opart& operator=(opart&&) = default;
        ~opart() {
            *static_cast<volatile uint64_t*>(&magic) = 0xDEADull;
        }
    };

    // An element of a vector or a deque by value: its getter "id" (or its
    // part's "v") runs the program's code that moves or destroys the
    // element while it is written open; its getter "tail" then looks at it.
    // A getter that acts reads what it returns before it acts: its own
    // argument may be destroyed by its own code (a vector grown, its old
    // buffer swept by the collections open_fire runs), so it reads nothing
    // of it after, and every read of freed memory the address sanitizer
    // reports is the writer's
    struct oitem {
        int64_t id = 0;
        opart part;
        int64_t tail = 0;
        uint64_t magic = Alive;

        oitem() = default;
        oitem(const oitem&) = default;
        oitem(oitem&&) = default;
        oitem& operator=(const oitem&) = default;
        oitem& operator=(oitem&&) = default;
        ~oitem() {
            *static_cast<volatile uint64_t*>(&magic) = 0xDEADull;
        }
    };

    // An element holding a fixed array of them: the array moves with it
    struct obox {
        std::array<oitem, 2> a;
    };

    template<class C>
    struct obag {
        C l;
    };

    enum class open_act { grow, insert_before, erase_before };

    // The state of one run, plain data of the test's own
    struct open_state {
        void* bag = nullptr;
        void (*act)(void*) = nullptr;
        int64_t target = 0;       // the element whose code acts
        bool in_part = false;     // its part's getter acts, not its own
        int fire_at = 1;          // the call of that getter that acts (cbor's count pass calls it first)
        int calls = 0;
        int dead = 0;             // a getter given a destroyed element or part
    };
    open_state os;

    void open_look(const oitem& i) {
        if (i.magic != Alive || i.part.magic != Alive) {
            ++os.dead;
        }
    }

    void open_fire(int64_t id, bool in_part) {
        if (os.bag && id == os.target && in_part == os.in_part && ++os.calls == os.fire_at) {
            void* b = os.bag;
            os.bag = nullptr;
            os.act(b);
            collector::force_collect(true);
            collector::force_collect(true);
        }
    }

    oitem make_oitem(int64_t id) {
        oitem e;
        e.id = id;
        e.part.v = id;
        e.tail = id + 5000;
        return e;
    }

    template<class E>
    E make_element(int64_t id) {
        if constexpr (std::is_same_v<E, oitem>) {
            return make_oitem(id);
        } else {
            E b;
            b.a[0] = make_oitem(id);
            b.a[1] = make_oitem(id + 100000);
            return b;
        }
    }

    // the element's container grown past its capacity (a vector's buffer
    // moved, every element destroyed in the old one), one element inserted
    // before every other, or the first one erased
    template<class C, open_act A>
    void open_act_on(void* p) {
        auto& b = *static_cast<obag<C>*>(p);
        using E = typename C::value_type;
        if constexpr (A == open_act::grow) {
            for (int64_t k = 0; k < 4096; ++k) {
                b.l.push_back(make_element<E>(1 + k));
            }
        } else if constexpr (A == open_act::insert_before) {
            b.l.insert(b.l.begin(), make_element<E>(1));
        } else {
            b.l.erase(b.l.begin());
        }
    }

    // reference_getter: the part through a getter returning a reference into
    // the element (a value of a kind that runs code: a record), its getter
    // "w" looking at the part after "v" acted
    mapper_view<oitem> oitem_view(bool reference_getter = false) {
        const mapper_view<opart> part({
            {"v", [](const opart& q) {
                 if (q.magic != Alive) {
                     ++os.dead;
                 }
                 const int64_t v = q.v;
                 open_fire(v, true);
                 return v;
             }},
        });
        if (reference_getter) {
            const mapper_view<opart> part_twice({
                {"v", [](const opart& q) {
                     if (q.magic != Alive) {
                         ++os.dead;
                     }
                     const int64_t v = q.v;
                     open_fire(v, true);
                     return v;
                 }},
                {"w", [](const opart& q) {
                     if (q.magic != Alive) {
                         ++os.dead;
                     }
                     return q.v;
                 }},
            });
            return mapper_view<oitem>({
                {"id", [](const oitem& i) {
                     open_look(i);
                     const int64_t id = i.id;
                     open_fire(id, false);
                     return id;
                 }},
                {"part", [](const oitem& i) -> const opart& { return i.part; }, part_twice},
                {"tail", [](const oitem& i) {
                     open_look(i);
                     return i.tail;
                 }},
            });
        }
        return mapper_view<oitem>({
            {"id", [](const oitem& i) {
                 open_look(i);
                 const int64_t id = i.id;
                 open_fire(id, false);
                 return id;
             }},
            {"part", &oitem::part, part},
            {"tail", [](const oitem& i) {
                 open_look(i);
                 return i.tail;
             }},
        });
    }

    template<class C>
    mapper_view<obag<C>> obag_view(bool reference_getter = false) {
        if constexpr (std::is_same_v<typename C::value_type, oitem>) {
            return mapper_view<obag<C>>({{"l", &obag<C>::l, oitem_view(reference_getter)}});
        } else {
            const mapper_view<obox> box({{"a", &obox::a, oitem_view(reference_getter)}});
            return mapper_view<obag<C>>({{"l", &obag<C>::l, box}});
        }
    }

    struct open_written {
        int dead = -1;
        bool ok = false;
        bool fired = false;
        bool threw = false;       // std::logic_error: the open element gone (DESIGN 1514)
        std::string text;
    };

    // What both writers throw where the program's code took away the
    // element being written (DESIGN 1514)
    constexpr const char* GoneMessage =
        "json::stringify, cbor::encode: the program's code (a getter, a value form, a to_text, an emptiness test) changed a container while it was written, and the element being written is gone";

    // n elements, the code of the element `target` acting, written by json
    // or by cbor
    template<class C, open_act A>
    open_written open_write(bool cbor, size_t n, int64_t target, bool in_part, bool reference_getter) {
        open_written w;
        off_frame([&] {
            obag<C> b;
            for (size_t i = 0; i < n; ++i) {
                b.l.push_back(make_element<typename C::value_type>(First + int64_t(i)));
            }
            os = open_state{&b, &open_act_on<C, A>, target, in_part, cbor ? 2 : 1, 0, 0};
            try {
                if (cbor) {
                    auto r = cbor::encode(b, obag_view<C>(reference_getter));
                    w.ok = r.has_value();
                    w.text = r ? std::string() : std::string(r.error().message().as_string_view());
                } else {
                    auto r = json::stringify(b, obag_view<C>(reference_getter));
                    w.ok = r.has_value();
                    w.text = r ? std::string(r->as_string_view()) : std::string(r.error().message().as_string_view());
                }
            } catch (const std::logic_error& e) {
                w.threw = true;
                w.text = e.what();
            }
            w.dead = os.dead;
            w.fired = os.bag == nullptr;
            os = open_state{};
        });
        collector::force_collect(true);
        return w;
    }

    // reference_getter: the part through a getter returning a reference, its
    // own getter acting (the element's getter acts before the part is read)
    template<class C, open_act A>
    void open_case(const char* name, const char* act, bool reference_getter = false) {
        constexpr size_t N = 64;
        for (bool frames : {false, true}) {
            walks_by_frames hook(frames);
            for (bool cbor : {false, true}) {
                for (bool in_part : {false, true}) {
                    if (reference_getter && !in_part) {
                        continue;
                    }
                    // the first element, one in the middle, the last
                    for (int64_t target : {First, First + 31, First + int64_t(N) - 1}) {
                        const open_written w = open_write<C, A>(cbor, N, target, in_part, reference_getter);
                        const std::string how = std::string(name) + " " + act + (cbor ? " cbor" : " json") + (frames ? " frames" : " calls") +
                                                (in_part ? (reference_getter ? " part's getter through a reference getter" : " part's getter") : " element's getter") +
                                                " element " + std::to_string(target - First);
                        std::printf("KEPT open element %s: seen_dead %d%s\n", how.c_str(), w.dead, w.ok ? "" : (" (" + w.text + ")").c_str());
                        EXPECT_TRUE(w.fired) << how << ": the code never acted";
                        EXPECT_EQ(w.dead, 0) << how << ": a getter was given an element or a part its container had destroyed";
                        // the last element erased under it: its index past the
                        // count, the element gone, which both writers throw for
                        const bool gone = A == open_act::erase_before && target == First + int64_t(N) - 1;
                        EXPECT_EQ(w.threw, gone) << how << ": " << w.text;
                        if (w.threw) {
                            EXPECT_EQ(w.text, GoneMessage) << how;
                        } else if (w.ok) {
                            if (!cbor) {
                                EXPECT_TRUE(json::parse(string_view(w.text)).has_value()) << how << ": " << w.text.substr(0, 200);
                            }
                        } else {
                            // cbor: a head written for elements the vector
                            // lost ahead of the walk (json writes to its end)
                            EXPECT_TRUE(cbor) << how << ": " << w.text;
                            EXPECT_EQ(w.text, "a vector shortened while it was written") << how;
                        }
                    }
                }
            }
        }
    }
}

// The element of a vector, a deque or a fixed array of records by value
// that a writer has open while its getter (or a getter of a record by value
// inside it) runs the program's code: the code grows the container (a
// vector's buffer moved, the old elements destroyed), inserts an element
// before every other or erases the first. The writers keep the way to the
// element (the container and its index, the member below its parent), find
// it again after each getter and write the rest from where it lies; where
// its index is past the count the element is gone, which both throw for
// with std::logic_error (DESIGN 1514). No getter is given a destroyed
// element or part; on the base the rest of the element was written from
// the destroyed one
TEST(KeptPlaces, WritersFindTheOpenElementAgainAfterAGetter) {
    using namespace kept_places;
    open_case<sgcl::vector<oitem>, open_act::grow>("vector", "grown");
    open_case<sgcl::vector<oitem>, open_act::insert_before>("vector", "inserted before");
    open_case<sgcl::vector<oitem>, open_act::erase_before>("vector", "erased before");
    open_case<sgcl::deque<oitem>, open_act::grow>("deque", "grown");
    open_case<sgcl::deque<oitem>, open_act::insert_before>("deque", "inserted before");
    open_case<sgcl::deque<oitem>, open_act::erase_before>("deque", "erased before");
    open_case<sgcl::vector<obox>, open_act::grow>("vector of fixed arrays", "grown");
    open_case<sgcl::vector<obox>, open_act::insert_before>("vector of fixed arrays", "inserted before");
}

// A part read through a getter returning a reference into the element: its
// value is of a kind that runs the program's code (a record), whose getter
// grows the container or inserts before the element; its getter "w" then
// looks at the part. The writers write such a value from a copy they hold
// (the accessor's hold), so the part's code moves nothing they read from;
// on the base "w" was given the part in the destroyed element
TEST(KeptPlaces, WritersHoldTheValueOfAReferenceGetter) {
    using namespace kept_places;
    open_case<sgcl::vector<oitem>, open_act::grow>("vector", "grown", true);
    open_case<sgcl::vector<oitem>, open_act::insert_before>("vector", "inserted before", true);
    open_case<sgcl::vector<oitem>, open_act::erase_before>("vector", "erased before", true);
    open_case<sgcl::deque<oitem>, open_act::grow>("deque", "grown", true);
}

// ---------------------------------------------------------------- code the walks did not count

namespace kept_places {
    // The state of one run, plain data of the test's own
    struct code_state {
        void* bag = nullptr;
        void (*act)(void*) = nullptr;
        int64_t target = -1;      // the element whose code acts
        bool empty_answer = false;
        int skip = 0;             // the calls at the target before it acts (cbor's count pass)
        int fires_left = 0;       // the calls that act after those
        int acted = 0;
        int dead = 0;             // the program's code given a destroyed object
    };
    code_state cs;

    void code_fire() {
        if (!cs.bag) {
            return;
        }
        if (cs.skip > 0) {
            --cs.skip;
            return;
        }
        if (cs.fires_left > 0) {
            --cs.fires_left;
            ++cs.acted;
            cs.act(cs.bag);
            collector::force_collect(true);
            collector::force_collect(true);
        }
    }

    // A program's text type with its own empty(): what omit_empty asks is
    // the program's code, which the target's call runs
    struct own_label {
        int64_t id = 0;
        uint64_t magic = Alive;

        own_label() = default;
        explicit own_label(int64_t i) : id(i) {
        }
        own_label(const own_label&) = default;
        own_label& operator=(const own_label&) = default;
        ~own_label() {
            *static_cast<volatile uint64_t*>(&magic) = 0xDEADull;
        }

        void look() const {
            if (magic != Alive) {
                ++cs.dead;
            }
        }

        bool empty() const {
            look();
            if (id == cs.target) {
                code_fire();
                return cs.empty_answer;
            }
            return false;
        }

        string to_text() const {
            look();
            return string("L" + std::to_string(id));
        }

        static sgcl::optional<own_label> from_text(const string& s) {
            (void)s;
            return own_label{};
        }
    };

    struct lrec {
        int64_t id = 0;
        own_label a;
        own_label b;
        int64_t tail = 0;

        void describe(field_list& f) {
            f.add("id", id);
            f.add("a", a).omit_empty();
            f.add("b", b);
            f.add("tail", tail);
        }
    };

    struct lbag {
        sgcl::vector<lrec> l;

        void describe(field_list& f) {
            f.add("l", l);
        }
    };

    void grow_lbag(void* p) {
        auto& b = *static_cast<lbag*>(p);
        for (int k = 0; k < 4096; ++k) {
            b.l.push_back(lrec{});
        }
    }

    void fill_lbag(lbag& b) {
        for (int i = 0; i < 64; ++i) {
            lrec r;
            r.id = First + i;
            r.a = own_label(First + i);
            r.b = own_label(First + i + 100000);
            r.tail = 5000 + i;
            b.l.push_back(r);
        }
    }

    // A type described object by object (virtual), whose describe() of the
    // target grows the vector its record lies in, an alternative of a
    // variant
    struct poly_part {
        int64_t id = 0;
        own_label x;
        uint64_t magic = Alive;

        poly_part() = default;
        poly_part(const poly_part&) = default;
        poly_part& operator=(const poly_part&) = default;
        virtual ~poly_part() {
            *static_cast<volatile uint64_t*>(&magic) = 0xDEADull;
        }

        void describe(field_list& f) {
            if (magic != Alive) {
                ++cs.dead;
            }
            if (id == cs.target) {
                code_fire();
            }
            f.add("id", id);
            f.add("x", x);
        }
    };

    struct vrec {
        int64_t id = 0;
        std::variant<poly_part> v;

        void describe(field_list& f) {
            f.add("id", id);
            f.add("v", v).tagged("kind", {"poly"});
        }
    };

    struct vbag {
        sgcl::vector<vrec> l;

        void describe(field_list& f) {
            f.add("l", l);
        }
    };

    void grow_vbag(void* p) {
        auto& b = *static_cast<vbag*>(p);
        for (int k = 0; k < 4096; ++k) {
            b.l.push_back(vrec{});
        }
    }

    void fill_vbag(vbag& b) {
        for (int i = 0; i < 64; ++i) {
            vrec r;
            r.id = First + i;
            poly_part q;
            q.id = First + i;
            q.x = own_label(First + i + 100000);
            r.v = q;
            b.l.push_back(r);
        }
    }

    struct code_written {
        int dead = -1;
        int acted = 0;
        bool ok = false;
        std::string text;
    };

    template<class Bag, class Fill, class Write>
    code_written code_run(void (*act)(void*), int64_t target, bool empty_answer, int skip, int fires, Fill fill, Write write) {
        code_written o;
        off_frame([&] {
            Bag b;
            fill(b);
            cs = code_state{&b, act, target, empty_answer, skip, fires, 0, 0};
            const std::pair<bool, std::string> r = write(b);
            o.ok = r.first;
            o.text = r.second;
            o.dead = cs.dead;
            o.acted = cs.acted;
            cs = code_state{};
        });
        collector::force_collect(true);
        return o;
    }

    template<class Bag, class... View>
    std::pair<bool, std::string> code_write(bool cbor, const Bag& b, const View&... v) {
        if (cbor) {
            auto r = cbor::encode(b, v...);
            return {r.has_value(), r ? std::string() : std::string(r.error().message().as_string_view())};
        }
        auto r = json::stringify(b, v...);
        return {r.has_value(), r ? std::string(r->as_string_view()) : std::string(r.error().message().as_string_view())};
    }

    // cbor's record head through a getter with omit_empty (the getter of the
    // target growing the vector), then a member with omit_empty
    mapper_view<lbag> getter_then_member_view() {
        const mapper_view<lrec> x({
            {"id", [](const lrec& r) {
                 const int64_t id = r.id;
                 if (id == cs.target) {
                     code_fire();
                 }
                 return id;
             }, {.omit_empty = true}},
            {"a", &lrec::a, {.omit_empty = true}},
            {"b", &lrec::b},
            {"tail", &lrec::tail},
        });
        return mapper_view<lbag>({{"l", &lbag::l, x}});
    }

    std::string code_how(const char* what, bool cbor, bool frames, int64_t target) {
        return std::string(what) + (cbor ? " cbor" : " json") + (frames ? " frames" : " calls") + " element " + std::to_string(target - First);
    }
}

// omit_empty's test of a member of a type with its own empty() runs the
// program's code, which grows the vector the record lies in: the writers
// find the record again after the test and read the member from there (for
// either answer of the test). On the base the member, and the rest of the
// record, were read from the destroyed element
TEST(KeptPlaces, WritersFindTheRecordAgainAfterAnOwnEmptinessTest) {
    using namespace kept_places;
    for (bool frames : {false, true}) {
        walks_by_frames hook(frames);
        for (bool cbor : {false, true}) {
            for (bool empty_answer : {false, true}) {
                for (int64_t target : {First, First + 31}) {
                    const code_written o = code_run<lbag>(&grow_lbag, target, empty_answer, 0, 1, fill_lbag, [&](const lbag& b) {
                        return code_write(cbor, b);
                    });
                    const std::string how = code_how(empty_answer ? "own empty() true" : "own empty() false", cbor, frames, target);
                    std::printf("KEPT emptiness test %s: acted %d seen_dead %d%s\n", how.c_str(), o.acted, o.dead, o.ok ? "" : (" (" + o.text + ")").c_str());
                    EXPECT_EQ(o.acted, 1) << how;
                    EXPECT_EQ(o.dead, 0) << how;
                    ASSERT_TRUE(o.ok) << how << ": " << o.text;
                    if (!cbor) {
                        EXPECT_TRUE(json::parse(string_view(o.text)).has_value()) << how;
                        // the target's record as it was, its "a" passed over
                        // where its empty() said so
                        const int64_t i = target - First;
                        const std::string a = empty_answer ? std::string() : "\"a\":\"L" + std::to_string(target) + "\",";
                        const std::string record = "{\"id\":" + std::to_string(target) + "," + a + "\"b\":\"L" + std::to_string(target + 100000) +
                                                   "\",\"tail\":" + std::to_string(5000 + i) + "}";
                        EXPECT_NE(o.text.find(record), std::string::npos) << how << ": " << o.text.substr(0, 300);
                    }
                }
            }
        }
    }
}

// cbor's record head counts the entries with omit_empty: a getter's (the
// program's code, growing the vector), then a member's, which the head
// reads from the record found again. cbor's count pass calls the getter
// first, which the run passes over (its own walk, package 1504)
TEST(KeptPlaces, WritersReadAMemberAfterAGetterInTheRecordHead) {
    using namespace kept_places;
    for (bool frames : {false, true}) {
        walks_by_frames hook(frames);
        for (bool cbor : {false, true}) {
            for (int64_t target : {First, First + 31}) {
                const code_written o = code_run<lbag>(&grow_lbag, target, false, cbor ? 1 : 0, 1, fill_lbag, [&](const lbag& b) {
                    return code_write(cbor, b, getter_then_member_view());
                });
                const std::string how = code_how("getter then member", cbor, frames, target);
                std::printf("KEPT record head %s: acted %d seen_dead %d%s\n", how.c_str(), o.acted, o.dead, o.ok ? "" : (" (" + o.text + ")").c_str());
                EXPECT_EQ(o.acted, 1) << how;
                EXPECT_EQ(o.dead, 0) << how;
                EXPECT_TRUE(o.ok) << how << ": " << o.text;
            }
        }
    }
}

// A variant's alternative of a type described object by object: its
// describe() is the program's code, run before the alternative's place is
// kept, and grows the vector the record lies in. The writers keep the
// alternative's place first and find it again after describe(). cbor's
// count pass calls describe() first, which the run passes over
TEST(KeptPlaces, WritersFindAnAlternativeAgainAfterItsDescribe) {
    using namespace kept_places;
    ASSERT_TRUE(sgcl::detail::value_ops<poly_part>()->per_object);
    for (bool frames : {false, true}) {
        walks_by_frames hook(frames);
        for (bool cbor : {false, true}) {
            for (int64_t target : {First, First + 31}) {
                const code_written o = code_run<vbag>(&grow_vbag, target, false, cbor ? 1 : 0, 3, fill_vbag, [&](const vbag& b) {
                    return code_write(cbor, b);
                });
                const std::string how = code_how("variant described object by object", cbor, frames, target);
                std::printf("KEPT alternative %s: acted %d seen_dead %d%s\n", how.c_str(), o.acted, o.dead, o.ok ? "" : (" (" + o.text + ")").c_str());
                EXPECT_GE(o.acted, 1) << how;
                EXPECT_EQ(o.dead, 0) << how;
                ASSERT_TRUE(o.ok) << how << ": " << o.text;
                if (!cbor) {
                    EXPECT_TRUE(json::parse(string_view(o.text)).has_value()) << how;
                }
            }
        }
    }
}

namespace kept_places {
    // A vector of strings written through a view (its value form, a getter
    // of the program's): the kind is a string, but the view runs the
    // program's code on each element. The getter of the element `target`
    // grows the vector; every getter checks that it was given an element of
    // the vector's buffer as it is now
    struct view_state {
        void* bag = nullptr;
        int target = -1;
        int seen = 0;
        int stale = 0;            // a getter given an element outside the buffer
        bool fired = false;
    };
    view_state vs;

    struct sbag {
        sgcl::vector<string> tags;
    };

    void view_check(const string& s) {
        auto& b = *static_cast<sbag*>(vs.bag);
        const string* lo = b.tags.data();
        const string* hi = lo + b.tags.size();
        if (&s < lo || &s >= hi) {
            ++vs.stale;
        }
        if (vs.seen++ == vs.target && !vs.fired) {
            vs.fired = true;
            for (int k = 0; k < 4096; ++k) {
                b.tags.push_back(string("grown"));
            }
            collector::force_collect(true);
            collector::force_collect(true);
        }
    }

    mapper_view<sbag> sbag_view() {
        const mapper_view<string> by_size([](const string& s) {
            view_check(s);
            return int64_t(s.size());
        });
        return mapper_view<sbag>({{"tags", &sbag::tags, by_size}});
    }
}

// A view over the elements of a vector of strings: the writers take the
// elements as running code (a view is in force for their type), keep the
// way to each and find it again after its getter. On the base the walks
// took a string as code-free and the getters after the growth were given
// elements of the destroyed buffer
TEST(KeptPlaces, WritersTakeAViewOverStringsAsCode) {
    using namespace kept_places;
    for (bool frames : {false, true}) {
        walks_by_frames hook(frames);
        for (bool cbor : {false, true}) {
            // the first getter and one in the middle (the vector is written
            // up to the count it had: the grown elements are not)
            for (int target : {0, 31}) {
                int stale = -1;
                int seen = 0;
                bool fired = false;
                std::pair<bool, std::string> r;
                off_frame([&] {
                    sbag b;
                    for (int i = 0; i < 64; ++i) {
                        b.tags.push_back(string("t" + std::to_string(i)));
                    }
                    vs = view_state{&b, target, 0, 0, false};
                    r = code_write(cbor, b, sbag_view());
                    stale = vs.stale;
                    seen = vs.seen;
                    fired = vs.fired;
                    vs = view_state{};
                });
                collector::force_collect(true);
                const std::string how = std::string("view over strings") + (cbor ? " cbor" : " json") + (frames ? " frames" : " calls") + " getter " + std::to_string(target);
                std::printf("KEPT view %s: fired %d getters %d stale %d%s\n", how.c_str(), int(fired), seen, stale, r.first ? "" : (" (" + r.second + ")").c_str());
                EXPECT_TRUE(fired) << how;
                EXPECT_EQ(seen, 64) << how;
                EXPECT_EQ(stale, 0) << how;
                EXPECT_TRUE(r.first) << how << ": " << r.second;
            }
        }
    }
}

namespace kept_places {
    struct nbag {
        sgcl::vector<int64_t> big;
        int64_t z = 7;

        void describe(field_list& f) {
            f.add("big", big);
            f.add("z", z);
        }
    };

    tracked_ptr<nbag> numbers_of(size_t n) {
        tracked_ptr<nbag> b = make_tracked<nbag>();
        for (size_t i = 0; i < n; ++i) {
            b->big.push_back(int64_t(i & 7));
        }
        return b;
    }
}

// The plain memory json's writer takes for a vector of numbers, by the
// calls and by the frames: the text (a block doubling as it grows, two
// bytes an element) and nothing kept an element. n is 200000 elements, so
// that the text (400 KB) is past what a thread keeps of a lent block
// (256 KB) and each call allocates its own. The bound, 16 B of peak and
// 32 B allocated an element: the text's two bytes, twice for a doubling
// and once more while a block is copied into the next, with room for the
// frames' own blocks. On the base the frames added a link of the way
// (40 B) for every element and kept it to the vector's end
TEST(KeptPlaces, FramesKeepNoLinkForAnElementWithoutCode) {
    using namespace kept_places;
    for (bool frames : {false, true}) {
        walks_by_frames hook(frames);
        auto r = memory_linearity::measure([](size_t n) { return numbers_of(n); }, [](const tracked_ptr<nbag>& b) { return json::stringify(*b); },
                                           memory_linearity::Options{.n = 200000, .peak_per_unit = 16, .allocated_per_unit = 32, .which = memory_linearity::memory::unmanaged});
        std::printf("KEPT numbers %s: %s", frames ? "frames" : "calls", r.describe().c_str());
        EXPECT_TRUE(r.skipped || r.ok) << (frames ? "frames: " : "calls: ") << r.describe();
    }
}

namespace kept_places {
    // A leaf of its own JSON (to_json, the program's code), whose call of
    // the target grows the vector the element lies in
    struct leaf_state {
        void* bag = nullptr;
        int64_t target = -1;
        bool fired = false;
        int dead = 0;             // a to_json or a getter given a destroyed object
        const char* old_lo = nullptr;   // the vector's buffer before the growth
        const char* old_hi = nullptr;
        int stale = 0;            // a to_json or a getter given an object of that buffer after the growth
    };
    leaf_state ls;

    void leaf_look(const void* p) {
        const char* c = static_cast<const char*>(p);
        if (ls.old_lo && c >= ls.old_lo && c < ls.old_hi) {
            ++ls.stale;
        }
    }

    void leaf_fire(int64_t id);

    struct jmark {
        int64_t id = 0;
        uint64_t magic = Alive;

        jmark() = default;
        jmark(int64_t i) : id(i) {
        }
        jmark(const jmark&) = default;
        jmark& operator=(const jmark&) = default;
        ~jmark() {
            *static_cast<volatile uint64_t*>(&magic) = 0xDEADull;
        }

        json to_json() const {
            if (magic != Alive) {
                ++ls.dead;
                return json(int64_t(-1));
            }
            leaf_look(this);
            const int64_t v = id;
            leaf_fire(v);
            return json(v);
        }

        static sgcl::optional<jmark> from_json(const json& j) {
            return jmark(j.as_int(0));
        }

        friend bool operator==(const jmark& a, const jmark& b) noexcept {
            return a.id == b.id;
        }
    };

    // A map's key of its own text (to_text, the program's code, which the
    // map's iteration runs before it gives the entry)
    struct jkey {
        int64_t id = 0;

        string to_text() const {
            const int64_t v = id;
            leaf_fire(v);
            return string(std::to_string(v));
        }

        static sgcl::optional<jkey> from_text(const string& t) {
            return jkey{std::stoll(std::string(t.as_string_view()))};
        }

        friend bool operator<(const jkey& a, const jkey& b) noexcept {
            return a.id < b.id;
        }

        friend bool operator==(const jkey& a, const jkey& b) noexcept {
            return a.id == b.id;
        }
    };

    // Every place a leaf stands in an element: a member, a pair's and a
    // tuple's parts, an optional's value, a vector's, a list's and a sorted
    // map's elements, a list's pair's parts, a sorted map's key of its own
    // text; a getter after them looks at the element
    struct jitem {
        int64_t id = 0;
        jmark m;
        std::pair<jmark, jmark> pr;
        std::tuple<jmark, jmark> tp;
        sgcl::optional<jmark> op;
        sgcl::vector<jmark> vs;
        sgcl::list<jmark> li;
        sgcl::sorted_map<int64_t, jmark> mp;
        sgcl::list<std::pair<jmark, jmark>> lp;
        sgcl::sorted_map<jkey, int64_t> mk;
        int64_t tail = 0;
        uint64_t magic = Alive;

        jitem() = default;
        jitem(const jitem&) = default;
        jitem& operator=(const jitem&) = default;
        ~jitem() {
            *static_cast<volatile uint64_t*>(&magic) = 0xDEADull;
        }
    };

    struct jbag {
        sgcl::vector<jitem> l;
    };

    void leaf_fire(int64_t id) {
        if (!ls.bag || id != ls.target || ls.fired) {
            return;
        }
        ls.fired = true;
        auto& b = *static_cast<jbag*>(ls.bag);
        ls.old_lo = reinterpret_cast<const char*>(b.l.data());
        ls.old_hi = reinterpret_cast<const char*>(b.l.data() + b.l.size());
        const jitem extra;
        for (int k = 0; k < 4096; ++k) {
            b.l.push_back(extra);
        }
        collector::force_collect(true);
        collector::force_collect(true);
    }

    mapper_view<jbag> jbag_view() {
        const mapper_view<jitem> item({
            {"id", &jitem::id},
            {"m", &jitem::m},
            {"pr", &jitem::pr},
            {"tp", &jitem::tp},
            {"op", &jitem::op},
            {"vs", &jitem::vs},
            {"li", &jitem::li},
            {"mp", &jitem::mp},
            {"lp", &jitem::lp},
            {"mk", &jitem::mk},
            {"tail", [](const jitem& i) {
                 if (i.magic != Alive) {
                     ++ls.dead;
                 }
                 leaf_look(&i);
                 return i.tail;
             }},
        });
        return mapper_view<jbag>({{"l", &jbag::l, item}});
    }

    // the leaf of element 5 at each place: its id
    constexpr int64_t LeafPlaces[] = {7000, 7100, 7200, 7300, 7400, 7500, 7600, 7700, 7800, 7900, 8000, 8100, 6200, 6300};
    constexpr const char* LeafNames[] = {"member", "pair's first", "pair's second", "tuple's first", "tuple's second", "optional's value",
                                         "vector's first", "list's first", "sorted map's first value", "sorted map's second value",
                                         "list's pair's first", "list's pair's second", "sorted map's first key", "sorted map's second key"};
}

namespace kept_places {
    // Every place a leaf stands in, its to_json acting in the element 0, 5
    // or 63, by json or by cbor, by calls and by frames
    void leaf_cases(bool cbor) {
        for (bool frames : {false, true}) {
            walks_by_frames hook(frames);
            for (size_t w = 0; w < std::size(LeafPlaces); ++w) {
                for (int64_t element : {int64_t(0), int64_t(5), int64_t(63)}) {
                    int dead = -1;
                    int stale = -1;
                    bool fired = false;
                    bool gone = false;
                    std::pair<bool, std::string> r;
                    std::printf("KEPT leaf's to_json case %s %s %s element %lld\n", LeafNames[w], cbor ? "cbor" : "json", frames ? "frames" : "calls", (long long)element);
                    std::fflush(stdout);
                    off_frame([&] {
                        jbag b;
                        for (int64_t i = 0; i < 64; ++i) {
                            jitem e;
                            e.id = i;
                            e.m = jmark(7000 + i);
                            e.pr = {jmark(7100 + i), jmark(7200 + i)};
                            e.tp = {jmark(7300 + i), jmark(7400 + i)};
                            e.op = jmark(7500 + i);
                            e.vs.push_back(jmark(7600 + i));
                            e.vs.push_back(jmark(8600 + i));
                            e.li.push_back(jmark(7700 + i));
                            e.li.push_back(jmark(8700 + i));
                            e.mp.insert_or_assign(1, jmark(7800 + i));
                            e.mp.insert_or_assign(2, jmark(7900 + i));
                            e.lp.push_back({jmark(8000 + i), jmark(8100 + i)});
                            e.lp.push_back({jmark(8200 + i), jmark(8300 + i)});
                            e.mk.insert_or_assign(jkey{6200 + i}, i);
                            e.mk.insert_or_assign(jkey{6300 + i}, i);
                            e.tail = 5000 + i;
                            b.l.push_back(e);
                        }
                        ls = leaf_state{&b, LeafPlaces[w] + element, false, 0, nullptr, nullptr, 0};
                        try {
                            r = code_write(cbor, b, jbag_view());
                        } catch (const std::logic_error&) {
                            gone = true;
                        }
                        dead = ls.dead;
                        stale = ls.stale;
                        fired = ls.fired;
                        ls = leaf_state{};
                    });
                    collector::force_collect(true);
                    const std::string how = std::string(LeafNames[w]) + (cbor ? " cbor" : " json") + (frames ? " frames" : " calls") + " element " + std::to_string(element);
                    std::printf("KEPT leaf's to_json %s: fired %d seen_dead %d stale %d%s\n", how.c_str(), int(fired), dead, stale, r.first ? "" : (" (" + r.second + ")").c_str());
                    std::fflush(stdout);
                    EXPECT_TRUE(fired) << how;
                    EXPECT_EQ(dead, 0) << how;
                    EXPECT_EQ(stale, 0) << how;
                    // a list or a sorted map inside the element, moved by a
                    // copy while the walk has it open (an element's or an
                    // entry's leaf, either key's text, its last value's
                    // included): gone (DESIGN 1514, 1558, 1576); the vector,
                    // found by index, and the element's own parts: written
                    const int64_t at = LeafPlaces[w];
                    const bool map_gone = at == 7700 || at == 7800 || at == 7900 || at == 8000 || at == 8100 || at == 6200 || at == 6300;
                    EXPECT_EQ(gone, map_gone) << how;
                    if (map_gone) {
                        continue;
                    }
                    ASSERT_TRUE(r.first) << how << ": " << r.second;
                    if (!cbor) {
                        EXPECT_TRUE(json::parse(string_view(r.second)).has_value()) << how;
                        // the element whose leaf acted, written whole as it was
                        const std::string tail = "\"tail\":" + std::to_string(5000 + element) + "}";
                        EXPECT_NE(r.second.find("\"id\":" + std::to_string(element) + ",\"m\":" + std::to_string(7000 + element) + ","), std::string::npos) << how;
                        EXPECT_NE(r.second.find(tail), std::string::npos) << how;
                    }
                }
            }
        }
    }
}

// A leaf's own to_json (or a key's to_text) is the program's code, as a
// getter is: one that grows the vector the element lies in, at every place
// a leaf stands in it, has the rest of the element (the next part, the next
// member, the getter after them) read from where the element now lies. A
// list or a sorted map inside the element is walked by its held nodes
// (DESIGN 1558): moved by the vector's copy while the walk has it open, it
// is gone, a std::logic_error (DESIGN 1514), its last entry's code included;
// nothing is carried on by position (DESIGN 1576). On the base the rest was
// read from the destroyed element, and the list's iteration went on over its
// destroyed nodes (a SIGSEGV)
TEST(KeptPlaces, JsonWriterFindsTheElementAgainAfterALeafsOwnJson) {
    kept_places::leaf_cases(false);
}

TEST(KeptPlaces, CborWriterFindsTheElementAgainAfterALeafsOwnJson) {
    kept_places::leaf_cases(true);
}

// ------------------------------------------------- the program's code under the way found again (fix round 2)
namespace kept_moves {
    using kept_places::Alive;
    using kept_places::walks_by_frames;

    // One case's state, plain data of the test's own
    struct state {
        void* bag = nullptr;
        int64_t key_id = -1;      // the first move at the first call of this key's to_text
        int64_t leaf_id = -1;     // or at this leaf's to_json
        int64_t count_id = -1;    // or at the first count (its size()) of the program's container of this tag
        int64_t drop_id = -1;     // or at the destructor of a getter's value that cannot be copied, of this id
        bool drop_entry = false;  // written through a view with that getter before the item's containers
        int next_keys = 0;        // after the first move: a move at each of the next next_keys calls of a key's to_text
        bool throw_next = false;  // after the first move: the next call of a key's to_text throws
        bool program_throws = false;   // after the first move: a program container's size() or begin() throws
        bool first_done = false;
        int left = 0;
        int moves = 0;
        int dead = 0;             // a to_text, a to_json or a size() given a destroyed object
    };
    state ks;

    void move_bag();

    void first_move() {
        ks.first_done = true;
        ks.left = ks.next_keys;
        move_bag();
    }

    // A map's key of its own text (the program's code, which the map's
    // iteration runs before it gives the entry); with OwnJson its own JSON
    // too, which makes its kind custom_json while core still takes a key's
    // text from its to_text
    template<bool OwnJson>
    struct rkey_of {
        int64_t id = 0;
        uint64_t magic = Alive;

        rkey_of() = default;
        explicit rkey_of(int64_t i) : id(i) {
        }
        rkey_of(const rkey_of&) = default;
        rkey_of& operator=(const rkey_of&) = default;
        ~rkey_of() {
            *static_cast<volatile uint64_t*>(&magic) = 0xDEADull;
        }

        json to_json() const
            requires OwnJson
        {
            return json(id);
        }

        static sgcl::optional<rkey_of> from_json(const json& j)
            requires OwnJson
        {
            return rkey_of(j.as_int(0));
        }

        string to_text() const {
            if (magic != Alive) {
                ++ks.dead;
                return string("-1");
            }
            const int64_t v = id;
            if (ks.bag) {
                if (!ks.first_done && v == ks.key_id) {
                    first_move();
                } else if (ks.first_done && ks.throw_next) {
                    ks.throw_next = false;
                    throw std::runtime_error("rkey::to_text of the program threw");
                } else if (ks.first_done && ks.left > 0) {
                    --ks.left;
                    move_bag();
                }
            }
            return string(std::to_string(v));
        }

        static sgcl::optional<rkey_of> from_text(const string& t) {
            return rkey_of(std::stoll(std::string(t.as_string_view())));
        }

        friend bool operator<(const rkey_of& a, const rkey_of& b) noexcept {
            return a.id < b.id;
        }

        friend bool operator==(const rkey_of& a, const rkey_of& b) noexcept {
            return a.id == b.id;
        }
    };

    using rkey = rkey_of<false>;
    using ckey = rkey_of<true>;

    // A leaf of its own JSON
    struct rleaf {
        int64_t id = 0;
        uint64_t magic = Alive;

        rleaf() = default;
        explicit rleaf(int64_t i) : id(i) {
        }
        rleaf(const rleaf&) = default;
        rleaf& operator=(const rleaf&) = default;
        ~rleaf() {
            *static_cast<volatile uint64_t*>(&magic) = 0xDEADull;
        }

        json to_json() const {
            if (magic != Alive) {
                ++ks.dead;
                return json(int64_t(-1));
            }
            const int64_t v = id;
            if (ks.bag && !ks.first_done && v == ks.leaf_id) {
                first_move();
            }
            return json(v);
        }

        static sgcl::optional<rleaf> from_json(const json& j) {
            return rleaf(j.as_int(0));
        }

        friend bool operator==(const rleaf& a, const rleaf& b) noexcept {
            return a.id == b.id;
        }
    };

    // A record of two leaves, the second read after the first's to_json
    struct rval {
        rleaf a;
        rleaf c;

        rval() = default;
        rval(rleaf x, rleaf y) : a(x), c(y) {
        }

        void describe(field_list& f) {
            f.add("a", a);
            f.add("c", c);
        }
    };

    // A getter's value that cannot be copied (core holds no copy of it: it is
    // written inside the getter's call), its destructor the program's code,
    // which core runs after the writer's callback has returned
    struct rdrop {
        int64_t id = 0;

        explicit rdrop(int64_t i) : id(i) {
        }
        rdrop(const rdrop&) = delete;
        rdrop& operator=(const rdrop&) = delete;
        ~rdrop() {
            if (ks.bag && !ks.first_done && id == ks.drop_id) {
                first_move();
            }
        }

        void describe(field_list& f) {
            f.add("id", id);
        }
    };

    // A program's own containers: classes of the program's, derived from the
    // library's, whose count and iteration are the program's code (its
    // size(), its begin() and end())
    void program_count(const void* magic, int64_t tag);
    void program_iteration();

    template<class T>
    struct plist : sgcl::list<T> {
        uint64_t magic = Alive;
        int64_t tag = 0;   // which container of which element: the case's choice

        plist() = default;
        plist(const plist&) = default;
        plist& operator=(const plist&) = default;
        ~plist() {
            *static_cast<volatile uint64_t*>(&magic) = 0xDEADull;
        }

        size_t size() const {
            // the count read first: the program's code after it may move
            // this container (and destroy it where it lay)
            const size_t n = sgcl::list<T>::size();
            program_count(&magic, tag);
            return n;
        }

        auto begin() const {
            program_iteration();
            return sgcl::list<T>::begin();
        }

        auto end() const {
            return sgcl::list<T>::end();
        }
    };

    template<class T>
    struct pvector : sgcl::vector<T> {
        uint64_t magic = Alive;
        int64_t tag = 0;

        pvector() = default;
        pvector(const pvector&) = default;
        pvector& operator=(const pvector&) = default;
        ~pvector() {
            *static_cast<volatile uint64_t*>(&magic) = 0xDEADull;
        }

        size_t size() const {
            // the count read first: the program's code after it may move
            // this container (and destroy it where it lay)
            const size_t n = sgcl::vector<T>::size();
            program_count(&magic, tag);
            return n;
        }
    };

    template<class K, class V>
    struct psorted_map : sgcl::sorted_map<K, V> {
        uint64_t magic = Alive;
        int64_t tag = 0;

        psorted_map() = default;
        psorted_map(const psorted_map&) = default;
        psorted_map& operator=(const psorted_map&) = default;
        ~psorted_map() {
            *static_cast<volatile uint64_t*>(&magic) = 0xDEADull;
        }

        size_t size() const {
            // the count read first: the program's code after it may move
            // this container (and destroy it where it lay)
            const size_t n = sgcl::sorted_map<K, V>::size();
            program_count(&magic, tag);
            return n;
        }
    };

    template<class K, class V>
    struct pmap : sgcl::map<K, V> {
        uint64_t magic = Alive;
        int64_t tag = 0;

        pmap() = default;
        pmap(const pmap&) = default;
        pmap& operator=(const pmap&) = default;
        ~pmap() {
            *static_cast<volatile uint64_t*>(&magic) = 0xDEADull;
        }

        size_t size() const {
            // the count read first: the program's code after it may move
            // this container (and destroy it where it lay)
            const size_t n = sgcl::map<K, V>::size();
            program_count(&magic, tag);
            return n;
        }
    };

    // An element: copied, never moved, by the vector's growth, so that the
    // old element's containers destroy their nodes
    struct ritem {
        int64_t id = 0;
        sgcl::sorted_map<rkey, int64_t> mk;   // keys of their own text, values of none
        sgcl::sorted_map<rkey, rval> mv;      // keys of their own text, records of leaves
        sgcl::sorted_map<ckey, int64_t> ck;   // keys of their own text and JSON (custom_json), values of none
        sgcl::sorted_map<ckey, rval> cv;      // keys of their own text and JSON, records of leaves
        plist<rval> pl;                       // a program's list (its iteration the program's)
        pvector<rval> pv;                     // a program's vector (its count the program's)
        plist<rleaf> cl;                      // a program's list whose count moves it
        psorted_map<int64_t, rleaf> cm;       // a program's sorted map whose count moves it
        pmap<int64_t, rleaf> ch;              // a program's hash map whose count moves it
        int64_t tail = 0;

        ritem() = default;
        ritem(const ritem&) = default;
        ritem& operator=(const ritem&) = default;
        ~ritem() {
        }

        void describe(field_list& f) {
            f.add("id", id);
            f.add("mk", mk);
            f.add("mv", mv);
            f.add("ck", ck);
            f.add("cv", cv);
            f.add("pl", pl);
            f.add("pv", pv);
            f.add("cl", cl);
            f.add("cm", cm);
            f.add("ch", ch);
            f.add("tail", tail);
        }
    };

    struct rbag {
        sgcl::vector<ritem> l;

        void describe(field_list& f) {
            f.add("l", l);
        }
    };

    // The item's entries with a getter of a value that cannot be copied
    // before its containers, so that the item's next member is read after
    // the value's destructor ran
    sgcl::mapper_view<ritem> drop_view() {
        return sgcl::mapper_view<ritem>({
            {"id", &ritem::id},
            {"drop", [](const ritem& r) { return rdrop(11000 + r.id); }},
            {"mk", &ritem::mk},
            {"mv", &ritem::mv},
            {"ck", &ritem::ck},
            {"cv", &ritem::cv},
            {"pl", &ritem::pl},
            {"pv", &ritem::pv},
            {"cl", &ritem::cl},
            {"cm", &ritem::cm},
            {"ch", &ritem::ch},
            {"tail", &ritem::tail},
        });
    }

    void move_bag() {
        ++ks.moves;
        auto& b = *static_cast<rbag*>(ks.bag);
        const ritem extra;
        for (int k = 0; k < 4096; ++k) {
            b.l.push_back(extra);
        }
        collector::force_collect(true);
        collector::force_collect(true);
    }

    void program_count(const void* magic, int64_t tag) {
        if (!ks.bag) {
            return;
        }
        if (*static_cast<const volatile uint64_t*>(magic) != Alive) {
            ++ks.dead;
            return;
        }
        if (ks.first_done && ks.program_throws) {
            throw std::runtime_error("the program's size() threw");
        }
        if (!ks.first_done && tag == ks.count_id) {
            first_move();
        }
    }

    void program_iteration() {
        if (ks.bag && ks.first_done && ks.program_throws) {
            throw std::runtime_error("the program's begin() threw");
        }
    }

    struct outcome {
        state s;
        bool ok = false;
        bool logic = false;   // a std::logic_error
        bool other = false;   // another exception
        std::string what;
        std::string out;      // the text, or the bytes
    };

    outcome run(bool cbor, const state& setup) {
        outcome o;
        off_frame([&] {
            rbag b;
            for (int64_t i = 0; i < 64; ++i) {
                ritem e;
                e.id = i;
                e.mk.insert_or_assign(rkey(6200 + i), i);
                e.mk.insert_or_assign(rkey(6300 + i), i);
                e.mv.insert_or_assign(rkey(6400 + i), rval{rleaf(7000 + i), rleaf(7100 + i)});
                e.mv.insert_or_assign(rkey(6500 + i), rval{rleaf(7200 + i), rleaf(7300 + i)});
                e.ck.insert_or_assign(ckey(6600 + i), i);
                e.ck.insert_or_assign(ckey(6700 + i), i);
                e.cv.insert_or_assign(ckey(6800 + i), rval{rleaf(8100 + i), rleaf(8200 + i)});
                e.cv.insert_or_assign(ckey(6900 + i), rval{rleaf(8300 + i), rleaf(8400 + i)});
                e.pl.push_back(rval{rleaf(7400 + i), rleaf(7500 + i)});
                e.pl.tag = 9400 + i;
                e.pv.push_back(rval{rleaf(7600 + i), rleaf(7700 + i)});
                e.pv.tag = 9600 + i;
                e.cl.push_back(rleaf(7800 + i));
                e.cl.tag = 9800 + i;
                e.cm.insert_or_assign(1, rleaf(7900 + i));
                e.cm.tag = 9900 + i;
                e.ch.insert_or_assign(1, rleaf(8000 + i));
                e.ch.tag = 10000 + i;
                e.tail = 5000 + i;
                b.l.push_back(e);
            }
            const sgcl::mapper_view<ritem> view = drop_view();
            ks = setup;
            ks.bag = &b;
            try {
                if (cbor) {
                    auto r = setup.drop_entry ? cbor::encode(b, view) : cbor::encode(b);
                    o.ok = r.has_value();
                    o.what = r ? std::string() : std::string(r.error().message().as_string_view());
                    if (r) {
                        o.out.assign(reinterpret_cast<const char*>(r->data()), r->size());
                    }
                } else {
                    auto r = setup.drop_entry ? json::stringify(b, view) : json::stringify(b);
                    o.ok = r.has_value();
                    o.what = r ? std::string() : std::string(r.error().message().as_string_view());
                    if (r) {
                        o.out = std::string(r->as_string_view());
                    }
                }
            } catch (const std::logic_error& x) {
                o.logic = true;
                o.what = x.what();
            } catch (const std::exception& x) {
                o.other = true;
                o.what = x.what();
            }
            ks.bag = nullptr;
            o.s = ks;
            ks = state{};
        });
        collector::force_collect(true);
        return o;
    }

    std::string how(const char* what, bool cbor, bool frames, int64_t e) {
        return std::string(what) + (cbor ? " cbor" : " json") + (frames ? " frames" : " calls") + " element " + std::to_string(e);
    }

    // The case in a child of its own (a death test in the threadsafe style:
    // the child runs the test program again up to this case), so that a case
    // that ends the process on the base, by a signal or a terminate, is
    // reported by the test program and the next case runs: the child exits
    // 0 where the case holds. Its line goes to stderr, which the report of a
    // failed case shows
    template<class Holds>
    void in_child(const std::string& name, const state& setup, bool cbor, Holds holds) {
        EXPECT_EXIT(
            {
                std::fprintf(stderr, "KEPT case %s\n", name.c_str());
                const outcome o = run(cbor, setup);
                const bool held = holds(o);
                std::fprintf(stderr, "KEPT %s: moves %d dead %d ok %d logic %d other %d %s\n", name.c_str(), o.s.moves, o.s.dead, int(o.ok), int(o.logic), int(o.other), o.what.c_str());
                std::fflush(stderr);
                std::_Exit(held ? 0 : 1);
            },
            ::testing::ExitedWithCode(0), "")
            << name;
    }

    // What every case asks: nothing destroyed read, the program's own
    // exception never the result of a case that throws none
    bool clean(const outcome& o) {
        return o.s.dead == 0 && !o.other;
    }

    // The gone element's std::logic_error, after the first move
    bool gone(const outcome& o) {
        return clean(o) && o.logic && o.s.moves >= 1;
    }

    // Written whole, from where the container lies after the move
    bool written(const outcome& o) {
        return clean(o) && o.ok && !o.logic;
    }

    template<class Case>
    void each_place(Case one) {
        for (bool frames : {false, true}) {
            walks_by_frames hook(frames);
            for (bool cbor : {false, true}) {
                for (int64_t e : {int64_t(0), int64_t(5), int64_t(63)}) {
                    one(cbor, frames, e);
                }
            }
        }
    }
}

// A key's to_text moves the map (the second key of a sorted map in a
// vector's element: the map taken up again past the first entry); the
// resumed iteration runs the first key's to_text again for the entry it
// skips, and that moves the map again. The skip finds the map's place again
// before it counts the entry, and the second move throws std::logic_error
// ("moved again before an entry was written"). On the base the skip went on
// over the map's destroyed nodes: a SIGSEGV
TEST(KeptPlaces, KeyTextMovesTheMapAgainWhileTheResumedIterationSkips) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    kept_moves::each_place([](bool cbor, bool frames, int64_t e) {
        kept_moves::state s;
        s.key_id = 6300 + e;
        s.next_keys = 1;
        kept_moves::in_child(kept_moves::how("the skip's key moves the map again", cbor, frames, e), s, cbor, kept_moves::gone);
    });
}

// A map value's leaf moves the map (a record in a sorted map of keys of
// their own text in a vector's element); the record's next member finds the
// record again through the map's entry, which finding by its position would
// run the keys' to_text for: the moved map's entry is gone, a
// std::logic_error, and no key's to_text runs inside the finding (one that
// moves the map again: second 1). On the base the position was walked by the
// keys' to_text, and a second move left the way in the destroyed map: a
// SIGSEGV
TEST(KeptPlaces, KeyTextMovesTheMapAgainWhileTheEntryIsFoundByPosition) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    kept_moves::each_place([](bool cbor, bool frames, int64_t e) {
        for (int second : {0, 1}) {
            kept_moves::state s;
            s.leaf_id = 7200 + e;   // the second entry's first leaf
            s.next_keys = second;
            kept_moves::in_child(kept_moves::how(second ? "the entry by position, a key moving the map again" : "the entry by position", cbor, frames, e), s, cbor,
                                 kept_moves::gone);
        }
    });
}

// The same, the next key's to_text throwing: the finding is noexcept, and
// on the base the program's exception inside it ended the process
// (std::terminate). No key's to_text runs inside the finding: the gone
// entry's std::logic_error
TEST(KeptPlaces, KeyTextThrowsWhileTheEntryIsFoundByPosition) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    kept_moves::each_place([](bool cbor, bool frames, int64_t e) {
        kept_moves::state s;
        s.leaf_id = 7200 + e;
        s.throw_next = true;
        kept_moves::in_child(kept_moves::how("the entry by position, a key throwing", cbor, frames, e), s, cbor, kept_moves::gone);
    });
}

// The two cases above over a key of its own text and its own JSON: its kind
// is custom_json, not text, and core still takes the key's text from its
// to_text, the program's code. The writers count a key as running no code
// only by the kinds whose text the library makes (a string, an integer, a
// boolean), never by `kind == text`: the second key moving the map, then the
// skip's key moving it again, is gone; a value's leaf moving the map leaves
// the entry gone, and no key's to_text runs inside the finding (second 1)
TEST(KeptPlaces, AKeyOfItsOwnJsonRunsTheProgramsCodeAsAKeyOfText) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    ASSERT_EQ(sgcl::detail::value_ops<kept_moves::ckey>()->kind, sgcl::detail::ValueKind::custom_json);
    ASSERT_EQ(sgcl::detail::value_ops<kept_moves::rkey>()->kind, sgcl::detail::ValueKind::text);
    kept_moves::each_place([](bool cbor, bool frames, int64_t e) {
        kept_moves::state s;
        s.key_id = 6700 + e;   // the second key of the map of values of none
        s.next_keys = 1;
        kept_moves::in_child(kept_moves::how("a custom_json key moves the map, the skip's key again", cbor, frames, e), s, cbor, kept_moves::gone);
        for (int second : {0, 1}) {
            kept_moves::state t;
            t.leaf_id = 8300 + e;   // the second entry's first leaf, keys custom_json
            t.next_keys = second;
            kept_moves::in_child(kept_moves::how(second ? "a custom_json key's entry by position, a key moving the map again" : "a custom_json key's entry by position", cbor, frames, e), t,
                                 cbor, kept_moves::gone);
        }
    });
}

// A getter's value that cannot be copied is written inside the getter's
// call, and its destructor, the program's code, runs after the writer's
// callback has returned: it moves the vector the item lies in. The item's
// next member (a map of keys of their own text, whose to_text counts a
// destroyed key) is read from where the item lies now, found again by its
// index after the getter's call ended, not by a check made inside the
// callback: json writes the item whole, the bytes those of a writing that
// moves nothing. cbor, a tool over object graphs, refuses such an entry
// before it writes anything (it cannot keep a value it cannot copy): its
// std::logic_error, no move made
TEST(KeptPlaces, AGettersValueWhoseDestructorMovesTheItem) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    kept_moves::each_place([](bool cbor, bool frames, int64_t e) {
        kept_moves::state s;
        s.drop_entry = true;
        s.drop_id = 11000 + e;
        kept_moves::in_child(kept_moves::how("a getter's value's destructor", cbor, frames, e), s, cbor, [cbor](const kept_moves::outcome& o) {
            if (cbor) {
                return kept_moves::clean(o) && o.logic && o.s.moves == 0 && o.what.find("cannot be copied") != std::string::npos;
            }
            kept_moves::state plain;
            plain.drop_entry = true;
            const kept_moves::outcome still = kept_moves::run(cbor, plain);
            return kept_moves::written(o) && o.s.moves == 1 && still.ok && o.out == still.out;
        });
    });
}

// A program's own list and vector (classes of the program's, derived from the
// library's: their size() and begin() the program's code) in a vector's
// element, a record in them whose first leaf moves the vector: the record's
// next member is not found by the container's iteration or its count, the
// program's code, which throws here once the move is done; the moved
// container's element is gone, a std::logic_error. On the base the list was
// walked by its begin() and the vector counted by its size() inside the
// noexcept finding: the program's exception ended the process
TEST(KeptPlaces, AProgramsContainerIsNotWalkedToFindAnElementAgain) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    kept_moves::each_place([](bool cbor, bool frames, int64_t e) {
        for (int64_t leaf : {int64_t(7400), int64_t(7600)}) {
            kept_moves::state s;
            s.leaf_id = leaf + e;
            s.program_throws = true;
            kept_moves::in_child(kept_moves::how(leaf == 7400 ? "a program's list" : "a program's vector", cbor, frames, e), s, cbor, kept_moves::gone);
        }
    });
}

// A program's own list, sorted map and hash map whose count (its size(), the
// program's code, which cbor's head asks) moves the vector the element lies
// in: the container is found again after the count and written whole from
// where it lies now. On the base cbor walked the container where it had lain:
// over its destroyed nodes. json asks no count
TEST(KeptPlaces, AProgramsCountThatMovesItsContainer) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    kept_moves::each_place([](bool cbor, bool frames, int64_t e) {
        constexpr int64_t tags[] = {9800, 9900, 10000};
        constexpr const char* names[] = {"a program's list's count", "a program's sorted map's count", "a program's hash map's count"};
        for (size_t which = 0; which < 3; ++which) {
            kept_moves::state s;
            s.count_id = tags[which] + e;
            kept_moves::in_child(kept_moves::how(names[which], cbor, frames, e), s, cbor, [cbor](const kept_moves::outcome& o) {
                // the bytes those of the writing with nothing moved: every
                // element written from where it lies, the vector to the
                // count it had (the elements added past it not written)
                const kept_moves::outcome still = kept_moves::run(cbor, kept_moves::state{});
                return kept_moves::written(o) && o.s.moves == (cbor ? 1 : 0) && still.ok && o.out == still.out;   // json asks no count
            });
        }
    });
}

// ======================================================================
// The closed list (DESIGN 1507, round 3): which containers the writers find
// again by the container's own operations after the program's code ran. On
// the list, by the template's name: the library's containers (their count,
// their element by index and their iteration run none of the program's
// code), found again inside a noexcept function; std's vector and deque, by
// index, found again outside any noexcept function, since their allocator's
// pointer type may be the program's. Every other container is the
// program's: written by its own iteration, and where the program's code
// moves it while one of its elements is open, gone, a std::logic_error,
// with none of its code run to find the element. The re-review's R2-1 (round
// 2 told the library's containers by the namespace sgcl or std alone):
// sgcl::range over a program's iterator was walked inside the noexcept
// finding, and the iterator's exception ended the process
namespace kept_list {
    void program_call(const char* what);
}

// A program's own sequence declared in the library's namespace, under a name
// the library does not have (legal C++): its count and its iteration the
// program's code
namespace sgcl::inline v1 {
    template<class T>
    struct kept_places_seq : vector<T> {
        size_t size() const {
            kept_list::program_call("the program's size() threw");
            return vector<T>::size();
        }

        auto begin() const {
            kept_list::program_call("the program's begin() threw");
            return vector<T>::begin();
        }

        auto end() const {
            return vector<T>::end();
        }
    };
}

namespace kept_list {
    using kept_places::Alive;
    using kept_places::walks_by_frames;

    // One case's state, plain data of the test's own
    struct state {
        void* bag = nullptr;
        int64_t trigger = -1;     // the leaf, or the number of a pair of std's, whose code moves the vector of items
        int fire_at = 0;          // at this call of the trigger's code (0: never; the calls counted)
        bool throw_after = false; // after the move, the program's next call throws
        bool checking = false;    // the test's own reads, not counted
        bool moved = false;
        int calls = 0;            // the trigger's calls
        int moves = 0;
        int calls_after = 0;      // calls of the program's code after the move: a to_json, a view's getter, an iterator, a count
        int pointer_calls = 0;    // the fancy pointer's operations after the move (never throwing)
        int dead = 0;             // a to_json given a destroyed leaf, a getter given a number outside its container
    };
    state ls;

    const char* const ThrownWords = "the program's code threw after the move";

    void move_items();

    void program_call(const char* what) {
        if (ls.bag && ls.moved) {
            ++ls.calls_after;
            if (ls.throw_after) {
                ls.throw_after = false;
                throw std::runtime_error(what);
            }
        }
    }

    // The trigger's code moves the items at its fire_at-th call (the last
    // call an unmoved writing makes: cbor's count pass may call it first);
    // every other call after the move is the program's code after the move
    void hit(int64_t v) {
        if (!ls.bag) {
            return;
        }
        if (!ls.moved && v == ls.trigger) {
            if (++ls.calls == ls.fire_at) {
                move_items();
            }
            return;
        }
        program_call(ThrownWords);
    }

    struct lleaf {
        int64_t id = 0;
        uint64_t magic = Alive;

        lleaf() = default;
        explicit lleaf(int64_t i) : id(i) {
        }
        lleaf(const lleaf&) = default;
        lleaf& operator=(const lleaf&) = default;
        ~lleaf() {
            *static_cast<volatile uint64_t*>(&magic) = 0xDEADull;
        }

        json to_json() const {
            if (magic != Alive) {
                ++ls.dead;
                return json(int64_t(-1));
            }
            const int64_t v = id;
            hit(v);
            return json(v);
        }

        static sgcl::optional<lleaf> from_json(const json& j) {
            return lleaf(j.as_int(0));
        }

        friend bool operator==(const lleaf& a, const lleaf& b) noexcept {
            return a.id == b.id;
        }
    };

    // A record of two leaves, the second read after the first's to_json:
    // found again through the container's link after the first moved it
    struct lrec {
        lleaf a;
        lleaf c;

        lrec() = default;
        lrec(lleaf x, lleaf y) : a(x), c(y) {
        }

        void describe(field_list& f) {
            f.add("a", a);
            f.add("c", c);
        }
    };

    // A program's iterator over records it does not own (the library's
    // sgcl::range over it): every step and every dereference the program's
    // code
    struct piter {
        using iterator_category = std::forward_iterator_tag;
        using value_type = lrec;
        using difference_type = std::ptrdiff_t;
        using pointer = const lrec*;
        using reference = const lrec&;

        const lrec* p = nullptr;

        piter() = default;
        explicit piter(const lrec* q) : p(q) {
        }
        // what core's reading forms ask of a range's iterator (never run here)
        template<class M>
        piter(std::move_iterator<M> m) : p(std::addressof(*m.base())) {
        }

        const lrec& operator*() const {
            program_call("the program's iterator threw");
            return *p;
        }

        piter& operator++() {
            program_call("the program's iterator threw");
            ++p;
            return *this;
        }

        piter operator++(int) {
            piter t = *this;
            ++*this;
            return t;
        }

        friend bool operator==(const piter& a, const piter& b) noexcept {
            return a.p == b.p;
        }
    };

    // A program's own list (a class of the program's, derived from the
    // library's): its iteration the program's code
    struct prange : sgcl::list<lrec> {
        auto begin() const {
            program_call("the program's begin() threw");
            return sgcl::list<lrec>::begin();
        }

        auto end() const {
            return sgcl::list<lrec>::end();
        }
    };

    // A program allocator's fancy pointer: each of its operations after the
    // move counted. It never throws: std's size(), begin() and iterator
    // operations are noexcept, and so is core's element by index, so a
    // pointer that throws inside them ends the process inside std or core,
    // before any code of the writer's (a limit outside the library's reach);
    // the throwing row throws from a view's getter instead
    void pointer_call() noexcept {
        if (ls.bag && ls.moved && !ls.checking) {
            ++ls.pointer_calls;
        }
    }

    template<class T>
    struct fptr {
        using element_type = T;
        using value_type = std::remove_cv_t<T>;
        using difference_type = std::ptrdiff_t;
        using reference = std::add_lvalue_reference_t<T>;
        using pointer = T*;
        using iterator_category = std::random_access_iterator_tag;

        T* p = nullptr;

        fptr() = default;
        fptr(std::nullptr_t) noexcept {
        }
        explicit fptr(T* q) noexcept : p(q) {
        }
        template<class U>
        requires std::is_convertible_v<U*, T*>
        fptr(const fptr<U>& o) noexcept : p(o.p) {
        }

        reference operator*() const noexcept {
            pointer_call();
            return *p;
        }

        T* operator->() const noexcept {
            pointer_call();
            return p;
        }

        reference operator[](difference_type n) const noexcept {
            pointer_call();
            return p[n];
        }

        fptr& operator++() noexcept {
            pointer_call();
            ++p;
            return *this;
        }

        fptr operator++(int) noexcept {
            fptr t = *this;
            ++*this;
            return t;
        }

        fptr& operator--() noexcept {
            pointer_call();
            --p;
            return *this;
        }

        fptr operator--(int) noexcept {
            fptr t = *this;
            --*this;
            return t;
        }

        fptr& operator+=(difference_type n) noexcept {
            pointer_call();
            p += n;
            return *this;
        }

        fptr& operator-=(difference_type n) noexcept {
            pointer_call();
            p -= n;
            return *this;
        }

        friend fptr operator+(fptr a, difference_type n) noexcept {
            return a += n;
        }

        friend fptr operator+(difference_type n, fptr a) noexcept {
            return a += n;
        }

        friend fptr operator-(fptr a, difference_type n) noexcept {
            return a -= n;
        }

        friend difference_type operator-(const fptr& a, const fptr& b) noexcept {
            pointer_call();
            return a.p - b.p;
        }

        friend bool operator==(const fptr& a, const fptr& b) noexcept {
            return a.p == b.p;
        }

        friend bool operator==(const fptr& a, std::nullptr_t) noexcept {
            return a.p == nullptr;
        }

        friend std::strong_ordering operator<=>(const fptr& a, const fptr& b) noexcept {
            return std::compare_three_way()(a.p, b.p);
        }

        explicit operator bool() const noexcept {
            return p != nullptr;
        }

        template<class U = T>
        requires (!std::is_void_v<U>)
        static fptr pointer_to(U& r) noexcept {
            return fptr(std::addressof(r));
        }
    };

    template<class T>
    struct falloc {
        using value_type = T;
        using pointer = fptr<T>;

        falloc() = default;
        template<class U>
        falloc(const falloc<U>&) noexcept {
        }

        pointer allocate(size_t n) {
            return pointer(std::allocator<T>().allocate(n));
        }

        void deallocate(pointer q, size_t n) noexcept {
            std::allocator<T>().deallocate(q.p, n);
        }

        friend bool operator==(const falloc&, const falloc&) noexcept {
            return true;
        }
    };

    // std's containers hold plain values alone (core's rule): a pair of
    // numbers, written through a view of the call whose code is the
    // program's (lbag_view)
    using npair = std::pair<int32_t, int32_t>;

    // The kinds, each a member of an item of a vector the trigger grows
    enum kind : int {
        LibraryRange,     // sgcl::range over a program's iterator: not on the list
        InSgclNamespace,  // a program's sequence declared in namespace sgcl: not on the list
        ProgramRange,     // a program's own list: not on the list
        StdList,          // std::list: a node container of std, written from the writer's copies of its plain elements (DESIGN 1564)
        Vector,           // sgcl::vector: the library's, by index
        List,             // sgcl::list: the library's, its elements' nodes held, a moved copy's open element gone (DESIGN 1576)
        Deque,            // sgcl::deque: the library's, by index
        SortedMap,        // sgcl::sorted_map of integer keys: its entries' nodes held (DESIGN 1558), a moved copy's open entry gone
        StdVector,        // std::vector, std::allocator: std's, by index, outside noexcept
        StdVectorFancy,   // std::vector over a program allocator's fancy pointer: the same
        StdDeque,         // std::deque, std::allocator: the same
        Kinds
    };

    const char* const KindNames[Kinds] = {"sgcl::range over a program's iterator", "a program's sequence in namespace sgcl", "a program's own list", "std::list",
                                          "sgcl::vector", "sgcl::list", "sgcl::deque", "sgcl::sorted_map", "std::vector", "std::vector over a fancy pointer",
                                          "std::deque"};

    // a leaf's or a number's id: its kind, its record (0, 1), its side (a
    // or c) and its item
    constexpr int64_t id_of(int k, int j, int side, int64_t e) {
        return 1000000 + int64_t(k) * 10000 + j * 1000 + side * 500 + e;
    }

    struct litem {
        int64_t id = 0;
        sgcl::range<piter> r;
        sgcl::kept_places_seq<lrec> s;
        prange p;
        std::list<npair> sl;
        sgcl::vector<lrec> cv;
        sgcl::list<lrec> cl;
        sgcl::deque<lrec> cd;
        sgcl::sorted_map<int64_t, lrec> cm;
        std::vector<npair> sv;
        std::vector<npair, falloc<npair>> sf;
        std::deque<npair> sd;
        int64_t tail = 0;

        // copied, never moved, by the vector's growth: the old item's
        // containers destroyed where they lay
        litem() = default;
        litem(const litem&) = default;
        litem& operator=(const litem&) = default;
        ~litem() {
        }
    };

    struct lbag {
        sgcl::vector<litem> l;
        sgcl::vector<lrec> store;   // the records the ranges walk: never moved
    };

    // The places of the numbers in the items' std containers as they were
    // just before the move, which the move frees (plain data of the test's
    // own, cleared by each writing)
    std::vector<const int32_t*> freed;

    template<class C>
    void note_places(const C& c) {
        for (const npair& q : c) {
            freed.push_back(&q.first);
            freed.push_back(&q.second);
        }
    }

    void move_items() {
        auto& b = *static_cast<lbag*>(ls.bag);
        for (const litem& it : b.l) {
            note_places(it.sl);
            note_places(it.sv);
            note_places(it.sf);
            note_places(it.sd);
        }
        const litem extra;
        for (int k = 0; k < 4096; ++k) {
            b.l.push_back(extra);
        }
        collector::force_collect(true);
        collector::force_collect(true);
        ls.moved = true;
        ++ls.moves;
    }

    // Whether a value form's number is a pair's member in one of the items'
    // std containers as they are now (never read where it is not)
    template<class C>
    bool lies_in(const C& c, const int32_t* x) {
        for (const npair& q : c) {
            if (x == &q.first || x == &q.second) {
                return true;
            }
        }
        return false;
    }

    bool in_an_item(const int32_t* x) {
        auto& b = *static_cast<lbag*>(ls.bag);
        ls.checking = true;
        bool found = false;
        for (size_t e = 0; e < 64 && e < b.l.size() && !found; ++e) {
            const litem& it = b.l[e];
            found = lies_in(it.sl, x) || lies_in(it.sv, x) || lies_in(it.sf, x) || lies_in(it.sd, x);
        }
        ls.checking = false;
        return found;
    }

    // A number outside every item's std containers is a writer's copy, or
    // dead: dead where the move freed it, or where it is not a std::list's
    // (only a node container of std is written from copies, DESIGN 1564;
    // a copy lies in the writer's managed block, never in a freed place)
    bool a_list_copy(const int32_t* x) {
        if (std::find(freed.begin(), freed.end(), x) != freed.end()) {
            return false;   // never read
        }
        return (int64_t(*x) - 1000000) / 10000 == StdList;
    }

    int64_t number(const int32_t& x) {
        if (ls.bag && !in_an_item(&x) && !a_list_copy(&x)) {
            ++ls.dead;
            return -1;
        }
        const int64_t v = x;
        hit(v);
        return v;
    }

    // json: the pair through named entries, each number through a value
    // form over int32_t (its second number found again through the
    // container after the first's code). cbor writes a pair as an array and
    // takes no named entries of a view over it (a finding for package
    // 1528), so its pair goes through a value form of the pair's own, which
    // reads the second number before the first's code runs
    mapper_view<lbag> lbag_view(bool cbor) {
        const mapper_view<int32_t> num([](const int32_t& x) {
            return number(x);
        });
        const mapper_view<npair> nums = cbor ? mapper_view<npair>([](const npair& q) {
            const int64_t c = q.second;
            return number(q.first) * 4 + c;
        })
                                             : mapper_view<npair>({{"a", &npair::first, num}, {"c", &npair::second, num}});
        const mapper_view<litem> item({{"id", &litem::id},
                                       {"r", &litem::r},
                                       {"s", &litem::s},
                                       {"p", &litem::p},
                                       {"sl", &litem::sl, nums},
                                       {"cv", &litem::cv},
                                       {"cl", &litem::cl},
                                       {"cd", &litem::cd},
                                       {"cm", &litem::cm},
                                       {"sv", &litem::sv, nums},
                                       {"sf", &litem::sf, nums},
                                       {"sd", &litem::sd, nums},
                                       {"tail", [](const litem& i) {
                                            // the program's code after every kind's member, so
                                            // that the call after a move is one of the trigger's
                                            // kind whatever member came last (cbor's pair goes by
                                            // a value form of its own: nothing between its numbers)
                                            program_call(ThrownWords);
                                            return i.tail;
                                        }}});
        return mapper_view<lbag>({{"l", &lbag::l, item}});
    }

    struct outcome {
        state s;
        bool ok = false;
        bool logic = false;   // a std::logic_error
        bool other = false;   // another exception
        std::string what;
        std::string out;      // the text, or the bytes
    };

    outcome run(bool cbor, const state& setup) {
        outcome o;
        off_frame([&] {
            lbag b;
            b.store.reserve(128);
            for (int64_t e = 0; e < 64; ++e) {
                for (int j = 0; j < 2; ++j) {
                    b.store.push_back(lrec(lleaf(id_of(LibraryRange, j, 0, e)), lleaf(id_of(LibraryRange, j, 1, e))));
                }
            }
            for (int64_t e = 0; e < 64; ++e) {
                litem it;
                it.id = e;
                it.r = sgcl::range<piter>(piter(&b.store[size_t(2 * e)]), piter(&b.store[size_t(2 * e)] + 2));
                for (int j = 0; j < 2; ++j) {
                    auto rec = [&](int k) {
                        return lrec(lleaf(id_of(k, j, 0, e)), lleaf(id_of(k, j, 1, e)));
                    };
                    auto num = [&](int k) {
                        return npair(int32_t(id_of(k, j, 0, e)), int32_t(id_of(k, j, 1, e)));
                    };
                    it.s.push_back(rec(InSgclNamespace));
                    it.p.push_back(rec(ProgramRange));
                    it.sl.push_back(num(StdList));
                    it.cv.push_back(rec(Vector));
                    it.cl.push_back(rec(List));
                    it.cd.push_back(rec(Deque));
                    it.cm.insert_or_assign(int64_t(j), rec(SortedMap));
                    it.sv.push_back(num(StdVector));
                    it.sf.push_back(num(StdVectorFancy));
                    it.sd.push_back(num(StdDeque));
                }
                it.tail = 5000 + e;
                b.l.push_back(it);
            }
            ls = setup;
            ls.bag = &b;
            freed.clear();
            try {
                if (cbor) {
                    auto r = cbor::encode(b, lbag_view(true));
                    o.ok = r.has_value();
                    o.what = r ? std::string() : std::string(r.error().message().as_string_view());
                    if (r) {
                        o.out.assign(reinterpret_cast<const char*>(r->data()), r->size());
                    }
                } else {
                    auto r = json::stringify(b, lbag_view(false));
                    o.ok = r.has_value();
                    o.what = r ? std::string() : std::string(r.error().message().as_string_view());
                    if (r) {
                        o.out = std::string(r->as_string_view());
                    }
                }
            } catch (const std::logic_error& x) {
                o.logic = true;
                o.what = x.what();
            } catch (const std::exception& x) {
                o.other = true;
                o.what = x.what();
            }
            ls.bag = nullptr;
            o.s = ls;
            ls = state{};
        });
        collector::force_collect(true);
        return o;
    }

    // One case in a child of its own (a death test in the threadsafe style),
    // so that a case that ends the process (a terminate on the base) is
    // reported and the next one runs. The child writes once with nothing
    // moved, which counts the trigger's calls and gives the bytes to
    // compare, then once with the move at the trigger's last call
    void in_child(int k, bool cbor, bool frames, int64_t e, bool throws, int& cases) {
        ++cases;
        const std::string name = std::string(KindNames[k]) + (cbor ? " cbor" : " json") + (frames ? " frames" : " calls") + " element " + std::to_string(e)
                                 + (throws ? ", the next call throws" : "");
        EXPECT_EXIT(
            {
                std::fprintf(stderr, "KEPT case %s\n", name.c_str());
                state setup;
                // the second record's first leaf or number; over a fancy pointer
                // the first's, so that the pointer's operations run after the
                // move in every writing (the second element read through it)
                setup.trigger = id_of(k, k == StdVectorFancy ? 0 : 1, 0, e);
                const outcome still = run(cbor, setup);
                setup.fire_at = still.s.calls;
                setup.throw_after = throws;
                const outcome o = run(cbor, setup);
                const bool off = k <= ProgramRange || k == List || k == SortedMap;
                bool held = still.ok && still.s.calls >= 1 && still.s.dead == 0 && o.s.dead == 0 && o.s.moves == 1;
                if (off) {
                    // gone, with none of the program's code run after the move
                    held = held && o.logic && !o.other && o.s.calls_after == 0;
                } else if (throws) {
                    // the program's exception, the caller's
                    held = held && o.other && !o.logic && o.what == ThrownWords;
                } else {
                    // written whole from where the container lies now: the
                    // bytes of the writing that moves nothing (the items
                    // added past the vector's count not written)
                    held = held && o.ok && !o.logic && !o.other && o.out == still.out && (k != StdVectorFancy || o.s.pointer_calls > 0);
                }
                std::fprintf(stderr, "KEPT %s: trigger calls %d moves %d dead %d calls after %d pointer calls %d ok %d logic %d other %d %s\n", name.c_str(), still.s.calls,
                             o.s.moves, o.s.dead, o.s.calls_after, o.s.pointer_calls, int(o.ok), int(o.logic), int(o.other), o.what.c_str());
                std::fflush(stderr);
                std::_Exit(held ? 0 : 1);
            },
            ::testing::ExitedWithCode(0), "")
            << name;
    }

    void each_case(int first, int last, int& cases) {
        for (bool frames : {false, true}) {
            walks_by_frames hook(frames);
            for (bool cbor : {false, true}) {
                for (int k = first; k <= last; ++k) {
                    for (int64_t e : {int64_t(0), int64_t(5), int64_t(63)}) {
                        for (bool throws : {false, true}) {
                            in_child(k, cbor, frames, e, throws, cases);
                        }
                    }
                }
            }
        }
    }
}

// The containers off the list, in a vector's item, a record in each whose
// first leaf (or a number's value form) grows the vector: the record's next
// member is not found by the moved container's iteration or count, the
// program's code; the moved container's element is gone, a std::logic_error,
// and no code of the program runs after the move, also where its next call
// would throw. sgcl::range over a program's iterator and a program's
// sequence in namespace sgcl are the re-review's R2-1: on 5d8500b5e the
// first was walked by the program's iterator and the second counted by its
// size() inside the noexcept finding (written, no logic_error; the next call
// throwing: std::terminate). A program's own list throws on both.
// A sorted map and a list of the library, found again by position before
// packages 1558 and 1576, are walked by their entries' and elements' held
// nodes: the open one's node is not linked in the copy, and it is gone as
// entry 1514 point 1 says; nothing is carried on by position (DESIGN 1576).
// (std::list, which threw here after entry 1514, is written from copies
// since package 1564: the test below.) 5 kinds x json, cbor x calls, frames
// x elements 0, 5, 63 x the next call throwing or not: 120 cases
TEST(KeptPlaces, AContainerOffTheListIsGoneWhereItMoved) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    int cases = 0;
    kept_list::each_case(kept_list::LibraryRange, kept_list::ProgramRange, cases);
    kept_list::each_case(kept_list::List, kept_list::List, cases);
    kept_list::each_case(kept_list::SortedMap, kept_list::SortedMap, cases);
    EXPECT_EQ(cases, 120);
}

// The containers on the list, the same: the library's (a vector and a deque
// by index) and std's vector and deque (by index, found again outside any noexcept
// function; over a program allocator's fancy pointer too, whose operations
// run in that finding); and std::list, whose pairs the writer copies before
// the view's getters run (DESIGN 1564): the getter that moves the items
// reads its copy, and the item is found again by the vector's index.
// Written whole, the bytes of the writing that moves nothing; where the
// program's next call throws, its exception is the caller's. 6 kinds x json,
// cbor x calls, frames x elements 0, 5, 63 x the next call throwing or not:
// 144 cases (the list and the sorted map: the test above)
TEST(KeptPlaces, AContainerOnTheListIsFoundAgainWhereItMoved) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    int cases = 0;
    kept_list::each_case(kept_list::StdList, kept_list::Vector, cases);
    kept_list::each_case(kept_list::Deque, kept_list::Deque, cases);
    kept_list::each_case(kept_list::StdVector, kept_list::StdDeque, cases);
    EXPECT_EQ(cases, 144);
}


