//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// protobuf::decode on any bytes into the types tools/sgcl_protoc.py writes of
// tests/encoding/protobuf/test.proto and test2.proto (every scalar, repeated
// and packed, maps, a oneof, presence, a tree, proto2's required) and into a
// message keeping its unknown fields. The first byte picks the type and the
// options; the rest is the input, read from a buffer of exactly its size
// (ASan sees a read past it). What must hold: a message refused is refused
// at an offset within the input; a message read encodes to bytes that decode
// to a message deep_equal to it, which encodes to the same bytes; merging
// the bytes into the message read twice over gives what decoding them twice
// gives; its proto3 JSON reads back to a message of the same JSON. A message
// of optionals, a oneof and a vector of records (mode 3 with bit 16) is also
// read and written through a mapper whose accessors are the program's code,
// so every optional's value, alternative and element is anchored and found
// again after each (DESIGN 1515): what that gives equals what the default
// view gives, refused alike, the same bytes and JSON written. The same
// message has numbers under a view's value form (package 1565): a member, a
// library vector and a std list of int64 (the member optional) whose form gives the number XORed
// with a constant (its own inverse; a std list's elements written from
// copies), read from the input in either spelling, packed or not: what the
// mapper reads is what the default view reads with the form applied, and it
// writes the default view's bytes and JSON. A vector under a form that gives
// its numbers as decimal texts (one string an occurrence) is read from the
// input as such, and what it reads is written and read again to the same.
// How many inputs reached the forms' paths is printed at the run's end, and
// a run of 1000 anchored inputs or more that reached none of them fails.
// Enumerations of unsigned types, 8 to 64 bits (mode 3 with bit 32, not 16),
// flat, packed, zigzagged, as a map's value and inside messages: read from
// the input under the invariants above, and a value built from the input's
// bytes over each type's whole range written and read back to itself, its
// JSON too (DESIGN 1565, round 4). A message read (an All, a Tree, the
// enumerations') is merged with one more element of a repeated field of
// messages under a max_depth of 1 to 4 drawn from the mode (bits 32 and 64):
// a refused merge leaves the message equal to what it was, its old elements
// read back before the field is touched; one taken gives what decoding the
// two together gives; how many were refused is printed, and a run of 1000
// such merges of trees or more that refused none fails. Every reading of
// the input (each type above, the mapper's included) is made again with
// every message indexed by decode's general form (pb_general_index, the
// tests' hook, package 1242): refused alike, at the same offset with the
// same code, or read to the same message, the same bytes written. How many
// readings reached the general form by themselves (a message's fields out
// of their order) is printed, and a run of 1000 readings or more of which
// none did fails. A message of pointers (mode 3 with bit 64, not 16 or 32:
// a pointer to its own type, a vector of pointers, a map's values, an
// optional of a pointer, a plain one), whose types reach no code of the
// program, so decode takes no hold on what its pointers lead to (DESIGN
// 1609), is read under the same invariants; how many such inputs met a
// pointer with the holds skipped is printed, and a run of 1000 of them or
// more of which none did fails (package 1242, round 1). Fixed arrays (mode
// 3 with bit 128, not 16, 32 or 64; DESIGN 1653) against the same message
// with vectors in their place, the input read into both, and a message made
// of occurrences of the arrays' fields, one for each of the input's first
// ten bytes: what the arrays take the vectors take, with
// the same elements, each field absent or of exactly its length; what the
// vectors take with every field at that length the arrays take; arrays
// built from the input's bytes are written and read back to themselves,
// their JSON too, and one element more is refused by type_mismatch; a merge
// into arrays of pointers that lead to one object gives each element an
// object of its own and leaves the program's. How many readings the arrays
// took with one of them filled is printed, and a run of 10000 readings or
// more of which none did fails.
// Built with libFuzzer (tests/fuzz/run.sh tests/encoding/fuzz/protobuf_fuzz.cpp)
// or replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/encoding/encoding.h>
#include <src/encoding/detail/protobuf_index.h>
#include <tests/encoding/protobuf/test.pb.h>
#include <tests/encoding/protobuf/test2.pb.h>
#include <tests/fuzz/input.h>
#include <tests/fuzz/memory.h>

#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <list>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <utility>

namespace {
    using namespace sgcl;
    using namespace sgcl::encoding;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    // A message of one known field, the rest kept as they came
    struct thin {
        int32_t i32 = 0;
        vector<byte> unknown;

        void describe(field_list& f) {
            f.add("i32", i32).number(1);
            f.keep_unknown(unknown);
        }
    };

