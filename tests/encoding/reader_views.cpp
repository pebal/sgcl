//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A view of the call over a value that is neither a record nor a scalar — a
// pair, a tuple, a fixed array, a container — written by json and by cbor and
// read back by each (package 1528, DESIGN 1528):
// - a view with one readable entry at least: both write a map or an object of
//   the view's readable entries (cbor's keys as a record's);
// - a view with no readable entry (a mapper's entries of two elements, which
//   only set): both write the value as its kind writes it;
// - the readers under a mapper of named entries read a map or an object as a
//   record of the entries, each key through its setter, and any other item as
//   the kind plainly.
// So each format reads back its own writing under the same mapper. Before the
// package cbor ignored the view (it wrote the kind), json wrote an empty
// object for a view of setters alone, and both readers took a pair only as an
// array or refused json's object ("one representation expected").
//
// The expected texts and bytes are written by hand from the forms above, the
// JSON text of RFC 8259 and the CBOR heads of RFC 8949 (3.1: a major type in
// the top three bits, a length below 24 in the low five): a2 a map of two, 61
// a text of one byte, 82 an array of two.
#include <tests/expected_access.h>
#include <tests/types.h>

#include <sgcl/core/field_list.h>
#include <sgcl/core/map.h>
#include <sgcl/core/mapper.h>
#include <sgcl/core/sorted_map.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/cbor.h>
#include <sgcl/encoding/detail/typed_walks.h>
#include <sgcl/encoding/json.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

using namespace sgcl;
using namespace sgcl::encoding;

namespace reader_views {
    // the typed walks by frames from their first level (true), or by calls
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

    using P = std::pair<int32_t, int32_t>;
    using T3 = std::tuple<int32_t, int32_t, int32_t>;
    using A2 = std::array<int32_t, 2>;
    using V = sgcl::vector<int32_t>;
    using M = sorted_map<string, int32_t>;

    template<class K>
    struct holder {
        K x{};
        int32_t after = 9;

        void describe(field_list& f) {
            f.add("x", x);
            f.add("after", after);
        }
    };

    std::string hex_of(span<const byte> b) {
        std::string s;
        for (size_t i = 0; i < b.size(); ++i) {
            char x[4];
            std::snprintf(x, sizeof x, "%02x", unsigned(b[i]));
            s += x;
        }
        return s;
    }

    std::vector<byte> bytes_of(const std::string& hex) {
        std::vector<byte> out;
        for (size_t i = 0; i + 1 < hex.size(); i += 2) {
            out.push_back(byte(std::stoul(hex.substr(i, 2), nullptr, 16)));
        }
        return out;
    }

    // The three views of a kind: its entries readable alone (getters), set
    // alone (a mapper's entries of two elements), both
    template<class K>
    struct views {
        mapper_view<K> readable;
        mapper<K> setters;
        mapper<K> both;
    };

    // What each view writes: json's text and cbor's bytes of holder<K>
    struct written {
        const char* json;
        const char* cbor;
    };

