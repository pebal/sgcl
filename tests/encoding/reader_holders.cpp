//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// json's and cbor's typed readers fill a container that lies in an optional
// or a variant above it (package 1528). The program's own code a reader runs
// while it reads the container's elements (here an element's from_text) may
// empty that optional or change that variant: the container is destroyed in
// place, in its parent's storage. A reader that went on with the place it
// took when the container opened (the staged values taken in, a map's
// entries moved in, a vector's count read again) wrote into, or read, the
// destroyed container. The readers keep their places as the way to them (the
// holder and the index, as the writers keep theirs, DESIGN 1507) and find
// them again after the program's code: a holder emptied or changed ends the
// read with std::logic_error (DESIGN 1514).
//
// The registry: a container of the program's own (a sequence of pointers, a
// set, a map, an immutable sequence) marks itself dead in its destructor and
// counts every operation a reader asks of it once dead; a container of the
// library is held to the std::logic_error, each case in a child of its own,
// so that a case that ends the process on the base is reported.
//
// The code that fires is an element's from_text while the element is read,
// or a key's from_text in core's last conversion of a map's keys: by frames
// core makes every key again inside take_entries, the map's move-in, after
// the values were read (the review of round 0, its D1); by calls inside
// read_entries, a key before its value.
#include <tests/expected_access.h>
#include <tests/types.h>

#include <sgcl/core/collector.h>
#include <sgcl/core/deque.h>
#include <sgcl/core/field_list.h>
#include <sgcl/core/mapper.h>
#include <sgcl/core/sorted_map.h>
#include <sgcl/core/sorted_set.h>
#include <sgcl/core/string.h>
#include <sgcl/core/variant.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/cbor.h>
#include <sgcl/encoding/detail/typed_walks.h>
#include <sgcl/encoding/json.h>
#include <sgcl/immutable/vector.h>

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#include <gtest/gtest.h>

using namespace sgcl;
using namespace sgcl::encoding;

namespace reader_holders {
    // the typed walks by frames from their first level (true), or by calls
    // for their first 32 levels (false)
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
    constexpr uint64_t Dead = 0xDEADull;
    constexpr int64_t First = 1000;   // the first element's id
    constexpr size_t Count = 8;       // the elements of each container

    // The state of one run, plain data of the test's own
    struct state {
        int dead = 0;            // operations asked of a container of the program's destroyed
        int fired = 0;           // the holder emptied
        bool armed = false;
        int64_t fire_id = First;
        int key_calls = 0;       // the keys' from_text calls
        int key_fire_at = 0;     // the key's call that empties the holder (0: none)
        void* root = nullptr;    // the value being read, given to its tag's setter
        void (*empty)(void*) = nullptr;
    };

    state hs;

    void empty_now() {
        hs.armed = false;
        ++hs.fired;
        hs.empty(hs.root);
        collector::force_collect(true);
        collector::force_collect(true);
    }

    void fire(int64_t id) {
        if (hs.armed && id == hs.fire_id && hs.root) {
            empty_now();
        }
    }

    // An id whose reading is the program's code (from_text): the element
    // fire_id empties the holder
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

    // A map's key whose making is the program's code (from_text): the call
    // key_fire_at empties the holder
    struct fkey {
        int64_t v = 0;

        fkey() = default;
        explicit fkey(int64_t x) : v(x) {}

        string to_text() const {
            return string(std::to_string(v));
        }

        static optional<fkey> from_text(const string& s) {
            fkey k{std::stoll(std::string(s.as_string_view()))};
            ++hs.key_calls;
            if (hs.armed && hs.key_calls == hs.key_fire_at && hs.root) {
                empty_now();
            }
            return k;
        }

        friend bool operator==(const fkey& a, const fkey& b) noexcept {
            return a.v == b.v;
        }

        friend bool operator<(const fkey& a, const fkey& b) noexcept {
            return a.v < b.v;
        }
    };

    struct elem {
        fid id;
        int64_t tail = 0;

        void describe(field_list& f) {
            f.add("id", id);
            f.add("tail", tail);
        }

        friend bool operator==(const elem& a, const elem& b) noexcept {
            return a.id.v == b.id.v && a.tail == b.tail;
        }

        friend bool operator<(const elem& a, const elem& b) noexcept {
            return a.id.v < b.id.v;
        }
    };

