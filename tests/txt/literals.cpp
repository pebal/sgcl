//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A literal, a C string and a char array given to txt. What only reads the
// text takes a string_view (DESIGN 672) and takes them as they are — an
// array of char up to its first NUL or its end, a char* or const char* up
// to its NUL. What keeps the text (a range, pieces, a pattern, a match)
// takes a slice, which always holds its owner (DESIGN 682, 825): a literal,
// a pointer and an array make none, and the caller copies them into a
// string first. Each answer is checked against the same call over a string;
// an array filled to the brim is read to its end and not past it.
#include <sgcl/txt/txt.h>
#include <tests/types.h>

TEST(TxtLiteral_Tests, RegexTakesALiteral) {
    auto bad = txt::regex::compile("(a+)+\\1");
    ASSERT_FALSE(bad.has_value());
    EXPECT_EQ(bad.error().offset(), txt::regex::compile(string("(a+)+\\1")).error().offset());

    auto re = txt::regex::compile("(\\d+)-(\\d+)");
    ASSERT_TRUE(re.has_value());
    EXPECT_EQ(re->pattern(), string("(\\d+)-(\\d+)"));

    EXPECT_TRUE(re->full_match("12-34"));               // no zero after the text
    EXPECT_FALSE(re->full_match("12-34x"));
    EXPECT_TRUE(re->contains("a 1-2 b"));
    EXPECT_FALSE(re->contains("a b"));

    auto m = re->find(string("x 12-34 y"));
    ASSERT_TRUE(m.has_value());
    EXPECT_EQ(m->begin_at(), 2u);
    EXPECT_EQ(m->end_at(), 7u);
    EXPECT_EQ((*m)[2], "34");
    auto later = re->find(string("1-2 3-4"), 1);
    ASSERT_TRUE(later.has_value());
    EXPECT_EQ(later->begin_at(), 4u);

    EXPECT_EQ(re->all(string("1-2 3-4 5-6")).count(), 3u);
    EXPECT_EQ(txt::regex_matches(*re, string("1-2 3-4")).count(), 2u);
    EXPECT_EQ(re->count("1-2 3-4"), 2u);
    EXPECT_EQ(re->replace("1-2 3-4", "$2-$1"), string("2-1 4-3"));
    EXPECT_EQ(re->replace_first("1-2 3-4", "$2-$1"), string("2-1 3-4"));

    auto comma = txt::regex::compile(",");
    ASSERT_TRUE(comma.has_value());
    auto pieces = comma->split(string("a,b,c"));
    ASSERT_EQ(pieces.size(), 3u);
    EXPECT_EQ(pieces[2], "c");                          // not "c" and its zero
    EXPECT_EQ(comma->split(string("a,b,c"), 2).size(), 2u);
}

TEST(TxtLiteral_Tests, ACStringIsCopiedIntoAStringToBeKept) {
    // what keeps pieces of the text takes a slice with its owner: a C
    // string is copied into a string first, and the buffer it came from may
    // change or go
    auto re = txt::regex::compile("b+");
    ASSERT_TRUE(re.has_value());
    char buffer[] = "abbc";
    const string kept(buffer);
    auto m = re->find(kept);
    auto pieces = re->split(kept);
    auto lines = txt::wrap(kept, 10);
    buffer[1] = 'x';
    ASSERT_TRUE(m.has_value());
    EXPECT_EQ(m->text(), "bb");
    ASSERT_EQ(pieces.size(), 2u);
    EXPECT_EQ(pieces[0], "a");
    ASSERT_EQ(lines.size(), 1u);
    EXPECT_EQ(lines[0], "abbc");
}

TEST(TxtLiteral_Tests, SearcherTakesALiteral) {
    txt::searcher needle(string("lo"));
    EXPECT_EQ(needle.find("hello, lo"), 3u);
    EXPECT_EQ(needle.find("hello, lo", 4), 7u);
    EXPECT_TRUE(needle.contains("hello"));
    EXPECT_FALSE(needle.contains("help"));
}

