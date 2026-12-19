//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The text forms of txt after the string_view migration (DESIGN 962, 964).
// A function that only reads a text, its answer pointing into nothing of
// it, takes a string_view: a literal, a pointer, an array, a std::string, a
// std::string_view, a string, a text slice and a class of the program that
// gives a view of its characters pass as they are; a text built per call
// (a class with as_string() alone, a document node) does not, and the call
// writes .as_string(). A literal constructor taking a string_view refuses
// nullptr and the literal 0, which C++20's string_view would take and read
// as undefined. What keeps the text stays const string&, where the built
// text passes (a string made of it at the call). The rewritten paths that
// read a view where a string was built for the call are held equal to the
// forms they replace.
#include <sgcl/txt/txt.h>
#include <sgcl/core/mixin/text.h>
#include <tests/types.h>

#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace {
    // A text built on each call: as_string() alone (a document node is one)
    struct Built : mixin::text<Built> {
        using families = sgcl::families<family::text>;
        string as_string() const {
            return string("Ab");
        }
    };

    // A text that gives a view of characters of its own
    struct Viewed : mixin::text<Viewed> {
        using families = sgcl::families<family::text>;
        std::string chars = "Ab";
        string_view as_string_view() const noexcept {
            return chars;
        }
    };

    // ---- the literal constructors: nullptr and 0 refused, text taken ----
    template<class T> concept FromNull = requires { T(nullptr); };
    template<class T> concept FromZero = requires { T(0); };
    template<class T, class A> concept From = requires(const A& a) { T(a); };

    template<class T>
    constexpr bool literal_guarded() {
        return !FromNull<T> && !FromZero<T> && From<T, char[3]> && From<T, const char*> && From<T, string>
            && From<T, string_slice> && From<T, std::string> && From<T, std::string_view> && From<T, Viewed>
            && !From<T, Built> && !std::is_convertible_v<const char*, T> && !std::is_convertible_v<string, T>;
    }

    static_assert(literal_guarded<txt::currency>());
    static_assert(literal_guarded<txt::locale>());
    static_assert(literal_guarded<txt::region>());
    static_assert(literal_guarded<txt::script_code>());
    static_assert(literal_guarded<txt::collator>());
    // the collator's forms with a second argument, too
    template<class T, class A, class B> concept From2 = requires(const B& b) { T(A(), b); };
    template<class T, class B> concept From2Zero = requires(const B& b) { T(0, b); };
    template<class T, class B> concept From2Text = requires(const B& b) { T("pl", b); };
    static_assert(!From2<txt::collator, std::nullptr_t, txt::strength> && !From2Zero<txt::collator, txt::strength>);
    static_assert(!From2<txt::collator, std::nullptr_t, txt::collator::options> && !From2Zero<txt::collator, txt::collator::options>);
    static_assert(From2Text<txt::collator, txt::strength> && From2Text<txt::collator, txt::collator::options>);
    // the built text through its string, spelled at the call
    static_assert(From<txt::locale, string> && !From<txt::locale, Built>);

    // ---- the read-only functions: one form, a view ----
    template<class A> concept Reads = requires(const A& a, const txt::collator& c, const txt::catalog& cat,
                                               const txt::html_document& doc, const txt::value& v,
                                               const txt::stencil_functions& fns, const txt::stencil_set& set,
                                               const txt::collated_text& ct, const txt::folded_text& ft,
                                               const txt::number_format& nf, span<byte> room) {
        txt::paragraph_direction(a);
        txt::levels(a);
        txt::visual_order(a);
        txt::to_title(a);
        txt::equal_fold_full(a, a);
        txt::catalog::parse_po(a);
        cat.contains(a);
        cat.contains(a, a);
        cat.header(a);
        cat.translate(string(), a);
        c.compare(a, a);
        c.equal(a, a);
        c.key(a);
        c.key_to(room, a);
        c(a, a);
        c.find(a, a);
        c.contains(a, a);
        c.starts_with(a, a);
        c.ends_with(a, a);
        ct.find(a);
        ct.contains(a);
        ct.starts_with(a);
        ct.ends_with(a);
        ct.count(a);
        ft.find(a);
        ft.contains(a);
        ft.count(a);
        txt::css_tokens(a);
        txt::css_stylesheet::parse(a);
        txt::minify_css(a);
        txt::inline_css(a, a);
        txt::currency::parse(a);
        txt::diff_lines(a, a);
        txt::diff_words(a, a);
        txt::diff_chars(a, a);
        txt::unified_diff(a, a);
        txt::apply_patch(a, a);
        txt::merge3(a, a, a);
        txt::levenshtein(a, a);
        txt::osa_distance(a, a);
        txt::damerau_levenshtein(a, a);
        txt::lcs_length(a, a);
        txt::jaro(a, a);
        txt::jaro_winkler(a, a);
        txt::encoding_from_name(a);
        txt::decode(span<const byte>(), a);
        txt::encode(a, txt::encoding::utf8);
        txt::encode(a, a);
        txt::to_utf16(a);
        txt::to_utf32(a);
        txt::fuzzy_score(a, a);
        txt::fuzzy_find(a, a);
        doc.root().attribute(a);
        doc.root().elements(a);
        doc.root().element_by_id(a);
        doc.root().select(a);
        doc.root().select_first(a);
        doc.root().matches(a);
        doc.select(a);
        doc.select_first(a);
        txt::html_document::parse(a);
        txt::html_document::parse_fragment(a, a);
        txt::sanitize_html(a);
        txt::html_to_text(a);
        txt::is_identifier(a);
        txt::is_identifier(a, txt::program_syntax);
        txt::is_nfkc_casefolded(a);
        txt::is_allowed_identifier(a);
        txt::is_confusable(a, a);
        txt::is_single_script(a);
        txt::restriction_level_of(a);
        txt::is_highly_restrictive(a);
        txt::is_moderately_restrictive(a);
        txt::punycode::encode(a);
        txt::punycode::decode(a);
        txt::region::parse(a);
        txt::script_code::parse(a);
        txt::best_match(a, span<const txt::locale>());
        txt::markdown_document::parse(a);
        txt::markdown_to_html(a);
        txt::is_normalized(a, txt::nfc);
        txt::equal_normalized(a, a);
        txt::compare_normalized(a, a);
        txt::hash_normalized(a);
        nf.format(a);
        txt::parse_number(a);
        txt::parse_decimal(a);
        txt::parse_percent(a);
        txt::parse_currency(a);
        txt::plural_of(a, txt::locale());
        v.find(a);
        fns.find(a);
        set.contains(a);
        set.render(a, v);
        txt::align_tabs(a);
    };

    static_assert(Reads<char[3]>);
    static_assert(Reads<const char*>);
    static_assert(Reads<std::string>);
    static_assert(Reads<std::string_view>);
    static_assert(Reads<string>);
    static_assert(Reads<string_slice>);
    static_assert(Reads<Viewed>);
    // a text built per call has no view: refused, its .as_string() passes
    static_assert(!Reads<Built>);
    template<class A> concept DistanceOf = requires(const A& a) { txt::levenshtein(a, a); };
    template<class A> concept DistanceOfItsString = requires(const A& a) { txt::levenshtein(a.as_string(), a.as_string()); };
    static_assert(!DistanceOf<Built> && DistanceOfItsString<Built>);
    // what is not text at all is refused
    static_assert(!Reads<int>);
    static_assert(!Reads<span<const byte>>);
    // a function that keeps the text still takes the built text, as a string
    // made at the call (const string&: DESIGN 962 Q1)
    template<class A> concept Kept = requires(const A& a) { txt::regex::compile(a); txt::stencil::parse(a); txt::searcher(a); };
    static_assert(Kept<Built> && Kept<char[3]> && Kept<string>);

    // the formatter of a string and of a text slice read a view, as the one
    // of every other text does: one form of the value
    static_assert(std::is_invocable_v<decltype(&txt::formatter<string>::write), txt::format_sink&, string_view,
                                      const txt::format_spec&>);
    static_assert(std::is_invocable_v<decltype(&txt::formatter<string_slice>::write), txt::format_sink&,
                                      string_view, const txt::format_spec&>);
}

