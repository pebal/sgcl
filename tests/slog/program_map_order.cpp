//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The handlers write a map in its keys' order (Go's %v, json.Marshal): a
// program's own map type with no find, whose values cannot be copied (DESIGN
// 1550). Each value carries a canary its destructor overwrites, at an offset
// past what the system allocator writes into a freed block.
// - Values with JSON of their own, the first value's to_json erasing two
//   later entries of the same map: no value is read after the erase
//   destroyed it. The text handler walks such a map in its own order and
//   orders what it wrote (package 1522), so this test passes on the code
//   before DESIGN 1550 too: a regression test of slog's own path; the old
//   code's read after free is shown by core's ValueOpsProgramMap and
//   encoding's GraphProgramMap.
// - Plain records (their fields read by their places): the handlers ask
//   core's sorted_plain iteration, which such a map is served by, and write
//   it in key order with no exception (core refuses the held form,
//   EntryOrder::sorted, for this map).
#include <tests/slog/common.h>
#include <sgcl/encoding/json.h>
#include <sgcl/io/stream.h>
#include <sgcl/slog/logger.h>

#include <cstdint>
#include <cstdio>
#include <functional>
#include <map>
#include <string>
#include <type_traits>
#include <utility>

using namespace sgcl;

namespace slog_program_map_test {
    constexpr uint64_t Alive = 0xA11CEA11CEA11CEull;
    constexpr uint64_t Destroyed = 0xDEADDEADDEADDEADull;

    struct program_map;

    // the map the value of v 1 erases from, once, and the reads of a value
    // whose canary is not alive
    program_map* erase_from = nullptr;
    int freed_reads = 0;

    struct val {
        int v = 0;
        uint64_t pad[4] = {};
        uint64_t mark = Alive;

        val() = default;
        explicit val(int x) : v(x) {}
        val(const val&) = delete;
        val& operator=(const val&) = delete;
        val(val&& o) noexcept : v(o.v) {}
        val& operator=(val&& o) noexcept {
            v = o.v;
            return *this;
        }
        ~val() {
            *static_cast<volatile uint64_t*>(&mark) = Destroyed;
        }

        encoding::json to_json() const;
        static optional<val> from_json(const encoding::json&) {
            return val{};
        }
    };

    // A map of the program's: iteration, size, insertion and erase, no find
    struct program_map {
        using key_type = int64_t;
        using mapped_type = val;
        using value_type = std::pair<const int64_t, val>;
        using iterator = std::map<int64_t, val>::iterator;
        using const_iterator = std::map<int64_t, val>::const_iterator;

        std::map<int64_t, val> m;

        iterator begin() {
            return m.begin();
        }
        iterator end() {
            return m.end();
        }
        const_iterator begin() const {
            return m.begin();
        }
        const_iterator end() const {
            return m.end();
        }
        size_t size() const {
            return m.size();
        }
        val& operator[](int64_t k) {
            return m[k];
        }
        void erase(int64_t k) {
            m.erase(k);
        }
    };

    encoding::json val::to_json() const {
        if (*static_cast<const volatile uint64_t*>(&mark) != Alive) {
            ++freed_reads;
            return encoding::json(-1);
        }
        if (v == 1 && erase_from) {
            program_map* m = erase_from;
            erase_from = nullptr;
            m->erase(103);
            m->erase(105);
        }
        return encoding::json(v);
    }

    struct holder {
        program_map m;

        void describe(field_list& f) {
            f.add("m", m);
        }
    };

    // A plain record that moves and cannot be copied
    struct rec {
        int v = 0;
        uint64_t pad[4] = {};
        uint64_t mark = Alive;

        rec() = default;
        explicit rec(int x) : v(x) {}
        rec(const rec&) = delete;
        rec& operator=(const rec&) = delete;
        rec(rec&& o) noexcept : v(o.v) {}
        rec& operator=(rec&& o) noexcept {
            v = o.v;
            return *this;
        }
        ~rec() {
            *static_cast<volatile uint64_t*>(&mark) = Destroyed;
        }

        void describe(field_list& f) {
            f.add("v", v);
        }
    };

    // The program's map of plain records: iteration, size, insertion, no find
    struct record_map {
        using key_type = int64_t;
        using mapped_type = rec;
        using value_type = std::pair<const int64_t, rec>;
        using iterator = std::map<int64_t, rec>::iterator;
        using const_iterator = std::map<int64_t, rec>::const_iterator;

        std::map<int64_t, rec> m;

        iterator begin() {
            return m.begin();
        }
        iterator end() {
            return m.end();
        }
        const_iterator begin() const {
            return m.begin();
        }
        const_iterator end() const {
            return m.end();
        }
        size_t size() const {
            return m.size();
        }
        rec& operator[](int64_t k) {
            return m[k];
        }
    };

    struct records {
        record_map m;

        void describe(field_list& f) {
            f.add("m", m);
        }
    };

    // The same map as a hashed one (it names a hasher): the JSON handler
    // writes it in its keys' text order, as json.Marshal writes a map
    struct hashed_record_map : record_map {
        using hasher = std::hash<int64_t>;   // lint-std-hash: ok the type is named, nothing is hashed
    };

    struct hashed_records {
        hashed_record_map m;

        void describe(field_list& f) {
            f.add("m", m);
        }
    };

    template<class M>
    concept finds = requires(const M& m) { m.find(typename M::key_type{}); };
    static_assert(!finds<record_map> && !std::is_copy_constructible_v<rec>);