    // The message the anchored walks go through: optionals, a oneof and a
    // vector of records, each record's fields set and got by the program's
    // code (lambdas), which empties nothing
    struct fz_leaf {
        int64_t a = 0;
        string s;

        void describe(field_list& f) {
            f.add("a", a).number(1);
            f.add("s", s).number(2);
        }
    };
    struct fz_mid {
        optional<fz_leaf> o;
        int64_t after = 0;

        void describe(field_list& f) {
            f.add("o", o).number(1);
            f.add("after", after).number(2);
        }
    };
    struct fz_top {
        int64_t tag = 0;
        optional<fz_leaf> o;
        optional<fz_mid> m;
        optional<variant<int64_t, fz_leaf>> v;
        vector<fz_leaf> l;
        vector<int64_t> r;       // under the XOR form
        std::list<int64_t> rl;   // under the XOR form, from copies
        optional<int64_t> x;     // under the XOR form, with presence
        vector<int64_t> t;       // under the text form (fz_texts)

        void describe(field_list& f) {
            f.add("tag", tag).number(1);
            f.add("o", o).number(2);
            f.add("m", m).number(3);
            f.add("v", v).oneof({"vn", "vl"}, {4, 5});
            f.add("l", l).number(6);
            f.add("r", r).number(7);
            f.add("rl", rl).number(8);
            f.add("x", x).number(9);
            f.add("t", t).number(10);
        }
    };

    // Pointers in every place a field may hold one, its types reaching no
    // code of the program (package 1242, round 1)
    struct fz_ptrs {
        int64_t a = 0;
        tracked_ptr<fz_ptrs> next;
        vector<tracked_ptr<fz_leaf>> l;
        map<int32_t, tracked_ptr<fz_leaf>> m;
        optional<tracked_ptr<fz_leaf>> o;
        tracked_ptr<fz_leaf> p;

        void describe(field_list& f) {
            f.add("a", a).number(1);
            f.add("next", next).number(2);
            f.add("l", l).number(3);
            f.add("m", m).number(4);
            f.add("o", o).number(5);
            f.add("p", p).number(6);
        }
    };

    // Fixed arrays in a message and in messages of a list (DESIGN 1653),
    // and the same fields with vectors in their place
    template<class E, size_t N, bool Fixed>
    using fz_row = std::conditional_t<Fixed, std::array<E, N>, vector<E>>;

    template<bool Fixed>
    struct fz_rows_in {
        fz_row<int64_t, 2, Fixed> z{};

        void describe(field_list& f) {
            f.add("z", z).number(1).zigzag();
        }
    };

    template<bool Fixed>
    struct fz_rows {
        int64_t tag = 0;
        fz_row<int32_t, 2, Fixed> n{};
        fz_row<float, 2, Fixed> d{};
        fz_row<string, 2, Fixed> s{};
        fz_row<fz_leaf, 2, Fixed> l{};
        vector<fz_rows_in<Fixed>> in;

        void describe(field_list& f) {
            f.add("tag", tag).number(1);
            f.add("n", n).number(2);
            f.add("d", d).number(3);
            f.add("s", s).number(4);
            f.add("l", l).number(5);
            f.add("in", in).number(6);
        }
    };

    // Fixed arrays whose elements are pointers, and optionals of them
    struct fz_row_ptrs {
        std::array<tracked_ptr<int64_t>, 2> z{};
        std::array<tracked_ptr<fz_leaf>, 2> l{};
        std::array<optional<tracked_ptr<int64_t>>, 2> m{};

        void describe(field_list& f) {
            f.add("z", z).number(1);
            f.add("l", l).number(2);
            f.add("m", m).number(3);
        }
    };

    template<class T>
    tracked_ptr<T> make_tracked_ptr(T v) {
        return make_tracked<T>(std::move(v));
    }

    // Enumerations of unsigned types (DESIGN 1565, round 4): every value of
    // each type is written and read back as itself
    enum class fz_u8 : uint8_t {};
    enum class fz_u16 : uint16_t {};
    enum class fz_u32 : uint32_t {};
    enum class fz_u64 : uint64_t {};

    struct fz_enum_in {
        fz_u32 u32{};
        fz_u64 u64{};

        void describe(field_list& f) {
            f.add("u32", u32).number(1);
            f.add("u64", u64).number(2);
        }
    };

    struct fz_enums {
        fz_u8 u8{};
        fz_u16 u16{};
        fz_u32 u32{};
        fz_u64 u64{};
        vector<fz_u8> r8;
        vector<fz_u64> r64;
        vector<fz_u32> z32;
        fz_u64 z64{};
        map<int32_t, fz_u16> m16;
        vector<fz_enum_in> in;