    // One kind through its three views, by calls and by frames: the text and
    // the bytes each writer writes, and each reader (json::parse, json::as,
    // cbor::decode) reading back its own format's writing under the mapper
    // that sets (the readable view's under `both`), the other form too (the
    // plain kind under a mapper of entries, the entries under the setters).
    // The checks it made, counted. plain_object: the kind's own writing is
    // an object (a map), which a reader under a mapper of named entries reads
    // as a record of them: its plain form read so comes back with none of
    // its keys (each an unknown key, passed over as a record's), the
    // limit of the decided form, stated on decode.md
    template<class K>
    size_t kind(const char* what, const K& value, const views<K>& v, written readable, written setters, written both, bool plain_object = false) {
        size_t checks = 0;
        holder<K> h;
        h.x = value;
        auto equal_to = [&](const holder<K>& b, const written* form) {
            const bool keys_lost = plain_object && form == &setters;
            return b.x == (keys_lost ? K{} : h.x) && b.after == h.after;
        };
        for (const bool frames : {false, true}) {
            walks_by_frames hook(frames);
            const char* mode = frames ? "frames" : "calls";
            auto check = [&](const char* name, const auto& w, const mapper<K>& r, const written& expected) {
                auto equal = [&](const holder<K>& b) {
                    return equal_to(b, &expected);
                };
                const std::string jt(value_of(json::stringify(h, w)).as_string_view());
                EXPECT_EQ(jt, expected.json) << what << ' ' << name << ' ' << mode;
                const auto cb = value_of(cbor::encode(h, w));
                EXPECT_EQ(hex_of(span<const byte>(cb.data(), cb.size())), expected.cbor) << what << ' ' << name << ' ' << mode;
                checks += 2;
                // each format's own writing read back under r
                const auto jp = json::parse<holder<K>>(string_view(jt), r);
                EXPECT_TRUE(jp && equal(*jp)) << what << ' ' << name << ' ' << mode << " json::parse " << (jp ? "" : std::string(jp.error().message().as_string_view()));
                const json doc = value_of(json::parse(string_view(jt)));
                const auto ja = doc.as<holder<K>>(r);
                EXPECT_TRUE(ja && equal(*ja)) << what << ' ' << name << ' ' << mode << " json::as " << (ja ? "" : std::string(ja.error().message().as_string_view()));
                const auto cd = cbor::decode<holder<K>>(span<const byte>(cb.data(), cb.size()), r);
                EXPECT_TRUE(cd && equal(*cd)) << what << ' ' << name << ' ' << mode << " cbor::decode " << (cd ? "" : std::string(cd.error().message().as_string_view()));
                checks += 3;
            };
            check("readable", v.readable, v.both, readable);
            check("setters", v.setters, v.setters, setters);
            check("both", v.both, v.both, both);
            // the other form: the entries read through the setters alone,
            // the plain kind read under a mapper of entries
            for (const written* form : {&readable, &setters}) {
                auto equal = [&](const holder<K>& b) {
                    return equal_to(b, form);
                };
                for (const mapper<K>* r : {&v.setters, &v.both}) {
                    const auto jp = json::parse<holder<K>>(string_view(form->json), *r);
                    EXPECT_TRUE(jp && equal(*jp)) << what << " other form " << form->json << ' ' << mode;
                    const json doc = value_of(json::parse(string_view(form->json)));
                    const auto ja = doc.as<holder<K>>(*r);
                    EXPECT_TRUE(ja && equal(*ja)) << what << " other form, json::as " << form->json << ' ' << mode;
                    const std::vector<byte> b = bytes_of(form->cbor);
                    const auto cd = cbor::decode<holder<K>>(span<const byte>(b.data(), b.size()), *r);
                    EXPECT_TRUE(cd && equal(*cd)) << what << " other form " << form->cbor << ' ' << mode;
                    checks += 3;
                }
            }
            // under no view: the kind plainly, as before the package
            const std::string plain(value_of(json::stringify(h)).as_string_view());
            EXPECT_EQ(plain, setters.json) << what << ' ' << mode;
            const auto pb = value_of(cbor::encode(h));
            EXPECT_EQ(hex_of(span<const byte>(pb.data(), pb.size())), setters.cbor) << what << ' ' << mode;
            checks += 2;
        }
        return checks;
    }

    // a tuple's or an array's element by its index, as a view's entry
    template<class K, size_t I>
    int32_t get_at(const K& k) {
        return std::get<I>(k);
    }

    template<class K, size_t I>
    void set_at(K& k, int32_t v) {
        std::get<I>(k) = v;
    }
}