    // ------------------------------------------------------------ the program's containers

    // Each marks itself dead in its destructor (a volatile store, kept in
    // Release) and counts an operation asked of it once dead, touching
    // nothing else of itself then
    struct marked {
        uint64_t magic = Alive;

        marked() = default;
        marked(const marked&) = default;
        marked& operator=(const marked&) = default;
        ~marked() {
            *static_cast<volatile uint64_t*>(&magic) = Dead;
        }

        bool alive() const noexcept {
            if (magic != Alive) {
                ++hs.dead;
                return false;
            }
            return true;
        }
    };

    // a sequence of pointers filled in place (push_back, clear), random access
    template<class E>
    struct pvec : marked {
        using value_type = E;
        sgcl::vector<E> items;

        size_t size() const {
            return alive() ? items.size() : 0;
        }
        const E* begin() const {
            return alive() ? items.data() : nullptr;
        }
        const E* end() const {
            return alive() ? items.data() + items.size() : nullptr;
        }
        E* begin() {
            return alive() ? items.data() : nullptr;
        }
        E* end() {
            return alive() ? items.data() + items.size() : nullptr;
        }
        void push_back(E&& e) {
            if (alive()) {
                items.push_back(std::move(e));
            }
        }
        void clear() {
            if (alive()) {
                items.clear();
            }
        }
    };

    // a set: key_type, an insert
    template<class E>
    struct pset : marked {
        using key_type = E;
        using value_type = E;
        sgcl::vector<E> items;

        size_t size() const {
            return alive() ? items.size() : 0;
        }
        const E* begin() const {
            return alive() ? items.data() : nullptr;
        }
        const E* end() const {
            return alive() ? items.data() + items.size() : nullptr;
        }
        void insert(E&& e) {
            if (alive()) {
                items.push_back(std::move(e));
            }
        }
        void clear() {
            if (alive()) {
                items.clear();
            }
        }
    };

    // a map, of text keys or of keys the program makes: built apart and
    // assigned whole
    template<class V, class K = string>
    struct pmap : marked {
        using key_type = K;
        using mapped_type = V;
        using value_type = std::pair<K, V>;
        sgcl::vector<value_type> items;

        pmap() = default;
        pmap(const pmap&) = default;
        pmap& operator=(const pmap& o) {
            if (alive()) {
                items = o.items;
            }
            return *this;
        }
        pmap& operator=(pmap&& o) {
            if (alive()) {
                items = o.items;
            }
            return *this;
        }
        size_t size() const {
            return alive() ? items.size() : 0;
        }
        const value_type* begin() const {
            return alive() ? items.data() : nullptr;
        }
        const value_type* end() const {
            return alive() ? items.data() + items.size() : nullptr;
        }
        void insert_or_assign(K&& k, V&& v) {
            if (alive()) {
                items.push_back(value_type(std::move(k), std::move(v)));
            }
        }
    };

    // an immutable sequence: push_back returns the new version, no clear
    template<class E>
    struct pimm : marked {
        using value_type = E;
        sgcl::vector<E> items;

        pimm() = default;
        pimm(const pimm&) = default;
        pimm& operator=(const pimm& o) {
            if (alive()) {
                items = o.items;
            }
            return *this;
        }
        pimm& operator=(pimm&& o) {
            if (alive()) {
                items = o.items;
            }
            return *this;
        }
        size_t size() const {
            return alive() ? items.size() : 0;
        }
        const E* begin() const {
            return alive() ? items.data() : nullptr;
        }
        const E* end() const {
            return alive() ? items.data() + items.size() : nullptr;
        }
        pimm push_back(E&& e) const {
            pimm n;
            if (alive()) {
                for (const E& x : items) {
                    n.items.push_back(x);
                }
                n.items.push_back(std::move(e));
            }
            return n;
        }
    };

    // ------------------------------------------------------------ the holders

    struct other {
        int64_t z = 0;

        void describe(field_list& f) {
            f.add("z", z);
        }
    };

    template<class C>
    struct box {
        C c;

        void describe(field_list& f) {
            f.add("c", c);
        }
    };

    template<class C>
    struct box2 {
        box<C> inner;

        void describe(field_list& f) {
            f.add("inner", inner);
        }
    };