        void describe(field_list& f) {
            f.add("u8", u8).number(1);
            f.add("u16", u16).number(2);
            f.add("u32", u32).number(3);
            f.add("u64", u64).number(4);
            f.add("r8", r8).number(5);
            f.add("r64", r64).number(6);
            f.add("z32", z32).number(7).zigzag();
            f.add("z64", z64).number(8).zigzag();
            f.add("m16", m16).number(9);
            f.add("in", in).number(10);
        }
    };

    // The XOR form: its own inverse, every int64 to another
    constexpr int64_t Xor = 0x5a5a5a5a5a5a5a5a;
    int64_t fz_xor_get(const int64_t& v) {
        return v ^ Xor;
    }
    void fz_xor_set(int64_t& v, int64_t from) {
        v = from ^ Xor;
    }

    // The text form: a number as its decimal text; a text that is not one
    // refused by the setter (invalid_value)
    string fz_text_get(const int64_t& v) {
        return string(std::to_string(v));
    }
    bool fz_text_set(int64_t& v, string from) {
        const std::string_view s = from.as_string_view();
        const auto r = std::from_chars(s.data(), s.data() + s.size(), v);
        return r.ec == std::errc() && r.ptr == s.data() + s.size();
    }

    // The inputs that reached the forms' paths
    struct Reach {
        size_t anchored = 0;
        size_t xor_read = 0;      // a mapped message read with an element or a member under the XOR form
        size_t texts_read = 0;    // a message read from the input with an element under the text form
        size_t texts_refused = 0; // refused under the text form where the plain reading took the input
        size_t enums_built = 0;   // enumerations built from the input's bytes, written and read back
        size_t shallow = 0;       // merges of one more element under a small max_depth
        size_t shallow_trees = 0; // of them, into a Tree
        size_t shallow_refused = 0;
        size_t shallow_trees_refused = 0;
        size_t indexed = 0;       // readings made again by the general form
        size_t general = 0;       // of them, put in order by the general form by themselves
        size_t pointers = 0;      // inputs read into fz_ptrs
        size_t skipped = 0;       // of them, a pointer met with the holds skipped
        size_t arrays = 0;        // readings into fixed arrays
        size_t arrays_filled = 0; // of them, taken with an array at its length
    };
    Reach reach;

    void report() {
        std::fprintf(stderr, "protobuf_fuzz: %zu anchored inputs; xor read %zu, texts read %zu, texts refused %zu\n", reach.anchored, reach.xor_read, reach.texts_read,
                     reach.texts_refused);
        std::fprintf(stderr, "protobuf_fuzz: enumerations built %zu; shallow merges %zu (trees %zu), refused %zu (trees %zu)\n", reach.enums_built, reach.shallow,
                     reach.shallow_trees, reach.shallow_refused, reach.shallow_trees_refused);
        if (reach.anchored >= 1000 && (reach.xor_read == 0 || reach.texts_read == 0)) {
            __builtin_trap();
        }
        if (reach.shallow_trees >= 1000 && reach.shallow_trees_refused == 0) {
            __builtin_trap();
        }
        std::fprintf(stderr, "protobuf_fuzz: readings %zu, of them reaching the general form %zu\n", reach.indexed, reach.general);
        if (reach.indexed >= 1000 && reach.general == 0) {
            __builtin_trap();
        }
        std::fprintf(stderr, "protobuf_fuzz: messages of pointers %zu, of them a pointer met with the holds skipped %zu\n", reach.pointers, reach.skipped);
        if (reach.pointers >= 1000 && reach.skipped == 0) {
            __builtin_trap();
        }
        std::fprintf(stderr, "protobuf_fuzz: messages of fixed arrays %zu, of them taken with one filled %zu\n", reach.arrays, reach.arrays_filled);
        if (reach.arrays >= 10000 && reach.arrays_filled == 0) {
            __builtin_trap();
        }
    }
    // made on each input, on the stack: a mapper holds a tracked word. A
    // member is named twice, written and read: one alone only writes
    mapper<fz_top> fz_mapper() {
        const mapper<fz_leaf> leaf({
            {"a", [](fz_leaf& x, int64_t v) { x.a = v; }, [](const fz_leaf& x) { return x.a; }, {.number = 1}},
            {"s", [](fz_leaf& x, string v) { x.s = v; }, [](const fz_leaf& x) { return x.s; }, {.number = 2}},
        });
        const mapper<fz_mid> mid({
            {"o", &fz_mid::o, &fz_mid::o, leaf, {.number = 1}},
            {"after", &fz_mid::after, &fz_mid::after, {.number = 2}},
        });
        const mapper<int64_t> xf(fz_xor_set, fz_xor_get);
        return mapper<fz_top>({
            {"tag", &fz_top::tag, &fz_top::tag, {.number = 1}},
            {"o", &fz_top::o, &fz_top::o, leaf, {.number = 2}},
            {"m", &fz_top::m, &fz_top::m, mid, {.number = 3}},
            {"v", &fz_top::v, &fz_top::v, {.names = {"vn", "vl"}, .oneof = {4, 5}}},   // an entry's mapper is not of a variant's alternative
            {"l", &fz_top::l, &fz_top::l, leaf, {.number = 6}},
            {"r", &fz_top::r, &fz_top::r, xf, {.number = 7}},
            {"rl", &fz_top::rl, &fz_top::rl, xf, {.number = 8}},
            {"x", &fz_top::x, &fz_top::x, xf, {.number = 9}},
            {"t", &fz_top::t, &fz_top::t, {.number = 10}},
        });
    }