// The product: five kinds (a pair, a tuple, a fixed array, a vector, a map) ×
// three views (readable, setters, both) × by calls and by frames, each with
// json's text and cbor's bytes, the three readers on each format's own
// writing, the other form under two mappers and the kind under no view
TEST(ReaderViews, AViewOverAValueThatIsNoRecordIsWrittenAndReadBack) {
    using namespace reader_views;
    size_t checks = 0;
    {
        views<P> v{mapper_view<P>({{"a", &P::first}, {"c", &P::second}}),
                   mapper<P>({{"a", &P::first}, {"c", &P::second}}),
                   mapper<P>({{"a", &P::first, &P::first}, {"c", &P::second, &P::second}})};
        // {"a":3,"c":4}: a2 6161 03 6163 04; [3,4]: 82 03 04
        checks += kind<P>("pair", P(3, 4), v,
                          {R"({"x":{"a":3,"c":4},"after":9})", "a26178a2616103616304656166746572" "09"},
                          {R"({"x":[3,4],"after":9})", "a2617882030465616674657209"},
                          {R"({"x":{"a":3,"c":4},"after":9})", "a26178a2616103616304656166746572" "09"});
    }
    {
        views<T3> v{mapper_view<T3>({{"x", &get_at<T3, 0>}, {"y", &get_at<T3, 1>}, {"z", &get_at<T3, 2>}}),
                    mapper<T3>({{"x", &set_at<T3, 0>}, {"y", &set_at<T3, 1>}, {"z", &set_at<T3, 2>}}),
                    mapper<T3>({{"x", &set_at<T3, 0>, &get_at<T3, 0>}, {"y", &set_at<T3, 1>, &get_at<T3, 1>}, {"z", &set_at<T3, 2>, &get_at<T3, 2>}})};
        // {"x":5,"y":6,"z":7}: a3 6178 05 6179 06 617a 07; [5,6,7]: 83 05 06 07
        checks += kind<T3>("tuple", T3(5, 6, 7), v,
                           {R"({"x":{"x":5,"y":6,"z":7},"after":9})", "a26178a3617805617906617a0765616674657209"},
                           {R"({"x":[5,6,7],"after":9})", "a261788305060765616674657209"},
                           {R"({"x":{"x":5,"y":6,"z":7},"after":9})", "a26178a3617805617906617a0765616674657209"});
    }
    {
        views<A2> v{mapper_view<A2>({{"lo", &get_at<A2, 0>}, {"hi", &get_at<A2, 1>}}),
                    mapper<A2>({{"lo", &set_at<A2, 0>}, {"hi", &set_at<A2, 1>}}),
                    mapper<A2>({{"lo", &set_at<A2, 0>, &get_at<A2, 0>}, {"hi", &set_at<A2, 1>, &get_at<A2, 1>}})};
        // {"lo":1,"hi":2}: a2 626c6f 01 626869 02; [1,2]: 82 01 02
        checks += kind<A2>("fixed array", A2{1, 2}, v,
                           {R"({"x":{"lo":1,"hi":2},"after":9})", "a26178a2626c6f0162686902" "65616674657209"},
                           {R"({"x":[1,2],"after":9})", "a2617882010265616674657209"},
                           {R"({"x":{"lo":1,"hi":2},"after":9})", "a26178a2626c6f0162686902" "65616674657209"});
    }
    {
        // a vector by its text "1,2,3" and its count (read after the text,
        // which then resizes it to the count it has)
        auto set_csv = [](V& v, const string& s) {
            v.clear();
            const std::string t(s.as_string_view());
            size_t at = 0;
            while (at < t.size()) {
                size_t comma = t.find(',', at);
                if (comma == std::string::npos) {
                    comma = t.size();
                }
                v.push_back(int32_t(std::stol(t.substr(at, comma - at))));
                at = comma + 1;
            }
        };
        auto get_csv = [](const V& v) {
            std::string t;
            for (size_t i = 0; i < v.size(); ++i) {
                t += (i ? "," : "") + std::to_string(v[i]);
            }
            return string(t);
        };
        auto get_n = [](const V& v) { return int64_t(v.size()); };
        auto set_n = [](V& v, int64_t n) { v.resize(size_t(n)); };
        views<V> v{mapper_view<V>({{"csv", get_csv}, {"n", get_n}}),
                   mapper<V>({{"csv", set_csv}, {"n", set_n}}),
                   mapper<V>({{"csv", set_csv, get_csv}, {"n", set_n, get_n}})};
        // {"csv":"1,2,3","n":3}: a2 63637376 65 312c322c33 616e 03; [1,2,3]: 83 01 02 03
        checks += kind<V>("vector", V{1, 2, 3}, v,
                          {R"({"x":{"csv":"1,2,3","n":3},"after":9})", "a26178a2636373766531" "2c322c33616e0365616674657209"},
                          {R"({"x":[1,2,3],"after":9})", "a26178830102036561667465" "7209"},
                          {R"({"x":{"csv":"1,2,3","n":3},"after":9})", "a26178a2636373766531" "2c322c33616e0365616674657209"});
    }
    {
        // a map by the value of its key "k", under the entry "key_k"
        auto get_k = [](const M& m) {
            auto it = m.find(string("k"));
            return it == m.end() ? int32_t(0) : it->second;
        };
        auto set_k = [](M& m, int32_t v) { m.insert_or_assign(string("k"), v); };
        views<M> v{mapper_view<M>({{"key_k", get_k}}),
                   mapper<M>({{"key_k", set_k}}),
                   mapper<M>({{"key_k", set_k, get_k}})};
        M m;
        m.insert_or_assign(string("k"), 1);
        // {"key_k":1}: a1 656b65795f6b 01; {"k":1}: a1 616b 01
        checks += kind<M>("map", m, v,
                          {R"({"x":{"key_k":1},"after":9})", "a26178a1656b65795f6b0165616674657209"},
                          {R"({"x":{"k":1},"after":9})", "a26178a1616b0165616674657209"},
                          {R"({"x":{"key_k":1},"after":9})", "a26178a1656b65795f6b0165616674657209"}, true);
    }
    // per kind and walk: 3 views × 5 checks, 2 forms × 2 mappers × 3
    // readers, 2 under no view: 29; × 2 walks × 5 kinds
    EXPECT_EQ(checks, size_t(29 * 2 * 5));
}