    // The container one level below an optional (its value), two (the
    // optional's record holds it); two levels below a variant (its
    // alternative's record holds it: an alternative is a record) and three
    enum class holder : uint8_t { optional1, optional2, variant2, variant3 };

    const char* holder_name(holder h) {
        switch (h) {
            case holder::optional1:
                return "optional one level up";
            case holder::optional2:
                return "optional two levels up";
            case holder::variant2:
                return "variant two levels up";
            default:
                return "variant three levels up";
        }
    }

    template<class C>
    struct r_opt1 {
        int64_t tag = 0;
        std::optional<C> c;

        void describe(field_list& f) {
            f.add("tag", tag);
            f.add("c", c);
        }
    };

    template<class C>
    struct r_opt2 {
        int64_t tag = 0;
        std::optional<box<C>> b;

        void describe(field_list& f) {
            f.add("tag", tag);
            f.add("b", b);
        }
    };

    template<class C>
    struct r_var2 {
        int64_t tag = 0;
        sgcl::variant<box<C>, other> b;

        void describe(field_list& f) {
            f.add("tag", tag);
            f.add("b", b).tagged("kind", {"box", "other"});
        }
    };

    template<class C>
    struct r_var3 {
        int64_t tag = 0;
        sgcl::variant<box2<C>, other> b;

        void describe(field_list& f) {
            f.add("tag", tag);
            f.add("b", b).tagged("kind", {"box", "other"});
        }
    };

    template<class R>
    void empty_holder(void* p) {
        R& r = *static_cast<R*>(p);
        if constexpr (requires { r.c.reset(); }) {
            r.c.reset();
        } else if constexpr (requires { r.b.reset(); }) {
            r.b.reset();
        } else {
            r.b = other{7};
        }
    }

    // the tag read first, through a setter that is given the value being
    // read and keeps it (the program's code given its parent earlier)
    template<class R>
    void set_tag(R& r, int64_t v) {
        r.tag = v;
        hs.root = &r;
        hs.empty = &empty_holder<R>;
    }

    template<class R>
    mapper<R> root_mapper() {
        if constexpr (requires(R r) { r.c; }) {
            return mapper<R>({{"tag", set_tag<R>, [](const R& r) { return r.tag; }}, {"c", &R::c, &R::c}});
        } else if constexpr (requires(R r) { r.b.has_value(); }) {
            return mapper<R>({{"tag", set_tag<R>, [](const R& r) { return r.tag; }}, {"b", &R::b, &R::b}});
        } else {
            return mapper<R>({{"tag", set_tag<R>, [](const R& r) { return r.tag; }},
                              {"b", &R::b, &R::b, field_options{.names = {"box", "other"}, .tag = "kind"}}});
        }
    }

    template<class C>
    void fill(C& c) {
        using V = typename C::value_type;
        for (size_t i = 0; i < Count; ++i) {
            elem e;
            e.id.v = First + int64_t(i);
            e.tail = 5000 + int64_t(i);
            if constexpr (requires { typename C::mapped_type; }) {
                if constexpr (std::is_same_v<typename C::key_type, string>) {
                    c.insert_or_assign(string("k" + std::to_string(10 + i)), std::move(e));
                } else {
                    c.insert_or_assign(typename C::key_type(10 + i), std::move(e));
                }
            } else if constexpr (std::is_same_v<V, elem>) {
                if constexpr (requires { c.insert(std::move(e)); }) {
                    c.insert(std::move(e));
                } else if constexpr (requires { { c.push_back(std::move(e)) } -> std::same_as<C>; }) {
                    c = c.push_back(std::move(e));
                } else {
                    c.push_back(std::move(e));
                }
            } else {
                V p = make_tracked<elem>(e);
                c.push_back(std::move(p));
            }
        }
    }

    template<class R, class C>
    R make_root() {
        R r;
        r.tag = 3;
        C c;
        fill(c);
        if constexpr (requires { r.c; }) {
            r.c = std::move(c);
        } else if constexpr (requires { r.b.has_value(); }) {
            r.b = box<C>{std::move(c)};
        } else if constexpr (std::is_same_v<R, r_var2<C>>) {
            r.b = box<C>{std::move(c)};
        } else {
            r.b = box2<C>{box<C>{std::move(c)}};
        }
        return r;
    }