TEST(TxtViewForms_Tests, EveryKindOfTextGivesTheStringsAnswer) {
    const string s("Hello, Wörld");
    const std::string std_s = "Hello, Wörld";
    const char array[] = "Hello, Wörld";
    const char* pointer = array;
    const string_slice piece = string("xxHello, Wörldyy").substr(2, s.size());
    // by hand from the definition: one code point, ö for o, substituted;
    // by bytes C3 B6 against 6F, a substitution and a deletion
    EXPECT_EQ(txt::levenshtein(s, "Hello, World"), 1u);
    EXPECT_EQ(txt::levenshtein(s, "Hello, World", {.bytes = true}), 2u);
    EXPECT_EQ(txt::levenshtein(std_s, "Hello, World"), 1u);
    EXPECT_EQ(txt::levenshtein(array, "Hello, World"), 1u);
    EXPECT_EQ(txt::levenshtein(pointer, "Hello, World"), 1u);
    EXPECT_EQ(txt::levenshtein(piece, "Hello, World"), 1u);
    EXPECT_EQ(txt::levenshtein(std::string_view(std_s), "Hello, World"), 1u);
    EXPECT_EQ(txt::to_utf32(piece), txt::to_utf32(s));
    // a document-like text through its string, spelled at the call
    Built b;
    EXPECT_EQ(txt::levenshtein(b.as_string(), "Ab"), 0u);
    // a char array without a NUL (RULES 4 "Text in", DESIGN 980, 988): a
    // string made from it, the one-text form of string's constructor, reads
    // it to its end and not past it; a string_view parameter reads an array
    // as std does, to its NUL, so such an array reaches levenshtein as that
    // string or as a view with its length, never bare (read past its end:
    // the address sanitizer's stack-buffer-overflow in strlen)
    const char brim[3] = {'a', 'b', 'c'};
    const string whole(brim);
    EXPECT_EQ(whole.size(), 3u);
    EXPECT_EQ(txt::levenshtein(whole, "abc"), 0u);
    EXPECT_EQ(txt::levenshtein(string_view(brim, sizeof brim), "abc"), 0u);
    const char early[6] = {'a', 'b', 'c', '\0', 'x', 'y'};
    EXPECT_EQ(txt::levenshtein(early, "abc"), 0u);   // the bare array to its NUL
    EXPECT_EQ(string(early).size(), 3u);
}