    // The same with the text form over t's numbers
    mapper<fz_top> fz_texts() {
        const mapper<int64_t> tf(fz_text_set, fz_text_get);
        return mapper<fz_top>({
            {"tag", &fz_top::tag, &fz_top::tag, {.number = 1}},
            {"t", &fz_top::t, &fz_top::t, tf, {.number = 10}},
        });
    }

    // what the default view read, with the XOR form applied to its numbers
    fz_top xored(const fz_top& plain) {
        fz_top x = clone(plain);
        for (int64_t& e : x.r) {
            e ^= Xor;
        }
        for (int64_t& e : x.rl) {
            e ^= Xor;
        }
        if (x.x) {
            *x.x ^= Xor;
        }
        return x;
    }

    bool same(const vector<byte>& a, const vector<byte>& b) {
        if (a.size() != b.size()) {
            return false;
        }
        for (size_t i = 0; i < a.size(); ++i) {
            if (a[i] != b[i]) {
                return false;
            }
        }
        return true;
    }

    // A reading of the input made by decode's one walk (or the general form
    // where the input's fields came out of order), then again with every
    // message indexed by the general form: the two agree (package 1242)
    template<class M, class Read>
    auto read_both_ways(Read read) -> decltype(read()) {
        namespace d = sgcl::encoding::detail;
        const uint64_t before = d::pb_general_indexed.count.load(std::memory_order_relaxed);
        auto one = read();
        ++reach.indexed;
        if (d::pb_general_indexed.count.load(std::memory_order_relaxed) != before) {
            ++reach.general;
        }
        sgcl_fuzz::unmetered again;   // the same reading made again
        d::pb_general_index = true;
        auto general = read();
        d::pb_general_index = false;
        check(bool(one) == bool(general));
        if (!one) {
            check(one.error().code() == general.error().code() && one.error().offset() == general.error().offset());
            check(one.error().message() == general.error().message() && one.error().path() == general.error().path());
        } else {
            check(deep_equal(*one, *general));
            check(same(protobuf::encode(*one), protobuf::encode(*general)));
        }
        return one;
    }

    // Under the text form: read from the input (a LEN occurrence one text,
    // a number's spelling refused), and what it reads written and read again
    // to the same, its JSON too
    void run_texts(span<const byte> in, const protobuf::options& o, bool plain_read) {
        const mapper<fz_top> m = fz_texts();
        auto read = protobuf::decode<fz_top>(in, m, o);
        if (!read) {
            check(read.error().offset() <= in.size());
            if (plain_read) {
                ++reach.texts_refused;
            }
            return;
        }
        if (!read->t.empty()) {
            ++reach.texts_read;
        }
        const vector<byte> b = protobuf::encode(*read, m);
        auto back = protobuf::decode<fz_top>(span<const byte>(b.data(), b.size()), m, o);
        check(bool(back) && read->tag == back->tag && read->t == back->t);
        if (o.check_utf8) {
            auto from = protobuf::from_json<fz_top>(protobuf::to_json(*read, m), m);
            check(bool(from) && from->tag == read->tag && from->t == read->t);
        }
    }