// A scalar under a view of named entries, its representations (DESIGN
// 1538, the owner's "Tylko pierwszą"): both writers write the first readable
// one alone, in the order of the view's entries, json the object of that one
// key, cbor the map of it, the others not written; with no readable
// representation the scalar as its kind writes it. The readers take exactly
// one, as entry 529 has it: so each format reads its own writing back. On
// the base json wrote the object of every readable one ({"text":"abc",
// "len":3}, which its reader refused), cbor the plain value whatever the
// view, and json {} for a view of setters alone. The texts and bytes by hand
// from RFC 8259 and RFC 8949 3.1: a1 a map of one, 64 a text of four bytes
TEST(ReaderViews, AScalarIsWrittenAsItsFirstReadableRepresentation) {
    using namespace reader_views;
    using H = holder<string>;
    H h;
    h.x = string("abc");
    auto set_up = [](string& s, const string& v) { s = v; };
    auto get_up = [](const string& s) { return s; };
    auto get_len = [](const string& s) { return int64_t(s.size()); };
    auto set_len = [](string& s, int64_t n) { s = string(std::string(size_t(n), 'x')); };
    const mapper<string> one({{"text", set_up, get_up}});
    const mapper<string> two({{"text", set_up, get_up}, {"len", set_len, get_len}});
    const mapper<string> second({{"len", set_len}, {"text", set_up, get_up}});   // the first entry only sets
    const mapper<string> setters({{"text", set_up}});
    // {"x":{"text":"abc"},"after":9}: a2, 6178, a1 6474657874 63616263, 65616674657209
    const char* text_map = "a26178a164746578746361626365616674657209";
    size_t checks = 0;
    for (const bool frames : {false, true}) {
        walks_by_frames hook(frames);
        // one, two, and a first entry that only sets: the object or the map
        // of the text alone, each read back through its own mapper
        for (const mapper<string>* m : {&one, &two, &second}) {
            const std::string jt(value_of(json::stringify(h, *m)).as_string_view());
            EXPECT_EQ(jt, R"({"x":{"text":"abc"},"after":9})");
            const auto cb = value_of(cbor::encode(h, *m));
            EXPECT_EQ(hex_of(span<const byte>(cb.data(), cb.size())), text_map);
            EXPECT_EQ(value_of(json::parse<H>(string_view(jt), *m)).x, h.x);
            EXPECT_EQ(value_of(value_of(json::parse(string_view(jt))).as<H>(*m)).x, h.x);
            EXPECT_EQ(value_of(cbor::decode<H>(span<const byte>(cb.data(), cb.size()), *m)).x, h.x);
            checks += 5;
        }
        // setters alone: the scalar as its kind writes it, read back plainly
        const std::string j3(value_of(json::stringify(h, setters)).as_string_view());
        EXPECT_EQ(j3, R"({"x":"abc","after":9})");
        EXPECT_EQ(value_of(json::parse<H>(string_view(j3), setters)).x, h.x);
        const auto c3 = value_of(cbor::encode(h, setters));
        EXPECT_EQ(hex_of(span<const byte>(c3.data(), c3.size())), "a26178636162636561667465" "7209");
        EXPECT_EQ(value_of(cbor::decode<H>(span<const byte>(c3.data(), c3.size()), setters)).x, h.x);
        checks += 4;
        // the readers: a map of one key a representation, the plain value
        // plainly; a map or an object of two refused, a key of no entry too
        const std::vector<byte> plain = bytes_of("a26178636162636561667465" "7209");
        EXPECT_EQ(value_of(cbor::decode<H>(span<const byte>(plain.data(), plain.size()), two)).x, h.x);
        const std::vector<byte> pair2 = bytes_of("a26178a2647465787463616263636c656e0365616674657209");
        EXPECT_EQ(error_of(cbor::decode<H>(span<const byte>(pair2.data(), pair2.size()), two)).code(), errc::type_mismatch);
        EXPECT_EQ(error_of(json::parse<H>(string_view(R"({"x":{"text":"abc","len":3},"after":9})"), two)).code(), errc::type_mismatch);
        const std::vector<byte> unknown = bytes_of("a26178a1617a6361626365616674657209");
        EXPECT_EQ(error_of(cbor::decode<H>(span<const byte>(unknown.data(), unknown.size()), two)).code(), errc::unknown_field);
        checks += 4;
    }
    EXPECT_EQ(checks, size_t((15 + 4 + 4) * 2));
}