TEST(TxtViewForms_Tests, LiteralConstructorsReadTheView) {
    EXPECT_EQ(txt::currency("pln"), txt::currency::parse("PLN").value());
    EXPECT_EQ(txt::currency(std::string("eur")), txt::currency::parse(string("EUR")).value());
    EXPECT_EQ(txt::locale(std::string_view("pl-PL")), txt::locale(string("pl-PL")));
    EXPECT_EQ(txt::region("419"), txt::region::parse(string("419")).value());
    EXPECT_EQ(txt::script_code("latn"), txt::script_code::parse(string("Latn")).value());
    EXPECT_EQ(txt::collator("sv"), txt::collator(string("sv")));
    EXPECT_EQ(txt::collator("zh-u-co-stroke").type(), txt::collator(string("zh-u-co-stroke")).type());
    EXPECT_THROW(txt::currency("PLNX"), bad_expected_access<txt::code_error>);
}

TEST(TxtViewForms_Tests, CatalogLooksUpByAViewAsByTheString) {
    auto cat = txt::catalog::parse_po(std::string_view("msgid \"open\"\nmsgstr \"otwórz\"\n\n"
                                                       "msgctxt \"menu\"\nmsgid \"file\"\nmsgstr \"plik\"\n"));
    ASSERT_TRUE(cat.has_value());
    const string open("open");
    EXPECT_TRUE(cat->contains("open"));
    EXPECT_TRUE(cat->contains(open));
    EXPECT_TRUE(cat->contains(std::string("open")));
    EXPECT_FALSE(cat->contains("file"));
    EXPECT_TRUE(cat->contains("file", "menu"));
    EXPECT_TRUE(cat->contains(string("file"), std::string_view("menu")));
    EXPECT_EQ(cat->translate(string("file"), "menu"), string("plik"));
    EXPECT_EQ(cat->translate(open), string("otwórz"));
    // an id without a translation comes back as the object it went in as
    const string missing("nothing here");
    EXPECT_EQ(cat->translate(missing).object(), missing.object());
}