TEST(TxtLiteral_Tests, FoldedAndNormalizedTextTakeALiteral) {
    txt::folded_text folded(string("Straße, STRASSE"));
    EXPECT_EQ(folded.text(), "Straße, STRASSE");         // not the zero after it
    EXPECT_EQ(folded.count(string("strasse")), 2u);
    EXPECT_EQ(folded.find(string("STRASSE"), 1)->pos, 9u);

    txt::normalized_text normalized(string("café café"));
    EXPECT_EQ(normalized.count(string("café")), 2u);

    txt::fold_searcher pattern(string("strasse"));
    std::vector<size_t> at;
    for (auto m : txt::fold_matches("Straße, STRASSE", pattern)) {
        at.push_back(size_t(m.size()));
    }
    ASSERT_EQ(at.size(), 2u);
    EXPECT_EQ(at[0], 7u);                               // "Straße" is seven bytes
    EXPECT_EQ(at[1], 7u);
    EXPECT_EQ(txt::normalized_matches("café café", txt::normalized_searcher(string("café"))).count(), 2u);

    // a buffer that changes after: the text holds the copy made of it
    char buffer[] = "abc ABC";
    txt::folded_text copy{string(buffer)};
    buffer[0] = 'x';
    EXPECT_EQ(copy.count(string("abc")), 2u);
}

TEST(TxtLiteral_Tests, SegmentsTakeALiteral) {
    EXPECT_EQ(txt::graphemes(string("éa")).count(), 2u);
    EXPECT_EQ(txt::words(string("two words.")).count(), 2u);
    EXPECT_EQ(txt::word_breaks(string("two words")).count(), 3u);
    EXPECT_EQ(txt::sentences(string("One. Two.")).count(), 2u);
    EXPECT_EQ(txt::line_breaks(string("one two")).count(), 2u);

    auto lines = txt::wrap(string("one two three"), 7);
    ASSERT_EQ(lines.size(), 2u);
    EXPECT_EQ(lines[0], "one two");
    EXPECT_EQ(lines[1], "three");

    EXPECT_EQ(txt::grapheme_count("ab"), 2u);           // not three with the zero
    EXPECT_EQ(txt::grapheme_count("é"), 1u);
    EXPECT_EQ(txt::grapheme_start("aé", 2), 1u);
    EXPECT_EQ(txt::grapheme_next("aé", 1), 4u);
    EXPECT_EQ(txt::grapheme_prev("aé", 4), 1u);
    EXPECT_EQ(txt::grapheme_count(string_view()), 0u);  // a view of nothing, its data a null pointer
}

TEST(TxtLiteral_Tests, BidiRunsTakeALiteral) {
    auto runs = txt::bidi_runs(string("abc אב"));
    EXPECT_EQ(runs.count(), txt::bidi_runs(string("abc אב")).count());
    EXPECT_EQ(runs.paragraph(), txt::direction::left_to_right);
    EXPECT_EQ(txt::bidi_runs(string("אב"), txt::direction::automatic).paragraph(), txt::direction::right_to_left);
}

TEST(TxtLiteral_Tests, CollatedTextTakesALiteral) {
    txt::collator search{txt::collator::options{.strength = txt::strength::primary}};
    txt::collated_text weighed(search, "Résumé, resume");
    EXPECT_EQ(weighed.text().size(), string("Résumé, resume").size());
    EXPECT_EQ(weighed.count(string("RESUME")), 2u);

    auto pattern = weighed.searcher(string("resume"));
    EXPECT_EQ(txt::collated_matches(search, "Résumé, resume", pattern).count(), 2u);
}

namespace {
    // Whether grapheme_count takes an argument of type A. It reads a
    // string_view (DESIGN 672), whose constructors are std's: a pointer and
    // an array are read to their NUL, and nullptr is refused only where std
    // deletes that constructor (C++23), so no assertion is made of it here
    template<class A>
    concept TakesText = requires(A a) { txt::grapheme_count(a); };