    void run_anchored(span<const byte> in, const protobuf::options& o) {
        ++reach.anchored;
        const mapper<fz_top> m = fz_mapper();
        auto plain = read_both_ways<fz_top>([&] { return protobuf::decode<fz_top>(in, o); });
        auto mapped = read_both_ways<fz_top>([&] { return protobuf::decode<fz_top>(in, m, o); });
        check(bool(plain) == bool(mapped));
        run_texts(in, o, bool(plain));
        if (!plain) {
            check(plain.error().code() == mapped.error().code() && plain.error().offset() == mapped.error().offset());
            return;
        }
        // the forms' values: the default view's with the form applied
        const fz_top expected = xored(*plain);
        check(deep_equal(expected, *mapped));
        if (!plain->r.empty() || !plain->rl.empty() || plain->x.has_value()) {
            ++reach.xor_read;
        }
        // written through the forms: the default view's bytes and JSON
        const vector<byte> b = protobuf::encode(*plain);
        const vector<byte> bm = protobuf::encode(*mapped, m);
        check(same(b, bm));
        if (o.check_utf8) {
            check(protobuf::to_json(*plain) == protobuf::to_json(*mapped, m));
            auto from = protobuf::from_json<fz_top>(protobuf::to_json(*plain), m);
            check(bool(from) && deep_equal(*from, *mapped));
        }
    }

    // One more element of a repeated field of messages, an empty one, as a
    // message's bytes: a Tree's kid (field 2), an All's Inner (field 20), an
    // fz_enum_in (field 10), an fz_ptrs's leaf (field 3); none for another
    // type
    template<class M>
    span<const byte> one_more() {
        static const uint8_t tree[] = {0x12, 0x00};
        static const uint8_t all[] = {0xa2, 0x01, 0x00};
        static const uint8_t enums[] = {0x52, 0x00};
        static const uint8_t ptrs[] = {0x1a, 0x00};
        if constexpr (std::is_same_v<M, sgcl_test::Tree>) {
            return span<const byte>(reinterpret_cast<const byte*>(tree), sizeof tree);
        } else if constexpr (std::is_same_v<M, sgcl_test::All>) {
            return span<const byte>(reinterpret_cast<const byte*>(all), sizeof all);
        } else if constexpr (std::is_same_v<M, fz_enums>) {
            return span<const byte>(reinterpret_cast<const byte*>(enums), sizeof enums);
        } else if constexpr (std::is_same_v<M, fz_ptrs>) {
            return span<const byte>(reinterpret_cast<const byte*>(ptrs), sizeof ptrs);
        } else {
            return span<const byte>();
        }
    }

    // A copy of a message read, b its bytes: clone's, but for the
    // enumerations' message, whose copy is decoded from its bytes: clone
    // copies an enumeration through its signed value, and a 64-bit unsigned
    // type's value of 2^63 or more comes out 0 (a defect of the graph tools,
    // reported in round 4 of package 1565, not this harness's to cover)
    template<class M>
    M copy_of(const M& m, const vector<byte>& b) {
        if constexpr (std::is_same_v<M, fz_enums>) {
            protobuf::options wide;
            wide.max_depth = 4096;
            sgcl_fuzz::exact c(b.data(), b.size());
            auto r = protobuf::decode<M>(c.bytes(), wide);
            check(bool(r));
            return std::move(*r);
        } else {
            (void)b;
            return clone(m);
        }
    }

    // m merged with one more element under max_depth shallow (1 to 4): a
    // refused merge leaves the message equal to what it was (the field's old
    // elements read back before it is touched, the data holding that field
    // alone); one taken gives what decoding m's bytes b and the element's
    // together gives
    template<class M>
    void merge_shallow(const M& m, const vector<byte>& b, const protobuf::options& o, uint32_t shallow) {
        const span<const byte> more = one_more<M>();
        if (more.empty()) {
            return;
        }
        ++reach.shallow;
        constexpr bool tree = std::is_same_v<M, sgcl_test::Tree>;
        if (tree) {
            ++reach.shallow_trees;
        }
        protobuf::options small = o;
        small.max_depth = shallow;
        const M before = copy_of(m, b);
        M into = copy_of(m, b);
        if (!protobuf::merge(into, more, small)) {
            ++reach.shallow_refused;
            if (tree) {
                ++reach.shallow_trees_refused;
            }
            check(deep_equal(into, before));
            return;
        }
        vector<byte> both(b.begin(), b.end());
        for (byte x : more) {
            both.push_back(x);
        }
        protobuf::options wide = o;
        wide.max_depth = 4096;
        sgcl_fuzz::exact d(both.data(), both.size());
        auto whole = protobuf::decode<M>(d.bytes(), wide);
        check(bool(whole));
        check(same(protobuf::encode(into), protobuf::encode(*whole)));
    }