// equal_fold_full reads both texts where they lie: its answer is the one
// fold_case(a) == fold_case(b) gives, which it was written as before
TEST(TxtViewForms_Tests, EqualFoldFullIsTheFoldsEquality) {
    const char* texts[] = {"", "a", "A", "straße", "STRASSE", "Strasse", "ß", "SS", "ss", "ǅ", "ǆ", "Ǆ", "ﬁle", "FILE",
                           "İ", "i̇", "Σ", "σ", "ς", "K", "K", "k", "abc", "ABC", "abd", "\xFF", "\xEF\xBF\xBD", "a\xC3",
                           "a\xC3\x28", "ΌΣΟΣ", "όσος", "ﬃ", "FFI", "ẞ", "Ａ", "ａ"};
    size_t equal = 0;
    for (const char* a : texts) {
        for (const char* b : texts) {
            const bool expected = txt::fold_case(string(a)) == txt::fold_case(string(b));
            EXPECT_EQ(txt::equal_fold_full(a, b), expected) << a << " / " << b;
            equal += expected;
        }
    }
    EXPECT_GT(equal, std::size(texts));   // pairs beyond the diagonal fold alike
}

// is_confusable and is_nfkc_casefolded read their texts where they lie,
// with the answers of skeleton and nfkc_casefold
TEST(TxtViewForms_Tests, IdentifierChecksAreTheMappingsAnswers) {
    const char* texts[] = {"", "paypal", "раypal", "pаypaI", "rn", "m", "ＦＵＬＬ", "full", "ﬁle", "file", "é", "e\xCC\x81",
                           "straße", "Ǆ", "\xFF", "Σίσυφος", "ⅷ", "viii"};
    for (const char* a : texts) {
        EXPECT_EQ(txt::is_nfkc_casefolded(a), txt::nfkc_casefold(string(a)) == string(a)) << a;
        for (const char* b : texts) {
            EXPECT_EQ(txt::is_confusable(a, b), string(a) == string(b) || txt::skeleton(string(a)) == txt::skeleton(string(b)))
                << a << " / " << b;
        }
    }
    // skeleton still gives back the object it was given when it changes nothing
    const string plain("abc");
    EXPECT_EQ(txt::skeleton(plain).object(), plain.object());
}

// The collator's one-shot questions weigh both texts into lent memory and
// keep neither: their answers are those of a collated_text made of the text
// and asked about the pattern, which is how they were written before
namespace {
    // a match as a pair, nothing as (npos, npos): collator::match has no ==
    std::pair<size_t, size_t> at(const optional<txt::collator::match>& m) {
        return m ? std::pair<size_t, size_t>(m->at, m->size) : std::pair<size_t, size_t>(npos, npos);
    }
}

TEST(TxtViewForms_Tests, CollatorOneShotIsTheCollatedText) {
    const txt::collator by[] = {txt::collator(), txt::collator("de", txt::strength::primary),
                                txt::collator("pl", txt::collator::options{.punctuation = txt::punctuation::shifted})};
    const char* texts[] = {"", "résumé", "resume", "re-sume", "-resume", "a résumé.", "Æble", "chata", "\xFF", "e\xCC\x81"};
    const char* patterns[] = {"", "resume", "e", "é", "\xCC\x81", "-", "ae", "ch", "\xFF", "résumé."};
    for (const auto& c : by) {
        for (const char* t : texts) {
            const txt::collated_text prepared(c, string(t));
            for (const char* p : patterns) {
                for (size_t from : {size_t(0), size_t(1), std::string_view(t).size(), std::string_view(t).size() + 1}) {
                    EXPECT_EQ(at(c.find(t, p, from)), at(prepared.find(prepared.searcher(string(p)), from))) << t << " / " << p;
                    EXPECT_EQ(at(prepared.find(p, from)), at(prepared.find(prepared.searcher(string(p)), from))) << t << " / " << p;
                }
                EXPECT_EQ(c.contains(t, p), prepared.contains(prepared.searcher(string(p)))) << t << " / " << p;
                EXPECT_EQ(c.starts_with(t, p), prepared.starts_with(prepared.searcher(string(p)))) << t << " / " << p;
                EXPECT_EQ(c.ends_with(t, p), prepared.ends_with(prepared.searcher(string(p)))) << t << " / " << p;
                EXPECT_EQ(prepared.starts_with(p), prepared.starts_with(prepared.searcher(string(p)))) << t << " / " << p;
                EXPECT_EQ(prepared.ends_with(p), prepared.ends_with(prepared.searcher(string(p)))) << t << " / " << p;
                EXPECT_EQ(prepared.count(p), prepared.count(prepared.searcher(string(p)))) << t << " / " << p;
                EXPECT_EQ(prepared.contains(p), prepared.contains(prepared.searcher(string(p)))) << t << " / " << p;
            }
        }
    }
    EXPECT_TRUE(txt::collator("de", txt::strength::primary).contains("Ein Résumé", "resume"));
}