    static_assert(TakesText<const char*> && TakesText<char*> && TakesText<const char (&)[3]> && TakesText<char (&)[3]>);
    static_assert(TakesText<string_view> && TakesText<const string&> && TakesText<const string_slice&> && TakesText<const std::string&>);

    // Whether what keeps the text takes an argument of type A: the pair of
    // DESIGN 978, a slice with its owner or a string taken whole as a slice
    // of itself; a literal, a pointer, an array or a std::string comes as a
    // string made once at the call, which the result keeps (a slice is
    // still never made without an owner, DESIGN 682); a view is copied only
    // where the call spells it, string(v) (DESIGN 985)
    template<class A>
    concept KeepsText = requires(A a, const txt::regex& re) { txt::graphemes(a); re.find(a); txt::wrap(a, 1); };

    static_assert(KeepsText<const string&> && KeepsText<const string_slice&>);
    static_assert(KeepsText<const char*> && KeepsText<char*> && KeepsText<const char (&)[3]> && KeepsText<char (&)[3]>);
    static_assert(!KeepsText<string_view> && KeepsText<const std::string&>);
    static_assert(requires(string_view v, const txt::regex& re) { txt::graphemes(string(v)); re.find(string(v)); txt::wrap(string(v), 1); });
    static_assert(!std::is_constructible_v<string_slice, const char*> && !std::is_constructible_v<string_slice, string_view>);

    // An array filled to the brim, with no NUL of its own, and characters
    // right after it: whoever reads past its end reads them too
    struct Brim {
        char text[4];
        char after[4];
    };
}

TEST(TxtLiteral_Tests, AnArrayIsReadToItsEndAndNoFurther) {
    Brim b = {{'a', 'b', 'c', 'd'}, {'x', 'y', 'z', '\0'}};

    // what keeps the text (a range, pieces, a pattern, a match) takes a
    // slice, which the array does not make: the array is copied into a
    // string, whose array constructor stops at the array's end
    const string kept(b.text);
    EXPECT_EQ(kept, "abcd");                            // not "abcdxyz"
    EXPECT_EQ(txt::graphemes(kept).count(), 4u);        // not 7, with "xyz"
    EXPECT_EQ(txt::line_breaks(kept).text(), "abcd");
    auto lines = txt::wrap(kept, 10);
    ASSERT_EQ(lines.size(), 1u);
    EXPECT_EQ(lines[0], "abcd");
    EXPECT_EQ(txt::bidi_runs(kept).text(), "abcd");
    EXPECT_EQ(txt::folded_text(kept).text(), "abcd");

    auto re = txt::regex::compile(b.text);
    ASSERT_TRUE(re.has_value());
    EXPECT_EQ(re->pattern(), string("abcd"));
    EXPECT_EQ(re->all(kept).text(), "abcd");
    EXPECT_EQ(re->find(kept)->subject(), "abcd");

    // what only reads it takes a string_view (DESIGN 672), whose
    // constructor reads a char array to its NUL, as std's does: an array
    // with none is given as a view of its size
    const string_view whole(b.text, sizeof b.text);
    EXPECT_EQ(txt::grapheme_count(whole), 4u);
    EXPECT_EQ(txt::grapheme_start(whole, 9), 4u);
    EXPECT_TRUE(re->full_match(whole));
    EXPECT_EQ(re->count(whole), 1u);
    EXPECT_EQ(re->replace(whole, b.after), string("xyz"));
    EXPECT_EQ(txt::searcher(string("d")).find(whole), 3u);
    EXPECT_FALSE(txt::searcher(string("x")).contains(whole));

    // an array with a NUL inside stops at it, as a literal does
    char early[8] = {'a', 'b', '\0', 'c', 'd', 'e', 'f', 'g'};
    EXPECT_EQ(txt::grapheme_count(early), 2u);
    EXPECT_EQ(txt::graphemes(string(early)).count(), 2u);
}