    // An enumerations' message built from the input's bytes, each value over
    // its type's whole range: written and read back to itself, its JSON too
    void run_enum_values(span<const byte> in) {
        uint8_t raw[64] = {};
        const size_t n = in.size() < sizeof raw ? in.size() : sizeof raw;
        for (size_t i = 0; i < n; ++i) {
            raw[i] = uint8_t(in[i]);
        }
        auto u = [&raw](size_t at, size_t width) {
            uint64_t v = 0;
            for (size_t i = 0; i < width; ++i) {
                v |= uint64_t(raw[at + i]) << (8 * i);
            }
            return v;
        };
        fz_enums x;
        x.u8 = fz_u8(uint8_t(u(0, 1)));
        x.u16 = fz_u16(uint16_t(u(1, 2)));
        x.u32 = fz_u32(uint32_t(u(3, 4)));
        x.u64 = fz_u64(u(7, 8));
        x.r8.push_back(fz_u8(uint8_t(u(15, 1))));
        x.r8.push_back(fz_u8(uint8_t(u(16, 1))));
        x.r64.push_back(fz_u64(u(17, 8)));
        x.r64.push_back(fz_u64(u(25, 8)));
        x.z32.push_back(fz_u32(uint32_t(u(33, 4))));
        x.z64 = fz_u64(u(37, 8));
        x.m16[int32_t(u(45, 1))] = fz_u16(uint16_t(u(46, 2)));
        x.in.push_back(fz_enum_in{fz_u32(uint32_t(u(48, 4))), fz_u64(u(52, 8))});
        ++reach.enums_built;
        sgcl_fuzz::unmetered built;   // a fixed message, not the input's reading
        const vector<byte> b = protobuf::encode(x);
        sgcl_fuzz::exact copy(b.data(), b.size());
        auto back = protobuf::decode<fz_enums>(copy.bytes());
        check(bool(back) && deep_equal(*back, x));
        auto from = protobuf::from_json<fz_enums>(protobuf::to_json(x));
        check(bool(from) && deep_equal(*from, x));
    }

    // An array against the vector read of the same bytes: its elements, or
    // the type's default values where the vector has none; whether filled
    template<class A, class V>
    bool same_row(const A& a, const V& v) {
        if (v.empty()) {
            return false;
        }
        check(v.size() == a.size());
        for (size_t i = 0; i < a.size(); ++i) {
            check(deep_equal(a[i], v[i]));
        }
        return true;
    }

    // One reading into the arrays against the same into the vectors
    void compare_arrays(span<const byte> in, const protobuf::options& o) {
        ++reach.arrays;
        auto a = read_both_ways<fz_rows<true>>([&] { return protobuf::decode<fz_rows<true>>(in, o); });
        sgcl_fuzz::unmetered model;   // the vectors' reading, and what is made of both
        auto v = protobuf::decode<fz_rows<false>>(in, o);
        if (a) {
            check(bool(v) && a->tag == v->tag && a->in.size() == v->in.size());
            bool filled = same_row(a->n, v->n);
            filled |= same_row(a->d, v->d);
            filled |= same_row(a->s, v->s);
            filled |= same_row(a->l, v->l);
            for (size_t i = 0; i < a->in.size(); ++i) {
                filled |= same_row(a->in[i].z, v->in[i].z);
            }
            reach.arrays_filled += filled;
            const vector<byte> b = protobuf::encode(*a);
            sgcl_fuzz::exact copy(b.data(), b.size());
            protobuf::options wide = o;
            wide.max_depth = 4096;
            auto back = protobuf::decode<fz_rows<true>>(copy.bytes(), wide);
            check(bool(back) && deep_equal(*back, *a) && same(protobuf::encode(*back), b));
        } else if (v) {
            bool whole = v->n.size() == 2 && v->d.size() == 2 && v->s.size() == 2 && v->l.size() == 2;
            for (const auto& e : v->in) {
                whole &= e.z.size() == 2;
            }
            check(!whole);
        }
    }