    // 3, 25, 100, 7: the keys' text order is 100 25 3 7
    template<class R>
    R four() {
        R r;
        for (int k : {3, 25, 100, 7}) {
            r.m[k] = rec(k);
        }
        return r;
    }
}

using namespace slog_program_map_test;

// Every value the text handler gives to_json is alive: the erased entries
// are passed over or written alive, never read through a freed place
TEST(SlogProgramMap, ErasedValueNotReadInKeyOrder) {
    holder h;
    for (int i = 1; i <= 6; ++i) {
        h.m[100 + i] = val(i);
    }
    erase_from = &h.m;
    freed_reads = 0;
    io::buffer out;
    slog::logger(slog::options{.out = out, .level = slog::level(-100), .utc = true}).info("walk", "h", h);
    const std::string text = slog_test::text_of(out);
    std::printf("%s", text.c_str());
    EXPECT_EQ(h.m.size(), 4u);
    EXPECT_EQ(freed_reads, 0) << text;
    erase_from = nullptr;
}

// The text handler: the map of plain records in its keys' text order, no
// exception
TEST(SlogProgramMap, PlainRecordsInKeyOrderText) {
    records r = four<records>();
    io::buffer out;
    EXPECT_NO_THROW(slog::logger(slog::options{.out = out, .level = slog::level(-100), .utc = true}).info("walk", "r", r));
    const std::string text = slog_test::text_of(out);
    EXPECT_NE(text.find("r.m=\"map[100:{v:100} 25:{v:25} 3:{v:3} 7:{v:7}]\""), std::string::npos) << text;
}

// The JSON handler: the hashed map of plain records in its keys' text order,
// the map that is not hashed in its own, no exception
TEST(SlogProgramMap, PlainRecordsJson) {
    hashed_records h = four<hashed_records>();
    records r = four<records>();
    io::buffer out;
    slog::logger log(slog::options{.out = out, .level = slog::level(-100), .json = true, .utc = true});
    EXPECT_NO_THROW(log.info("walk", "h", h, "r", r));
    const std::string text = slog_test::text_of(out);
    EXPECT_NE(text.find("\"h\":{\"m\":{\"100\":{\"v\":100},\"25\":{\"v\":25},\"3\":{\"v\":3},\"7\":{\"v\":7}}}"), std::string::npos) << text;
    EXPECT_NE(text.find("\"r\":{\"m\":{\"3\":{\"v\":3},\"7\":{\"v\":7},\"25\":{\"v\":25},\"100\":{\"v\":100}}}"), std::string::npos) << text;
}

// A program's map of text keys whose size() says one entry while its
// iteration gives forty (its size() and iterator are the program's code,
// RULES pitfall 35), logged by the handlers' plain branches (a string key,
// plain values): every entry written once, in the keys' order. Core's
// gathering by places sized its room from size() and wrote past the frame's
// 16 slots (review of DESIGN 1550, D1)
namespace slog_lying_size_test {
    template<bool Hashed>
    struct lying_map {
        using key_type = std::string;
        using mapped_type = int;
        using value_type = std::pair<const std::string, int>;
        using iterator = std::map<std::string, int, std::greater<>>::iterator;
        using const_iterator = std::map<std::string, int, std::greater<>>::const_iterator;

        std::map<std::string, int, std::greater<>> m;   // iterated in reverse: the order is the handler's

        iterator begin() {
            return m.begin();
        }
        iterator end() {
            return m.end();
        }
        const_iterator begin() const {
            return m.begin();
        }
        const_iterator end() const {
            return m.end();
        }
        size_t size() const {
            return 1;   // says one entry, gives forty
        }
        int& operator[](const std::string& k) {
            return m[k];
        }
    };

    struct lying_hashed : lying_map<true> {
        using hasher = std::hash<std::string>;   // lint-std-hash: ok the type is named, nothing is hashed
    };

    template<class M>
    struct holder {
        M m;

        void describe(field_list& f) {
            f.add("m", m);
        }
    };

    template<class M>
    holder<M> forty() {
        holder<M> h;
        for (int i = 0; i < 40; ++i) {
            char k[8];
            std::snprintf(k, sizeof k, "k%02d", i);
            h.m[k] = i;
        }
        return h;
    }

    // "k00:0 k01:1 … k39:39" with the separators of the form asked
    std::string expected(const char* open, const char* sep, const char* close, bool quoted) {
        std::string s = open;
        for (int i = 0; i < 40; ++i) {
            char e[24];
            std::snprintf(e, sizeof e, quoted ? "\"k%02d\":%d" : "k%02d:%d", i, i);
            if (i) s += sep;
            s += e;
        }
        return s + close;
    }
}

TEST(SlogProgramMap, LyingSizeText) {
    auto h = slog_lying_size_test::forty<slog_lying_size_test::lying_map<false>>();
    io::buffer out;
    slog::logger(slog::options{.out = out, .level = slog::level(-100), .utc = true}).info("walk", "h", h);
    const std::string text = slog_test::text_of(out);
    EXPECT_NE(text.find("h.m=\"" + slog_lying_size_test::expected("map[", " ", "]", false) + "\""), std::string::npos) << text;
}

TEST(SlogProgramMap, LyingSizeJson) {
    auto h = slog_lying_size_test::forty<slog_lying_size_test::lying_hashed>();
    io::buffer out;
    slog::logger(slog::options{.out = out, .level = slog::level(-100), .json = true, .utc = true}).info("walk", "h", h);
    const std::string text = slog_test::text_of(out);
    EXPECT_NE(text.find("\"h\":{\"m\":" + slog_lying_size_test::expected("{", ",", "}", true) + "}"), std::string::npos) << text;
}