    enum class reader : uint8_t { parse, as, decode };

    const char* reader_name(reader w) {
        return w == reader::parse ? "json::parse" : w == reader::as ? "json::as" : "cbor::decode";
    }

    struct outcome {
        int dead = 0;
        int fired = 0;
        bool ok = false;      // read without an error
        bool logic = false;   // the gone holder's std::logic_error
        bool other = false;   // another exception
        std::string what;
    };

    // What fires: an element's from_text while it is read, or a key's
    // from_text in core's last conversion of the map's keys
    enum class moment : uint8_t { element, key };

    template<class R, class C>
    outcome run(reader w, int64_t element, moment at = moment::element) {
        outcome o;
        off_frame([&] {
            std::string text;
            json doc;
            std::vector<byte> bytes;
            {
                const R src = make_root<R, C>();
                text = std::string(value_of(json::stringify(src)).as_string_view());
                doc = value_of(json::parse(string_view(text)));
                auto b = value_of(cbor::encode(src));
                bytes.assign(b.begin(), b.end());
            }
            const mapper<R> m = root_mapper<R>();
            auto read = [&] {
                if (w == reader::parse) {
                    auto r = json::parse(string_view(text), m);
                    o.ok = r.has_value();
                    o.what = r ? std::string() : std::string(r.error().message().as_string_view());
                } else if (w == reader::as) {
                    auto r = doc.as(m);
                    o.ok = r.has_value();
                    o.what = r ? std::string() : std::string(r.error().message().as_string_view());
                } else {
                    auto r = cbor::decode(span<const byte>(bytes.data(), bytes.size()), m);
                    o.ok = r.has_value();
                    o.what = r ? std::string() : std::string(r.error().message().as_string_view());
                }
            };
            hs = state{};
            if (at == moment::key) {
                // a read that fires nothing counts the keys' from_text calls:
                // the last Count are core's last conversion, the move-in's
                hs.fire_id = -1;
                read();
                const int calls = hs.key_calls;
                o = outcome{};
                hs = state{};
                hs.fire_id = -1;
                hs.key_fire_at = calls - int(Count) + 1 + int(element);
            } else {
                hs.fire_id = First + element;
            }
            hs.armed = true;
            try {
                read();
            } catch (const std::logic_error& x) {
                o.logic = true;
                o.what = x.what();
            } catch (const std::exception& x) {
                o.other = true;
                o.what = x.what();
            }
            o.dead = hs.dead;
            o.fired = hs.fired;
            hs = state{};
        });
        collector::force_collect(true);
        return o;
    }

    // What every case asks: the holder emptied by the element's code, no
    // operation asked of the destroyed container, the read ended by the
    // gone holder's std::logic_error
    bool gone(const outcome& o) {
        return o.fired == 1 && o.dead == 0 && o.logic && !o.other;
    }

    std::string how(reader w, bool frames, holder h, const char* kind, int64_t e) {
        return std::string(reader_name(w)) + (frames ? " frames " : " calls ") + holder_name(h) + " " + kind + " element or key " + std::to_string(e);
    }

    void report(const std::string& name, const outcome& o) {
        std::fprintf(stderr, "HOLDERS %s: fired %d dead %d ok %d logic %d other %d %s\n", name.c_str(), o.fired, o.dead, int(o.ok), int(o.logic), int(o.other), o.what.substr(0, 160).c_str());
    }

    template<class C>
    outcome run_holder(reader w, holder h, int64_t e, moment at) {
        switch (h) {
            case holder::optional1:
                return run<r_opt1<C>, C>(w, e, at);
            case holder::optional2:
                return run<r_opt2<C>, C>(w, e, at);
            case holder::variant2:
                return run<r_var2<C>, C>(w, e, at);
            default:
                return run<r_var3<C>, C>(w, e, at);
        }
    }

    constexpr holder Holders[] = {holder::optional1, holder::optional2, holder::variant2, holder::variant3};
    constexpr reader Readers[] = {reader::parse, reader::as, reader::decode};
    constexpr int64_t Elements[] = {0, int64_t(Count) - 1};

