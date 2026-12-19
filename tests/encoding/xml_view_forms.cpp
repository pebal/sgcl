//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A value of a kind that is no record under a view of named entries, in
// xml's typed walks (DESIGN 1538, package 1515). Readable entries are those
// with a getter.
//
// A scalar (a type with to_text and from_text): two or more readable
// entries write the first readable one alone, in the order of the view's
// entries; one readable writes it; none writes the scalar's own text, as its
// kind writes it without the view. The reader takes exactly one
// representation (DESIGN 529).
//
// A pair, a tuple, a fixed array, a container: one or more readable entries
// write a child for each; the reader takes the element's children as a
// record's fields through the view's entries (an unknown child passed over,
// a repeated child read from its first element, the children in any order:
// a described record's rules). None readable: the value as its kind writes
// it without the view (a pair or a tuple has no form in XML, at the root and
// as a record's field; a list has no element of its own at the root). A list
// takes a view of its own type only as the call's value: an entry's view is
// of the list's elements (core's mapper_view), so a list that is a record's
// field never meets its type's view.
//
// Every case by calls and by frames from the first level.
#include <tests/expected_access.h>

#include <sgcl/core/field_list.h>
#include <sgcl/core/mapper.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/detail/typed_walks.h>
#include <sgcl/encoding/xml.h>

#include <gtest/gtest.h>

#include <array>
#include <charconv>
#include <cstdint>
#include <string>
#include <string_view>
#include <system_error>
#include <tuple>
#include <utility>

using namespace sgcl;
using namespace sgcl::encoding;

namespace xml_view_forms {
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

    // a length in points, with a text of its own: a scalar of kind text
    struct len {
        int64_t pt = 0;

        string to_text() const {
            return string(std::to_string(pt));
        }

        static optional<len> from_text(const string& s) {
            const std::string_view v = s.as_string_view();
            int64_t n = 0;
            auto [end, ec] = std::from_chars(v.data(), v.data() + v.size(), n);
            if (ec != std::errc() || end != v.data() + v.size()) {
                return nullopt;
            }
            return len{n};
        }

        bool operator==(const len&) const = default;
    };

    template<class T>
    struct holder {
        T v{};

        void describe(field_list& f) {
            f.add("v", v);
        }
    };

    // the text written, or "error: " and the error's message
    template<class T>
    std::string written(const T& value, const mapper_view<T>& m, bool frames, std::string_view name = "v") {
        walks_by_frames hook(frames);
        auto w = xml::stringify(string(name), value, m);
        return w ? std::string(w->as_string_view()) : "error: " + std::string(w.error().message().as_string_view());
    }

    // the error's message of a read, or "" when it succeeded (into out)
    template<class T>
    std::string read(std::string_view text, const mapper<T>& m, bool frames, T& out) {
        walks_by_frames hook(frames);
        auto r = xml::parse<T>(text, m);
        if (!r) {
            return std::string(r.error().message().as_string_view());
        }
        out = *r;
        return "";
    }

    // the views of a kind's two members (s1/g1 the first, s2/g2 the
    // second): both readable, the first alone, the second alone, none
    template<class T, class S1, class G1, class S2, class G2>
    struct views {
        mapper<T> both;
        mapper<T> first;
        mapper<T> second;
        mapper<T> none;
        views(const char* a, const char* b, S1 s1, G1 g1, S2 s2, G2 g2)
        : both({{a, s1, g1}, {b, s2, g2}}), first({{a, s1, g1}, {b, s2}}), second({{a, s1}, {b, s2, g2}}), none({{a, s1}, {b, s2}}) {
        }
    };
    template<class T, class S1, class G1, class S2, class G2>
    views<T, S1, G1, S2, G2> make_views(const char* a, const char* b, S1 s1, G1 g1, S2 s2, G2 g2) {
        return views<T, S1, G1, S2, G2>(a, b, s1, g1, s2, g2);
    }