    void run_arrays(span<const byte> in, const protobuf::options& o) {
        compare_arrays(in, o);
        // a message of occurrences of the arrays' fields, one for each of
        // the input's first bytes: single, packed by 0 to 3, messages
        // empty or not, in the bytes' order
        {
            sgcl_fuzz::unmetered spelled;
            static constexpr std::string_view pieces[16] = {
                std::string_view("\x10\x01", 2), std::string_view("\x12\x02\x05\x06", 4), std::string_view("\x12\x01\x07", 3), std::string_view("\x12\x00", 2),
                std::string_view("\x12\x03\x80\x01\x02", 5), std::string_view("\x1d\x00\x00\x80\x3f", 5), std::string_view("\x1a\x04\x00\x00\x00\x40", 6),
                std::string_view("\x1a\x08\x00\x00\x00\x40\x00\x00\x80\x3f", 10), std::string_view("\x22\x01x", 3), std::string_view("\x22\x00", 2),
                std::string_view("\x2a\x02\x08\x09", 4), std::string_view("\x2a\x00", 2), std::string_view("\x32\x04\x0a\x02\x01\x02", 6),
                std::string_view("\x32\x04\x08\x01\x08\x03", 6), std::string_view("\x32\x00", 2), std::string_view("\x08\x05", 2)};
            std::string wire;
            for (size_t i = 0; i < in.size() && i < 10; ++i) {
                wire += pieces[uint8_t(in[i]) & 15];
            }
            sgcl_fuzz::exact w(wire.data(), wire.size());
            compare_arrays(w.bytes(), o);
        }
        // arrays of the input's own bytes
        uint8_t raw[40] = {};
        for (size_t i = 0; i < in.size() && i < sizeof raw; ++i) {
            raw[i] = uint8_t(in[i]);
        }
        auto number = [&raw](size_t at) {
            uint64_t x = 0;
            for (size_t i = 0; i < 8; ++i) {
                x |= uint64_t(raw[at + i]) << (8 * i);
            }
            return x;
        };
        fz_rows<true> x;
        x.n = {int32_t(uint32_t(number(0))), int32_t(uint32_t(number(4)))};
        x.d = {float(int8_t(raw[8])), float(int8_t(raw[9]))};
        x.s = {string(std::to_string(raw[10])), string(size_t(raw[11]), 'x')};
        x.l = {fz_leaf{int64_t(number(12)), string("l")}, fz_leaf{int64_t(raw[20]), string()}};
        x.in.push_back({});
        x.in.push_back(fz_rows_in<true>{{int64_t(number(21)), int64_t(number(29))}});
        const vector<byte> b = protobuf::encode(x);
        sgcl_fuzz::exact copy(b.data(), b.size());
        auto back = protobuf::decode<fz_rows<true>>(copy.bytes());
        check(bool(back) && deep_equal(*back, x));
        auto from = protobuf::from_json<fz_rows<true>>(protobuf::to_json(x));
        check(bool(from) && deep_equal(*from, x));
        // one element more, of a field the input picks
        static constexpr uint8_t more[4][6] = {{0x10, 0x01}, {0x1d, 0, 0, 0, 0}, {0x22, 0x00}, {0x2a, 0x00}};
        static constexpr size_t sizes[4] = {2, 5, 2, 2};
        const size_t k = raw[37] & 3;
        vector<byte> past(b.begin(), b.end());
        for (size_t i = 0; i < sizes[k]; ++i) {
            past.push_back(byte(more[k][i]));
        }
        sgcl_fuzz::exact longer(past.data(), past.size());
        auto refused = protobuf::decode<fz_rows<true>>(longer.bytes());
        check(!refused && refused.error().code() == errc::type_mismatch);
        // merged over another message's: the elements replaced
        fz_rows<true> into;
        into.n = {7, 8};
        into.s = {string("a"), string("b")};
        check(bool(protobuf::merge(into, copy.bytes())) && deep_equal(into, x));
        // and into arrays whose elements lead to one object: each element
        // has an object of its own, the program's is not written into
        fz_row_ptrs shared;
        const auto number_held = make_tracked_ptr<int64_t>(int64_t(-1));
        const auto leaf_held = make_tracked_ptr<fz_leaf>(fz_leaf{-1, string("held")});
        shared.z = {number_held, number_held};
        shared.l = {leaf_held, leaf_held};
        shared.m = {number_held, number_held};
        fz_row_ptrs given;
        given.z = {make_tracked_ptr<int64_t>(int64_t(number(0))), make_tracked_ptr<int64_t>(int64_t(number(8)))};
        given.l = {make_tracked_ptr<fz_leaf>(x.l[0]), make_tracked_ptr<fz_leaf>(x.l[1])};
        given.m = {make_tracked_ptr<int64_t>(int64_t(number(16))), make_tracked_ptr<int64_t>(int64_t(raw[24]))};
        const vector<byte> g = protobuf::encode(given);
        sgcl_fuzz::exact gc(g.data(), g.size());
        auto read = read_both_ways<fz_row_ptrs>([&] { return protobuf::decode<fz_row_ptrs>(gc.bytes()); });
        check(bool(read) && deep_equal(*read, given));
        check(bool(protobuf::merge(shared, gc.bytes())) && deep_equal(shared, given));
        check(*number_held == -1 && leaf_held->a == -1 && shared.z[0] != shared.z[1] && shared.l[0] != shared.l[1]);
    }