// A folded or normalized text asked about a text maps the pattern into lent
// memory: the answer of its own searcher
TEST(TxtViewForms_Tests, PreparedTextOfAViewIsItsSearcher) {
    const char* texts[] = {"", "STRASSE straße", "Straße", "ǅungla", "e\xCC\x81t\xC3\xA9", "\xFF"};
    const char* patterns[] = {"", "ss", "ß", "STRASSE", "é", "e", "ǆ", "\xFF"};
    for (const char* t : texts) {
        const txt::folded_text folded(string(t).as_slice());
        const txt::normalized_text normalized(string(t).as_slice());
        for (const char* p : patterns) {
            for (size_t from : {size_t(0), size_t(2), std::string_view(t).size() + 1}) {
                EXPECT_EQ(folded.find(p, from), folded.find(txt::fold_searcher(string(p)), from)) << t << " / " << p;
                EXPECT_EQ(normalized.find(p, from), normalized.find(txt::normalized_searcher(string(p)), from));
            }
            EXPECT_EQ(folded.count(p), folded.count(txt::fold_searcher(string(p)))) << t << " / " << p;
            EXPECT_EQ(folded.contains(p), folded.contains(txt::fold_searcher(string(p)))) << t << " / " << p;
            EXPECT_EQ(normalized.count(p), normalized.count(txt::normalized_searcher(string(p))));
        }
    }
}

// A selector a select reads for the call is compiled and dropped, keeping
// no text: the answer of a css_selector of the same text, and the same
// exception for a malformed one
TEST(TxtViewForms_Tests, SelectByAViewIsTheSelectorsAnswer) {
    auto doc = txt::html_document::parse("<div id=a><p class=x>1</p><p>2</p><span class=x>3</span></div>");
    for (const char* sel : {"p", ".x", "div > p:first-child", "#a span", "p, span", "*"}) {
        const txt::css_selector by{string(sel)};
        EXPECT_EQ(doc.select(sel), by.select(doc)) << sel;
        EXPECT_EQ(doc.root().select_first(sel), by.select_first(doc.root())) << sel;
        for (const auto& e : doc.root().elements()) {
            EXPECT_EQ(e.matches(sel), by.matches(e)) << sel;
        }
    }
    try {
        (void)doc.select("p[");
        ADD_FAILURE() << "a malformed selector selected";
    } catch (const bad_expected_access<txt::selector_error>& e) {
        EXPECT_EQ(string(e.error().message()), string(txt::css_selector::parse(string("p[")).error().message()));
    }
    // css_selector::parse keeps the caller's string itself, no copy of it
    const string kept("p.x");
    auto parsed = txt::css_selector::parse(kept);
    ASSERT_TRUE(parsed.has_value());
    EXPECT_EQ(parsed->text().object(), kept.object());
}

TEST(TxtViewForms_Tests, FuzzyOneShotIsThePatterns) {
    for (const char* p : {"", "fb", "FB", "fóo", "xyz"}) {
        for (const char* t : {"", "foo_bar", "FooBar", "foo", "fóobar"}) {
            const txt::fuzzy_pattern prepared{string(p)};
            EXPECT_EQ(txt::fuzzy_score(p, t), prepared.score(t)) << p << " / " << t;
            auto a = txt::fuzzy_find(p, t);
            auto b = prepared.match(t);
            ASSERT_EQ(a.has_value(), b.has_value());
            if (a) {
                EXPECT_EQ(a->score, b->score);
                EXPECT_EQ(a->positions, b->positions);
            }
        }
    }
    // the pattern a fuzzy_pattern keeps is the caller's string itself
    const string kept("fb");
    EXPECT_EQ(txt::fuzzy_pattern(kept).pattern().object(), kept.object());
}

TEST(TxtViewForms_Tests, ValueFindByAView) {
    txt::object o{{"title", "Sets"}, {"n", 3}};
    const txt::value v = o;
    const std::string key = "title";
    ASSERT_NE(v.find("title"), nullptr);
    EXPECT_EQ(v.find(key), v.find(string("title")));
    EXPECT_EQ(v.find(std::string_view("n")), v.find(string("n")));
    EXPECT_EQ(v.find("missing"), nullptr);
    EXPECT_EQ(txt::value().find("title"), nullptr);
}