TEST(TxtLiteral_Tests, APointerIsReadToItsNul) {
    Brim b = {{'a', 'b', 'c', 'd'}, {'x', 'y', 'z', '\0'}};
    const char* p = b.after;
    char* q = b.after;
    EXPECT_EQ(txt::grapheme_count(p), 3u);
    EXPECT_EQ(txt::grapheme_count(q), 3u);

    auto re = txt::regex::compile("y");
    ASSERT_TRUE(re.has_value());
    EXPECT_EQ(re->replace(p, q), string("xxyzz"));      // two pointers
    EXPECT_EQ(re->replace(p, "Y"), string("xYz"));     // a pointer and a literal: through two text slices (DESIGN 642)
    EXPECT_EQ(re->replace_first("yy", q), string("xyzy"));
    EXPECT_EQ(re->find(string(q))->begin_at(), 1u);
    EXPECT_EQ(txt::folded_text(string(p)).text(), "xyz");
}

TEST(TxtLiteral_Tests, ReplaceTakesTwoArrays) {
    auto re = txt::regex::compile("b+");
    ASSERT_TRUE(re.has_value());
    EXPECT_EQ(re->replace("abba cb", "-"), string("a-a c-"));     // two literals of two sizes
    EXPECT_EQ(re->replace_first("abba cb", "<$0>"), string("a<bb>a cb"));

    // arrays with a NUL inside, the text and the replacement both: each
    // read to its NUL, as a string_view of an array is (DESIGN 672)
    char text[8] = {'a', 'b', 'b', 'c', '\0', 'b', 'b', 'b'};
    char with[6] = {'1', '2', '\0', '3', '4', '5'};
    EXPECT_EQ(re->replace(text, with), string("a12c"));
    EXPECT_EQ(re->replace_first(text, with), string("a12c"));
}

TEST(TxtLiteral_Tests, GroupValueAndColumnsReadAnArrayToItsEnd) {
    auto re = txt::regex::compile("(?<abcd>b)");
    ASSERT_TRUE(re.has_value());
    auto m = re->find(string("abc"));
    ASSERT_TRUE(m.has_value());
    Brim name = {{'a', 'b', 'c', 'd'}, {'x', 'y', 'z', '\0'}};
    // the name only read, a string_view: an array without a NUL as a view of its size
    ASSERT_TRUE(m->group(string_view(name.text, sizeof name.text)).has_value());
    EXPECT_EQ(*m->group(string_view(name.text, sizeof name.text)), "b");
    EXPECT_TRUE(m->group("abcd").has_value());
    const char* p = "abcd";
    EXPECT_TRUE(m->group(p).has_value());

    txt::value v(name.text);
    ASSERT_NE(v.text(), nullptr);
    EXPECT_EQ(*v.text(), string("abcd"));
    EXPECT_EQ(*txt::value("ab").text(), string("ab"));
    EXPECT_EQ(*txt::value(p).text(), string("abcd"));

    EXPECT_EQ(txt::columns(name.text), 4u);
    EXPECT_EQ(txt::columns("ab"), 2u);
    EXPECT_EQ(txt::columns(p), 4u);
    static_assert(txt::columns("abc") == 3);                // still constexpr
}

TEST(TxtLiteral_Tests, AMixedReplaceTakesEveryKind) {
    // an array beside a pointer, a view beside a std::string: each its own
    // conversion to a string_view, nothing ambiguous (DESIGN 672)
    auto re = txt::regex::compile("b+");
    ASSERT_TRUE(re.has_value());
    char b[8] = {'a', 'b', 'b', 'c', '\0', 'x', 'y', 'z'};
    const char* with = "-";
    EXPECT_EQ(re->replace(b, with), string("a-c"));             // to the array's NUL
    EXPECT_EQ(re->replace_first(b, with), string("a-c"));
    const char* text = "abbc";
    Brim to = {{'1', '2', '3', '4'}, {'5', '6', '7', '\0'}};
    EXPECT_EQ(re->replace(text, string_view(to.text, sizeof to.text)), string("a1234c"));
    EXPECT_EQ(re->replace(string_view("abbc"), std::string("+")), string("a+c"));
}