    // A container of the program's: in this process, the registry counts
    template<class C>
    size_t program_case(const char* kind, moment at = moment::element) {
        size_t cases = 0;
        for (bool frames : {false, true}) {
            walks_by_frames hook(frames);
            for (reader w : Readers) {
                for (holder h : Holders) {
                    for (int64_t e : Elements) {
                        const std::string name = how(w, frames, h, kind, e);
                        const outcome o = run_holder<C>(w, h, e, at);
                        report(name, o);
                        EXPECT_TRUE(gone(o)) << name << ": fired " << o.fired << " dead " << o.dead << " ok " << o.ok << " logic " << o.logic << " " << o.what;
                        ++cases;
                    }
                }
            }
        }
        return cases;
    }

    // A container of the library's: each case in a child of its own (a
    // death test in the threadsafe style), the child exits 0 where it holds
    template<class C>
    size_t library_case(const char* kind, moment at = moment::element) {
        size_t cases = 0;
        for (bool frames : {false, true}) {
            for (reader w : Readers) {
                for (holder h : Holders) {
                    for (int64_t e : Elements) {
                        const std::string name = how(w, frames, h, kind, e);
                        EXPECT_EXIT(
                            {
                                walks_by_frames hook(frames);
                                const outcome o = run_holder<C>(w, h, e, at);
                                report(name, o);
                                std::fflush(stderr);
                                std::_Exit(gone(o) ? 0 : 1);
                            },
                            ::testing::ExitedWithCode(0), "")
                            << name;
                        ++cases;
                    }
                }
            }
        }
        return cases;
    }

    // walks × readers × holders × elements
    constexpr size_t CasesAKind = 2 * 3 * 4 * 2;
}

// The program's containers: a vector of pointers (the count read again), a
// set and an immutable sequence (the staged values taken in), a map (the
// entries moved in). On the base the reader asks the destroyed container
TEST(ReaderHolders, AProgramsContainerEmptiedAboveIsNeverAskedAgain) {
    using namespace reader_holders;
    size_t cases = 0;
    cases += program_case<pvec<tracked_ptr<elem>>>("program vector of pointers");
    cases += program_case<pset<elem>>("program set");
    cases += program_case<pimm<elem>>("program immutable sequence");
    cases += program_case<pmap<elem>>("program map");
    EXPECT_EQ(cases, 4 * CasesAKind);
}

TEST(ReaderHolders, ALibrarySetEmptiedAboveThrows) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    using namespace reader_holders;
    EXPECT_EQ(library_case<sorted_set<elem>>("sorted set"), CasesAKind);
}

TEST(ReaderHolders, ALibraryImmutableSequenceEmptiedAboveThrows) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    using namespace reader_holders;
    EXPECT_EQ(library_case<sgcl::immutable::vector<elem>>("immutable vector"), CasesAKind);
}

TEST(ReaderHolders, ALibraryMapEmptiedAboveThrows) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    using namespace reader_holders;
    const size_t texts = library_case<sorted_map<string, elem>>("sorted map of texts");
    const size_t integers = library_case<sorted_map<int64_t, elem>>("sorted map of integers");
    EXPECT_EQ(texts + integers, 2 * CasesAKind);
}

TEST(ReaderHolders, ALibraryVectorOfPointersEmptiedAboveThrows) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    using namespace reader_holders;
    EXPECT_EQ(library_case<sgcl::vector<tracked_ptr<elem>>>("vector of pointers"), CasesAKind);
    EXPECT_EQ(library_case<sgcl::deque<tracked_ptr<elem>>>("deque of pointers"), CasesAKind);
}

// A map whose keys the program makes (from_text): by frames core makes every
// key again inside take_entries, after the values, and assigns the map after
// the last; the program's code that empties the holder in that last
// conversion (its first key and its last) leaves core nothing to write, the
// read ending in std::logic_error. On fa0eb79ad core assigned the destroyed
// map and the read succeeded; by calls (each key between next() and the
// value) it ended so already
TEST(ReaderHolders, AKeysFromTextInCoresLastConversionIsCaught) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    using namespace reader_holders;
    const size_t program = program_case<pmap<elem, fkey>>("program map of keys made by from_text", moment::key);
    const size_t library = library_case<sorted_map<fkey, elem>>("sorted map of keys made by from_text", moment::key);
    EXPECT_EQ(program + library, 2 * CasesAKind);
}