// ---- the pair for a piece of the text (DESIGN 978): f(const string&) beside f(const string_slice&) ----
namespace {
    // A text of the family with a slice of its own: it converts to the
    // string and to the slice alike, so a call of the pair is ambiguous and
    // spells x.as_slice()
    struct Sliced : mixin::text<Sliced> {
        using families = sgcl::families<family::text>;
        string held = string("Ab");
        string_slice as_slice() const noexcept {
            return held.as_slice();
        }
    };

    template<class A> concept Finds = requires(const A& a, const txt::regex& re) { re.find(a); };
    template<class A> concept FindsAll = requires(const A& a, const txt::regex& re) { re.all(a); };
    template<class A> concept Splits = requires(const A& a, const txt::regex& re) { re.split(a); };
    template<class A> concept Matches = requires(const A& a, const txt::regex& re) { txt::regex_matches(re, a); };
    template<class A> concept Wraps = requires(const A& a) { txt::wrap(a, 10); };
    template<class A> concept Runs = requires(const A& a) { txt::bidi_runs(a); };
    template<class A> concept LineBreaks = requires(const A& a) { txt::line_breaks(a); };
    template<class A> concept Graphemes = requires(const A& a) { txt::graphemes(a); };
    template<class A> concept WordBreaks = requires(const A& a) { txt::word_breaks(a); };
    template<class A> concept Words = requires(const A& a) { txt::words(a); };
    template<class A> concept Sentences = requires(const A& a) { txt::sentences(a); };
    template<class A> concept Pieces = Finds<A> && FindsAll<A> && Splits<A> && Matches<A> && Wraps<A> && Runs<A> &&
                                       LineBreaks<A> && Graphemes<A> && WordBreaks<A> && Words<A> && Sentences<A>;
    template<class A> concept PiecesOfItsSlice = requires(const A& a, const txt::regex& re) {
        re.find(a.as_slice()); re.all(a.as_slice()); re.split(a.as_slice()); txt::regex_matches(re, a.as_slice());
        txt::wrap(a.as_slice(), 10); txt::bidi_runs(a.as_slice()); txt::line_breaks(a.as_slice());
        txt::graphemes(a.as_slice()); txt::word_breaks(a.as_slice()); txt::words(a.as_slice());
        txt::sentences(a.as_slice());
    };

    // a string, a piece of one, a literal, a pointer up to its NUL and a
    // std::string: each takes one form of the pair
    static_assert(Pieces<string> && Pieces<string_slice> && Pieces<char[4]> && Pieces<const char*>);
    static_assert(Pieces<std::string>);
    // a string_view neither: its copy is spelled at the call, string(v)
    // (DESIGN 985), which takes the string form
    static_assert(!Finds<std::string_view> && !FindsAll<std::string_view> && !Splits<std::string_view>);
    static_assert(!Matches<std::string_view> && !Wraps<std::string_view> && !Runs<std::string_view>);
    static_assert(!LineBreaks<std::string_view> && !Graphemes<std::string_view> && !WordBreaks<std::string_view>);
    static_assert(!Words<std::string_view> && !Sentences<std::string_view>);
    static_assert(requires(std::string_view v, const txt::regex& re) {
        re.find(string(v)); re.all(string(v)); re.split(string(v)); txt::regex_matches(re, string(v));
        txt::wrap(string(v), 10); txt::bidi_runs(string(v)); txt::line_breaks(string(v));
        txt::graphemes(string(v)); txt::word_breaks(string(v)); txt::words(string(v)); txt::sentences(string(v));
    });
    // a text of the family with its own slice: ambiguous in every one,
    // its slice spelled at the call
    static_assert(!Finds<Sliced> && !FindsAll<Sliced> && !Splits<Sliced> && !Matches<Sliced> && !Wraps<Sliced>);
    static_assert(!Runs<Sliced> && !LineBreaks<Sliced> && !Graphemes<Sliced> && !WordBreaks<Sliced>);
    static_assert(!Words<Sliced> && !Sentences<Sliced>);
    static_assert(PiecesOfItsSlice<Sliced>);
    // nothing that is not text
    static_assert(!Finds<int> && !Wraps<int> && !Graphemes<span<const byte>>);

    template<class R>
    size_t count_of(const R& r) {
        size_t n = 0;
        for (auto piece : r) {
            (void)piece;
            ++n;
        }
        return n;
    }
}