    template<class M>
    void run(span<const byte> in, const protobuf::options& o, bool json_too, uint32_t shallow = 0) {
        auto m = read_both_ways<M>([&] { return protobuf::decode<M>(in, o); });
        if (!m) {
            check(m.error().offset() <= in.size());
            return;
        }
        const vector<byte> b = protobuf::encode(*m);
        // the memory mode measures the first reading, the writing and the
        // JSON both ways (tests/fuzz/memory.h); the bytes read back, merged
        // and decoded twice over are the same work again on the same input,
        // whose memory, counted whole, set the row at about nine readings
        // (fuzz-mem review)
        std::optional<sgcl_fuzz::unmetered> again;
        again.emplace();
        sgcl_fuzz::exact copy(b.data(), b.size());
        protobuf::options wide = o;
        wide.max_depth = 4096;
        auto back = protobuf::decode<M>(copy.bytes(), wide);
        check(bool(back));
        check(deep_equal(*back, *m));
        check(same(protobuf::encode(*back), b));
        // the bytes merged into what they read: as decoding them twice over
        M twice = copy_of(*m, b);
        if (protobuf::merge(twice, in, o)) {
            vector<byte> doubled(in.begin(), in.end());
            for (byte x : in) {
                doubled.push_back(x);
            }
            sgcl_fuzz::exact d(doubled.data(), doubled.size());
            auto whole = protobuf::decode<M>(d.bytes(), wide);
            check(bool(whole));
            check(same(protobuf::encode(twice), protobuf::encode(*whole)));
        }
        if (shallow) {
            merge_shallow(*m, b, o, shallow);
        }
        again.reset();
        if (json_too) {
            const json j = protobuf::to_json(*m);
            auto from = protobuf::from_json<M>(j);
            check(bool(from));
            sgcl_fuzz::unmetered repeat;   // written again: the same work
            check(protobuf::to_json(*from) == j);
        }
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 1 || size > (size_t(1) << 20)) {   // inputs up to 1 MiB (DESIGN 566 point 3: SGCL_FUZZ_MAX_LEN reaches them)
        return 0;
    }
    static const bool reported = std::atexit(report) == 0;
    (void)reported;
    namespace d = sgcl::encoding::detail;
    d::pb_general_indexed.armed.store(true, std::memory_order_relaxed);   // the general form's readings counted
    d::pb_holds_decided.armed.store(true, std::memory_order_relaxed);     // the types walked at their first pointer
    d::pb_pointer_holds.armed.store(true, std::memory_order_relaxed);     // the holds taken on what a pointer leads to
    const uint8_t mode = data[0];
    // the rest ends where the input ends: libFuzzer's buffer, no copy
    const span<const byte> in(reinterpret_cast<const byte*>(data) + 1, size - 1);
    protobuf::options o;
    o.check_utf8 = (mode & 4) == 0;
    o.max_depth = (mode & 8) ? 8 : 100;
    const uint32_t shallow = 1 + ((mode >> 5) & 3);   // a merge's max_depth, 1 to 4
    switch (mode & 3) {
        case 0:
            run<sgcl_test::All>(in, o, o.check_utf8, shallow);
            break;
        case 1:
            run<sgcl_test::Tree>(in, o, o.check_utf8, shallow);
            break;
        case 2:
            run<sgcl_test2::Old>(in, o, o.check_utf8);
            break;
        default:
            if (mode & 16) {
                run_anchored(in, o);
            } else if (mode & 32) {
                run<fz_enums>(in, o, o.check_utf8, 1 + ((mode >> 6) & 3));
                run_enum_values(in);
            } else if (mode & 64) {
                const uint64_t walked = d::pb_holds_decided.count.load(std::memory_order_relaxed);
                const uint64_t held = d::pb_pointer_holds.count.load(std::memory_order_relaxed);
                ++reach.pointers;
                run<fz_ptrs>(in, o, o.check_utf8, 1 + ((mode >> 7) & 1));
                if (d::pb_holds_decided.count.load(std::memory_order_relaxed) != walked && d::pb_pointer_holds.count.load(std::memory_order_relaxed) == held) {
                    ++reach.skipped;
                }
            } else if (mode & 128) {
                run_arrays(in, o);
            } else {
                run<thin>(in, o, false);
            }
            break;
    }
    return 0;
}