    // A kind that is no scalar: the round trip with two readable entries
    // and with one, none at the root and as a record's field, an unknown
    // child, a repeated child and the children out of order; `two` the text
    // of both, `one` of the first alone, `root` the error of none at the
    // root, `field` the error of none as holder's field `v` (a pair, a tuple;
    // a list's field never meets its type's view)
    template<class T, bool list, class V>
    void kind_case(const char* what, const T& value, const T& first_only, const V& vs, const std::string& two, const std::string& one,
                   const std::string& root, const std::string& field, const T& unknown_read, const std::string& unknown,
                   const std::string& repeated, const std::string& reordered) {
        for (bool frames : {false, true}) {
            const char* how = frames ? " (by frames)" : " (by calls)";
            EXPECT_EQ(written(value, vs.both, frames), two) << what << how;
            T back{};
            EXPECT_EQ(read(two, vs.both, frames, back), "") << what << how;
            EXPECT_EQ(back, value) << what << how;
            EXPECT_EQ(written(value, vs.first, frames), one) << what << how;
            T back1{};
            EXPECT_EQ(read(one, vs.first, frames, back1), "") << what << how;
            EXPECT_EQ(back1, first_only) << what << how;
            EXPECT_EQ(written(value, vs.none, frames), root) << what << " none readable at the root" << how;
            if constexpr (!list) {
                holder<T> b;
                b.v = value;
                const mapper_view<holder<T>> bv({{"v", &holder<T>::v, mapper_view<T>(vs.none)}});
                const std::string f = written(b, bv, frames, "r");
                EXPECT_EQ(f, field) << what << " none readable as a field" << how;
            }
            T u{};
            EXPECT_EQ(read(unknown, vs.both, frames, u), "") << what << " an unknown child" << how;
            EXPECT_EQ(u, unknown_read) << what << " an unknown child" << how;
            T r{};
            EXPECT_EQ(read(repeated, vs.both, frames, r), "") << what << " a repeated child" << how;
            EXPECT_EQ(r, value) << what << " a repeated child: its first element" << how;
            T o{};
            EXPECT_EQ(read(reordered, vs.both, frames, o), "") << what << " the children out of order" << how;
            EXPECT_EQ(o, value) << what << " the children out of order" << how;
        }
    }
}

// A scalar under a view with two readable entries writes the first alone
// (red on the base: both written, the read refused as two representations),
// as a record's field too; it reads back
TEST(XmlViewForms, AScalarWithTwoReadableEntriesWritesTheFirstAlone) {
    using namespace xml_view_forms;
    auto vs = make_views<len>(
        "pt", "in", [](len& x, int64_t v) { x.pt = v; }, [](const len& x) { return x.pt; }, [](len& x, int64_t v) { x.pt = v * 72; },
        [](const len& x) { return x.pt / 72; });
    const len v{144};
    for (bool frames : {false, true}) {
        const char* how = frames ? " (by frames)" : " (by calls)";
        EXPECT_EQ(written(v, vs.both, frames), "<v><pt>144</pt></v>") << how;
        len back{};
        EXPECT_EQ(read(written(v, vs.both, frames), vs.both, frames, back), "") << how;
        EXPECT_EQ(back, v) << how;
        holder<len> b;
        b.v = v;
        const mapper<holder<len>> bv({{"v", &holder<len>::v, &holder<len>::v, vs.both}});
        EXPECT_EQ(written(b, bv, frames, "r"), "<r><v><pt>144</pt></v></r>") << how;
        holder<len> bb{};
        EXPECT_EQ(read(written(b, bv, frames, "r"), bv, frames, bb), "") << how;
        EXPECT_EQ(bb.v, v) << how;
        // the reader still takes exactly one representation (DESIGN 529)
        len two{};
        EXPECT_EQ(read("<v><pt>144</pt><in>2</in></v>", vs.both, frames, two), "1:1 /v: one representation expected, got pt, in") << how;
    }
}

// A first entry that only sets, a second that reads: the second written,
// the value read back through it
TEST(XmlViewForms, AScalarWritesItsFirstReadableEntry) {
    using namespace xml_view_forms;
    auto vs = make_views<len>(
        "pt", "in", [](len& x, int64_t v) { x.pt = v; }, [](const len& x) { return x.pt; }, [](len& x, int64_t v) { x.pt = v * 72; },
        [](const len& x) { return x.pt / 72; });
    const len v{144};
    for (bool frames : {false, true}) {
        const char* how = frames ? " (by frames)" : " (by calls)";
        EXPECT_EQ(written(v, vs.second, frames), "<v><in>2</in></v>") << how;
        len back{};
        EXPECT_EQ(read("<v><in>2</in></v>", vs.second, frames, back), "") << how;
        EXPECT_EQ(back, v) << how;
        EXPECT_EQ(written(v, vs.first, frames), "<v><pt>144</pt></v>") << how;
    }
}