TEST(TxtViewForms_Tests, ThePairOfAPieceTakesTheWholeStringAsItself) {
    const string s("aabbbcc");
    const txt::regex re("b+");
    // the string form is the slice form over the whole string: the same
    // object, so the match lies in the string's own characters
    auto m = re.find(s);
    ASSERT_TRUE(m.has_value());
    auto ms = re.find(s.as_slice());
    ASSERT_TRUE(ms.has_value());
    EXPECT_EQ(m->begin_at(), ms->begin_at());
    EXPECT_EQ(m->end_at(), ms->end_at());
    EXPECT_EQ(m->subject().data(), s.data());
    EXPECT_EQ(m->subject().owner(), s.as_slice().owner());
    // by hand: "b+" first matches the three b at offset 2
    EXPECT_EQ(m->begin_at(), 2u);
    EXPECT_EQ(m->text().as_string_view(), "bbb");
    const string csv("a,b,c");
    auto parts = txt::regex(",").split(csv);
    ASSERT_EQ(parts.size(), 3u);
    EXPECT_EQ(parts[0].data(), csv.data());
    EXPECT_EQ(parts[2].as_string_view(), "c");
    const auto lines = txt::wrap(string("aa bb cc"), 5);
    EXPECT_EQ(lines.size(), txt::wrap(string("aa bb cc").as_slice(), 5).size());
}

TEST(TxtViewForms_Tests, ThePiecesOfATextMadeAtTheCallOutliveIt) {
    // every argument a temporary std::string, dropped at the end of its
    // statement: the string made at the call is what the result holds
    const txt::regex re("b+");
    auto m = re.find(std::string("aabbbcc"));
    auto parts = txt::regex(",").split(std::string("a,b,c"));
    auto all = re.all(std::string("xbxbb"));
    txt::regex_matches each(re, std::string("bxb"));
    auto lines = txt::wrap(std::string("aa bb cc"), 5);
    txt::graphemes clusters(std::string("e\xCC\x81x"));
    txt::word_breaks breaks(std::string("can't stop"));
    txt::words said(std::string("can't stop, won't stop"));
    txt::sentences told(std::string("One. Two."));
    txt::line_breaks may(std::string("a b c"));
    txt::bidi_runs runs(std::string("abc"));
    collector::force_collect(true);
    collector::force_collect(true);
    // by hand: "bbb" at 2; three pieces between commas; "b" and "bb"; two
    // single b; lines "aa bb" (five columns) and "cc"; e with its combining
    // acute is one grapheme, x another (UAX #29 GB9); "can't", " ", "stop"
    // (WB6/7 keep the apostrophe in the word); four words; two sentences
    // ("One. " and "Two."); "a ", "b ", "c" (LB18 breaks after a space);
    // one left-to-right run
    ASSERT_TRUE(m.has_value());
    EXPECT_EQ(m->text().as_string_view(), "bbb");
    ASSERT_EQ(parts.size(), 3u);
    EXPECT_EQ(parts[1].as_string_view(), "b");
    EXPECT_EQ(count_of(all), 2u);
    EXPECT_EQ(count_of(each), 2u);
    ASSERT_EQ(lines.size(), 2u);
    EXPECT_EQ(lines[0].as_string_view(), "aa bb");
    EXPECT_EQ(lines[1].as_string_view(), "cc");
    EXPECT_EQ(count_of(clusters), 2u);
    EXPECT_EQ(count_of(breaks), 3u);
    EXPECT_EQ(count_of(said), 4u);
    EXPECT_EQ(count_of(told), 2u);
    EXPECT_EQ(count_of(may), 3u);
    EXPECT_EQ(runs.count(), 1u);
    EXPECT_EQ(runs.text().as_string_view(), "abc");
}