// A scalar whose representation has omit_empty and an empty value (the
// review of round 0, its D2; the coordinator's decision): omit_empty takes
// that representation out of what is written, and entry 1538 applies to what
// is left: the first readable representation not taken out, the scalar as its
// kind writes it where every readable one is taken out. One function decides
// it for calls and frames (written_representation). On fa0eb79ad json by
// calls wrote {"cents":0}, json by frames {} and cbor a0, the two last refused
// by their own readers. The texts by hand from RFC 8259, the bytes from RFC
// 8949 3.1: a1 a map of one, 65 a text of five bytes "cents", 63 "str", 61 a
// text of one byte, 00 and 05 the integers
namespace reader_views {
    struct money {
        int64_t cents = 0;

        string to_text() const {
            return string(std::to_string(cents));
        }

        static optional<money> from_text(const string& s) {
            return money{std::stoll(std::string(s.as_string_view()))};
        }
    };

    struct mholder {
        money m;
        int32_t after = 9;

        void describe(field_list& f) {
            f.add("m", m);
            f.add("after", after);
        }
    };
}

TEST(ReaderViews, AScalarsRepresentationTakenOutByOmitEmptyIsNotWritten) {
    using namespace reader_views;
    auto get_str = [](const money& x) { return string(std::to_string(x.cents)); };
    auto set_str = [](money& x, const string& s) { x.cents = std::stoll(std::string(s.as_string_view())); };
    // cents alone, omit_empty; cents omit_empty then a text; cents kept
    const mapper<money> alone({{"cents", &money::cents, &money::cents, field_options{.omit_empty = true}}});
    const mapper<money> then_text({{"cents", &money::cents, &money::cents, field_options{.omit_empty = true}}, {"str", set_str, get_str}});
    const mapper<money> kept({{"cents", &money::cents, &money::cents}, {"str", set_str, get_str}});
    struct row {
        const mapper<money>* m;
        int64_t cents;
        const char* json;
        const char* cbor;
    };
    // a2 616d <m> 656166746572 09: {"m":…,"after":9}
    const row rows[] = {
        {&alone, 0, R"({"m":"0","after":9})", "a2616d6130656166746572" "09"},                       // taken out: the kind's form, the text "0"
        {&alone, 5, R"({"m":{"cents":5},"after":9})", "a2616da16563656e747305656166746572" "09"},
        {&then_text, 0, R"({"m":{"str":"0"},"after":9})", "a2616da1637374726130656166746572" "09"},   // the second written
        {&then_text, 5, R"({"m":{"cents":5},"after":9})", "a2616da16563656e747305656166746572" "09"},
        {&kept, 0, R"({"m":{"cents":0},"after":9})", "a2616da16563656e747300656166746572" "09"},     // none taken out: as before
    };
    size_t checks = 0;
    for (const bool frames : {false, true}) {
        walks_by_frames hook(frames);
        for (const row& r : rows) {
            const std::string what = std::string(frames ? "frames" : "calls") + " cents " + std::to_string(r.cents) + " " + r.json;
            mholder h;
            h.m.cents = r.cents;
            const std::string jt(value_of(json::stringify(h, *r.m)).as_string_view());
            EXPECT_EQ(jt, r.json) << what;
            const auto cb = value_of(cbor::encode(h, *r.m));
            EXPECT_EQ(hex_of(span<const byte>(cb.data(), cb.size())), r.cbor) << what;
            EXPECT_EQ(value_of(json::parse<mholder>(string_view(jt), *r.m)).m.cents, r.cents) << what;
            EXPECT_EQ(value_of(value_of(json::parse(string_view(jt))).as<mholder>(*r.m)).m.cents, r.cents) << what;
            EXPECT_EQ(value_of(cbor::decode<mholder>(span<const byte>(cb.data(), cb.size()), *r.m)).m.cents, r.cents) << what;
            checks += 5;
        }
    }
    EXPECT_EQ(checks, size_t(5 * 5 * 2));
}