// No readable entry: the scalar's own text (red on the base: an empty
// element, refused on reading), read back by its from_text
TEST(XmlViewForms, AScalarWithNoReadableEntryWritesItsOwnText) {
    using namespace xml_view_forms;
    auto vs = make_views<len>(
        "pt", "in", [](len& x, int64_t v) { x.pt = v; }, [](const len& x) { return x.pt; }, [](len& x, int64_t v) { x.pt = v * 72; },
        [](const len& x) { return x.pt / 72; });
    const len v{144};
    for (bool frames : {false, true}) {
        const char* how = frames ? " (by frames)" : " (by calls)";
        EXPECT_EQ(written(v, vs.none, frames), "<v>144</v>") << how;
        len back{};
        EXPECT_EQ(read("<v>144</v>", vs.none, frames, back), "") << how;
        EXPECT_EQ(back, v) << how;
        holder<len> b;
        b.v = v;
        const mapper<holder<len>> bv({{"v", &holder<len>::v, &holder<len>::v, vs.none}});
        EXPECT_EQ(written(b, bv, frames, "r"), "<r><v>144</v></r>") << how;
    }
}

// omit_empty takes an empty representation out of what is written, and the
// scalar is written as the first readable representation left; every
// readable one taken out, as its kind writes it, its own text (DESIGN 1515,
// the coordinator's decision for every format). "inches" is empty (0) for a
// length that is no whole number of inches, "pt" for a length of 0. Each
// written value read back. Red on the base: an empty element, refused by
// len's from_text on reading
TEST(XmlViewForms, AScalarSkipsARepresentationOmittedAsEmpty) {
    using namespace xml_view_forms;
    auto set_in = [](len& x, int64_t v) { x.pt = v * 72; };
    auto get_in = [](const len& x) { return x.pt % 72 == 0 ? x.pt / 72 : int64_t(0); };
    auto set_pt = [](len& x, int64_t v) { x.pt = v; };
    auto get_pt = [](const len& x) { return x.pt; };
    const mapper<len> both({{"inches", set_in, get_in, {.omit_empty = true}}, {"pt", set_pt, get_pt, {.omit_empty = true}}});
    const mapper<len> only_inches({{"inches", set_in, get_in, {.omit_empty = true}}, {"pt", set_pt}});
    struct Case {
        const char* what;
        const mapper<len>* m;
        len value;
        const char* text;
    };
    const Case cases[] = {
        {"the first omitted, the second written", &both, len{100}, "<v><pt>100</pt></v>"},
        {"none omitted: the first", &both, len{144}, "<v><inches>2</inches></v>"},
        {"every readable one omitted: the own text", &both, len{0}, "<v>0</v>"},
        {"the only readable one omitted: the own text", &only_inches, len{100}, "<v>100</v>"},
        {"the only readable one written", &only_inches, len{144}, "<v><inches>2</inches></v>"},
    };
    for (bool frames : {false, true}) {
        const char* how = frames ? " (by frames)" : " (by calls)";
        for (const Case& k : cases) {
            const std::string w = written(k.value, mapper_view<len>(*k.m), frames);
            EXPECT_EQ(w, k.text) << k.what << how;
            len back{-1};
            EXPECT_EQ(read(w, *k.m, frames, back), "") << k.what << how;
            EXPECT_EQ(back, k.value) << k.what << how;
            // as a record's field
            holder<len> b;
            b.v = k.value;
            const mapper<holder<len>> bv({{"v", &holder<len>::v, &holder<len>::v, *k.m}});
            const std::string f = written(b, mapper_view<holder<len>>(bv), frames, "r");
            EXPECT_EQ(f, "<r>" + std::string(k.text) + "</r>") << k.what << " as a field" << how;
            holder<len> bb{};
            bb.v = len{-1};
            EXPECT_EQ(read(f, bv, frames, bb), "") << k.what << " as a field" << how;
            EXPECT_EQ(bb.v, k.value) << k.what << " as a field" << how;
        }
    }
}

// A pair: its children read as a record's fields (red on the base: one
// representation expected)
TEST(XmlViewForms, APairUnderAViewIsReadAsARecordOfItsEntries) {
    using namespace xml_view_forms;
    using T = std::pair<int64_t, int64_t>;
    auto vs = make_views<T>(
        "x", "y", [](T& p, int64_t v) { p.first = v; }, [](const T& p) { return p.first; }, [](T& p, int64_t v) { p.second = v; },
        [](const T& p) { return p.second; });
    const std::string no_form = "error: /v: an array of this kind (a map, a tuple, a variant, json) has no form in XML";
    kind_case<T, false>("pair", T{3, 4}, T{3, 0}, vs, "<v><x>3</x><y>4</y></v>", "<v><x>3</x></v>", no_form,
                 "error: /r/v: an array of this kind (a map, a tuple, a variant, json) has no form in XML", T{3, 4},
                 "<v><x>3</x><z>9</z><y>4</y></v>", "<v><x>3</x><y>4</y><x>8</x></v>", "<v><y>4</y><x>3</x></v>");
}