namespace {
    // module review txt, finding 7 (DESIGN 1013): the occurrence ranges of
    // search.h and collate.h take the pair of DESIGN 978, as the segment
    // ranges do
    template<class A> concept FoldMatches = requires(const A& a) { txt::fold_matches(a, string("b")); };
    template<class A> concept NormalizedMatches = requires(const A& a) { txt::normalized_matches(a, string("b")); };
    template<class A> concept CollatedMatches = requires(const A& a, const txt::collator& c) {
        txt::collated_matches(c, a, string("b"));
    };
    template<class A> concept OccurrenceRanges = FoldMatches<A> && NormalizedMatches<A> && CollatedMatches<A>;
    static_assert(OccurrenceRanges<string> && OccurrenceRanges<string_slice> && OccurrenceRanges<char[4]>);
    static_assert(OccurrenceRanges<const char*> && OccurrenceRanges<std::string>);
    static_assert(!FoldMatches<std::string_view> && !NormalizedMatches<std::string_view> && !CollatedMatches<std::string_view>);
    static_assert(OccurrenceRanges<decltype(string(std::string_view()))>);
    static_assert(!FoldMatches<Sliced> && !NormalizedMatches<Sliced> && !CollatedMatches<Sliced>);
    static_assert(requires(const Sliced& a, const txt::collator& c) {
        txt::fold_matches(a.as_slice(), string("b")); txt::normalized_matches(a.as_slice(), string("b"));
        txt::collated_matches(c, a.as_slice(), string("b"));
    });
    static_assert(!FoldMatches<int> && !CollatedMatches<span<const byte>>);

    // every element a piece of `whole`'s own characters, read after two
    // collections forced between the steps
    template<class R>
    std::vector<std::string> pieces_in(const R& r, const string& whole, bool& inside) {
        std::vector<std::string> out;
        inside = true;
        for (auto it = r.begin(); it != r.end(); ++it) {
            collector::force_collect(true);
            string_slice piece = *it;
            collector::force_collect(true);
            inside = inside && piece.owner() == whole.as_slice().owner() && piece.data() >= whole.data()
                  && piece.data() + piece.size() <= whole.data() + whole.size();
            out.emplace_back(piece.as_string_view());
        }
        return out;
    }
}

TEST(TxtViewForms_Tests, TheOccurrencesOfASliceArePiecesOfItsOwner) {
    // by hand: the piece "Fox fox FOX" (bytes 4 to 15 of the string) holds
    // three occurrences of "fox" without regard to case, at 0, 4 and 8 of
    // the piece, 4, 8 and 12 of the string; the "fox" before and after the
    // piece is not in it
    const string s("fox Fox fox FOX fox");
    const string_slice piece = s.as_slice().subslice(4, 11);
    bool inside = false;
    const std::vector<std::string> three{"Fox", "fox", "FOX"};
    txt::fold_matches folded(piece, string("fox"));
    EXPECT_EQ(pieces_in(folded, s, inside), three);
    EXPECT_TRUE(inside);
    EXPECT_EQ(folded.text().data(), s.data() + 4);
    EXPECT_EQ(folded.text().owner(), s.as_slice().owner());
    auto first = folded.begin();
    EXPECT_EQ(first.pos(), 0u);
    EXPECT_EQ((*first).data(), s.data() + 4);
    // blind only to the way it is written, not to case: the one "fox"
    // (offset 4 of the piece)
    txt::normalized_matches normalized(piece, string("fox"));
    EXPECT_EQ(pieces_in(normalized, s, inside), std::vector<std::string>{"fox"});
    EXPECT_TRUE(inside);
    // at primary strength the collator counts case as equal: the three
    const txt::collator primary{txt::strength::primary};
    txt::collated_matches collated(primary, piece, string("fox"));
    EXPECT_EQ(pieces_in(collated, s, inside), three);
    EXPECT_TRUE(inside);
    EXPECT_EQ(collated.text().data(), s.data() + 4);
    EXPECT_EQ(collated.count(), 3u);
    // the string form is the slice form over the whole string: the same
    // object, five occurrences in its own characters
    txt::fold_matches all(s, string("fox"));
    EXPECT_EQ(all.count(), 5u);
    EXPECT_EQ(all.text().data(), s.data());
    EXPECT_EQ(txt::collated_matches(primary, s, string("fox")).text().data(), s.data());
}

TEST(TxtViewForms_Tests, TheOccurrencesOfATextMadeAtTheCallOutliveIt) {
    txt::fold_matches folded(std::string("a A a"), string("a"));
    txt::normalized_matches normalized(std::string("e\xCC\x81 \xC3\xA9"), string("\xC3\xA9"));
    txt::collated_matches collated(txt::collator(), std::string("ab ab"), string("ab"));
    collector::force_collect(true);
    collector::force_collect(true);
    // by hand: three "a" without regard to case; "é" in either spelling
    // (canonical equivalence); two "ab"
    EXPECT_EQ(count_of(folded), 3u);
    EXPECT_EQ(count_of(normalized), 2u);
    EXPECT_EQ(count_of(collated), 2u);
}