// The one kind whose own writing a reader cannot tell from a record of a
// view's entries: a map (its writing is an object, a map in cbor). Under a
// mapper whose entries only set, each writer writes the map as its kind
// writes it; read back through that mapper the object is a record of the
// entries, and the map's keys, none an entry, are passed over as unknown
// keys: the map comes back empty, with no error. Read without the view it
// comes back equal (DESIGN 1528, the coordinator's decision: one reading of
// an object under named entries, no second path). A change of this is a
// change of the decided form, seen here first
TEST(ReaderViews, AMapUnderSettersAloneIsWrittenAsTheMapAndNotReadBackThroughThem) {
    using namespace reader_views;
    using H = holder<M>;
    const mapper<M> setters({{"key_k", [](M& m, int32_t v) { m.insert_or_assign(string("k"), v); }}});
    H h;
    h.x.insert_or_assign(string("k"), 1);
    for (const bool frames : {false, true}) {
        walks_by_frames hook(frames);
        // json: written as the map
        const std::string jt(value_of(json::stringify(h, setters)).as_string_view());
        EXPECT_EQ(jt, R"({"x":{"k":1},"after":9})");
        // read back through the same mapper: no error, the map empty
        const auto jp = json::parse<H>(string_view(jt), setters);
        ASSERT_TRUE(jp);
        EXPECT_TRUE(jp->x.empty());
        EXPECT_EQ(jp->after, 9);
        const json doc = value_of(json::parse(string_view(jt)));
        const auto ja = doc.as<H>(setters);
        ASSERT_TRUE(ja);
        EXPECT_TRUE(ja->x.empty());
        // read without the view: equal
        const auto jn = json::parse<H>(string_view(jt));
        ASSERT_TRUE(jn);
        EXPECT_TRUE(jn->x == h.x);
        // cbor: written as the map, a1 616b 01
        const auto cb = value_of(cbor::encode(h, setters));
        EXPECT_EQ(hex_of(span<const byte>(cb.data(), cb.size())), "a26178a1616b0165616674657209");
        const auto cd = cbor::decode<H>(span<const byte>(cb.data(), cb.size()), setters);
        ASSERT_TRUE(cd);
        EXPECT_TRUE(cd->x.empty());
        EXPECT_EQ(cd->after, 9);
        const auto cn = cbor::decode<H>(span<const byte>(cb.data(), cb.size()));
        ASSERT_TRUE(cn);
        EXPECT_TRUE(cn->x == h.x);
    }
}

namespace reader_views {
    struct gen_inner {
        int32_t a = 0;
        string s;

        void describe(field_list& f) {
            f.add("a", a);
            f.add("s", s);
        }
    };

    // Every kind the package's writers dispatch on beside a view: a pair, a
    // tuple, a fixed array, a vector, a sorted map, a hash map, a pointer
    // and records
    struct gen_value {
        P p{};
        T3 t{};
        A2 a{};
        V v;
        M m;
        map<string, int64_t> h;
        tracked_ptr<gen_inner> ptr;
        sgcl::vector<gen_inner> inners;