TEST(XmlViewForms, ATupleUnderAViewIsReadAsARecordOfItsEntries) {
    using namespace xml_view_forms;
    using T = std::tuple<int64_t, int64_t>;
    auto vs = make_views<T>(
        "x", "y", [](T& p, int64_t v) { std::get<0>(p) = v; }, [](const T& p) { return std::get<0>(p); },
        [](T& p, int64_t v) { std::get<1>(p) = v; }, [](const T& p) { return std::get<1>(p); });
    const std::string no_form = "error: /v: an array of this kind (a map, a tuple, a variant, json) has no form in XML";
    kind_case<T, false>("tuple", T{5, 6}, T{5, 0}, vs, "<v><x>5</x><y>6</y></v>", "<v><x>5</x></v>", no_form,
                 "error: /r/v: an array of this kind (a map, a tuple, a variant, json) has no form in XML", T{5, 6},
                 "<v><x>5</x><z>9</z><y>6</y></v>", "<v><x>5</x><y>6</y><x>8</x></v>", "<v><y>6</y><x>5</x></v>");
}

TEST(XmlViewForms, AFixedArrayUnderAViewIsReadAsARecordOfItsEntries) {
    using namespace xml_view_forms;
    using T = std::array<int64_t, 2>;
    auto vs = make_views<T>(
        "x", "y", [](T& p, int64_t v) { p[0] = v; }, [](const T& p) { return p[0]; }, [](T& p, int64_t v) { p[1] = v; },
        [](const T& p) { return p[1]; });
    kind_case<T, true>("fixed array", T{7, 8}, T{7, 0}, vs, "<v><x>7</x><y>8</y></v>", "<v><x>7</x></v>",
                 "error: /v: a list has no element of its own in XML: it is a field's element repeated", "", T{7, 8},
                 "<v><x>7</x><z>9</z><y>8</y></v>", "<v><x>7</x><y>8</y><x>1</x></v>", "<v><y>8</y><x>7</x></v>");
}

TEST(XmlViewForms, AContainerUnderAViewIsReadAsARecordOfItsEntries) {
    using namespace xml_view_forms;
    using T = sgcl::vector<int64_t>;
    auto vs = make_views<T>(
        "x", "y",
        [](T& p, int64_t v) {
            p.resize(2);
            p[0] = v;
        },
        [](const T& p) { return p.empty() ? int64_t(0) : p[0]; },
        [](T& p, int64_t v) {
            p.resize(2);
            p[1] = v;
        },
        [](const T& p) { return p.size() < 2 ? int64_t(0) : p[1]; });
    T v;
    v.push_back(9);
    v.push_back(10);
    T first;
    first.push_back(9);
    first.push_back(0);
    kind_case<T, true>("vector", v, first, vs, "<v><x>9</x><y>10</y></v>", "<v><x>9</x></v>",
                 "error: /v: a list has no element of its own in XML: it is a field's element repeated", "", v,
                 "<v><x>9</x><z>1</z><y>10</y></v>", "<v><x>9</x><y>10</y><x>1</x></v>", "<v><y>10</y><x>9</x></v>");
}

// A value form keeps winning over the view's entries on reading: an element
// of text alone goes to its setter; the value form alone writes and reads
// its one value as before
TEST(XmlViewForms, AValueFormWinsOverTheEntries) {
    using namespace xml_view_forms;
    using T = std::pair<int64_t, int64_t>;
    auto set = [](T& p, int64_t v) { p = T{v, v}; };
    auto get = [](const T& p) { return p.first; };
    const mapper<T> alone(set, get);
    const mapper<T> with({{"x", [](T& p, int64_t v) { p.first = v; }, [](const T& p) { return p.first; }},
                          {"y", [](T& p, int64_t v) { p.second = v; }, [](const T& p) { return p.second; }}},
                         set, get);
    for (bool frames : {false, true}) {
        const char* how = frames ? " (by frames)" : " (by calls)";
        EXPECT_EQ(written(T{4, 4}, mapper_view<T>(alone), frames), "<v>4</v>") << how;
        T back{};
        EXPECT_EQ(read("<v>4</v>", alone, frames, back), "") << how;
        EXPECT_EQ(back, T(4, 4)) << how;
        T form{};
        EXPECT_EQ(read("<v>4</v>", with, frames, form), "") << how;
        EXPECT_EQ(form, T(4, 4)) << how;
        T entries{};
        EXPECT_EQ(read("<v><x>3</x><y>5</y></v>", with, frames, entries), "") << how;
        EXPECT_EQ(entries, T(3, 5)) << how;
    }
}