        void describe(field_list& f) {
            f.add("p", p);
            f.add("t", t);
            f.add("a", a);
            f.add("v", v);
            f.add("m", m);
            f.add("h", h);
            f.add("ptr", ptr);
            f.add("inners", inners);
        }
    };

    uint64_t fnv(uint64_t h, span<const byte> b) {
        for (size_t i = 0; i < b.size(); ++i) {
            h = (h ^ uint64_t(b[i])) * 0x100000001b3ull;
        }
        return h;
    }
}

// What both writers write under no view, and under a view of a record (the
// paths the package leaves as they were), over 500 generated values: a
// digest of every text and every byte, printed. The same test run on the
// base's library (the seat's old-code program) prints the base's digests,
// which these equal (the report of package 1528 gives both runs): the
// package changes no byte written outside a view over a pair, a tuple, a
// fixed array or a container. Here the run checks what it can alone: each
// value read back equal by each format with no view
TEST(ReaderViews, BytesUnderNoViewAsOnTheBase) {
    using namespace reader_views;
    uint64_t state = 1528;
    auto next = [&](uint64_t bound) {
        state = state * 6364136223846793005ull + 1442695040888963407ull;
        return (state >> 33) % bound;
    };
    const mapper_view<gen_inner> inner_view({{"a", &gen_inner::a}});
    uint64_t dj = 0xcbf29ce484222325ull, dc = dj, vj = dj, vc = dj;
    size_t values = 0, equal = 0;
    for (int i = 0; i < 500; ++i) {
        gen_value g;
        g.p = {int32_t(next(1000)) - 500, int32_t(next(1u << 30))};
        g.t = {int32_t(next(70000)), int32_t(next(3)), -int32_t(next(1u << 31))};
        g.a = {int32_t(next(24)), int32_t(next(256))};
        for (uint64_t k = next(6); k > 0; --k) {
            g.v.push_back(int32_t(next(1u << 20)) - (1 << 19));
        }
        for (uint64_t k = next(5); k > 0; --k) {
            g.m.insert_or_assign(string("k" + std::to_string(next(40))), int32_t(next(100)));
            g.h.insert_or_assign(string("h" + std::to_string(next(40))), int64_t(next(1u << 31)) * 3);
        }
        if (next(2)) {
            g.ptr = make_tracked<gen_inner>(gen_inner{int32_t(next(9)), string(std::string(size_t(next(30)), 'x'))});
        }
        for (uint64_t k = next(4); k > 0; --k) {
            g.inners.push_back(gen_inner{int32_t(next(1000)), string("i" + std::to_string(k))});
        }
        const string jt = value_of(json::stringify(g));
        const auto cb = value_of(cbor::encode(g));
        dj = fnv(dj, span<const byte>(reinterpret_cast<const byte*>(jt.data()), jt.size()));
        dc = fnv(dc, span<const byte>(cb.data(), cb.size()));
        const string jv = value_of(json::stringify(g, inner_view));
        const auto cv = value_of(cbor::encode(g, inner_view));
        vj = fnv(vj, span<const byte>(reinterpret_cast<const byte*>(jv.data()), jv.size()));
        vc = fnv(vc, span<const byte>(cv.data(), cv.size()));
        const gen_value bj = value_of(json::parse<gen_value>(jt.as_string_view()));
        const gen_value bc = value_of(cbor::decode<gen_value>(span<const byte>(cb.data(), cb.size())));
        for (const gen_value* b : {&bj, &bc}) {
            equal += b->p == g.p && b->t == g.t && b->a == g.a && b->v == g.v && b->m == g.m && b->h == g.h
                && bool(b->ptr) == bool(g.ptr) && (!g.ptr || (b->ptr->a == g.ptr->a && b->ptr->s == g.ptr->s))
                && b->inners.size() == g.inners.size();
        }
        ++values;
    }
    std::printf("READER VIEWS digests over %zu values: no view json %016llx cbor %016llx; a record's view json %016llx cbor %016llx\n",
                values, (unsigned long long)dj, (unsigned long long)dc, (unsigned long long)vj, (unsigned long long)vc);
    EXPECT_EQ(values, size_t(500));
    EXPECT_EQ(equal, size_t(1000));
}
