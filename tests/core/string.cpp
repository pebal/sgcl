//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// string: an immutable string on the managed heap, one word, shared by
// copying, compared and hashed by its contents, no destructor.
#include <tests/types.h>
#include <tests/common/type_name.h>

#include <algorithm>
#include <list>
#include <map>
#include <random>
#include <ranges>
#include <cstdlib>
#include <cstring>
#include <latch>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>

// What cannot throw is noexcept: a part of the string (its length was
// checked when it was made), the pieces of a split, the text of a number;
// a new string whose length may pass the maximum throws length_error
static_assert(noexcept(std::declval<const sgcl::string&>().trim()));
static_assert(noexcept(std::declval<const sgcl::string&>().trim_prefix("a")));
static_assert(noexcept(std::declval<const sgcl::string&>().split(',')));
static_assert(noexcept(std::declval<const sgcl::string&>().fields().begin()));
static_assert(noexcept(sgcl::to_string(42)));
static_assert(!noexcept(std::declval<const sgcl::string&>().repeat(2)));
static_assert(!noexcept(std::declval<const sgcl::string&>().substr(1)));   // out_of_range
static_assert(!noexcept(sgcl::string(std::string_view("a"))));

namespace {
    size_t live_string_objects() {
        size_t n = 0;
        for (auto& s : collector::get_type_statistics()) {
            if (std::string(s.type->name()).find("StringSlot") != std::string::npos || (s.buffers && is_type(s.type, typeid(detail::StringByte[])))) {   // a long string's buffer has a byte type of its own; by name (type_name.h)
                n += s.live_objects;
            }
        }
        return n;
    }
}

TEST(String_Tests, OneWordMadeFromWhatAStdStringIsMadeOf) {
    static_assert(sizeof(string) == sizeof(void*));
    string empty;
    EXPECT_TRUE(empty.empty());
    EXPECT_EQ(empty.size(), 0u);
    EXPECT_EQ(empty.object(), nullptr);        // nothing allocated
    EXPECT_EQ(*empty.data(), '\0');
    EXPECT_EQ(empty, "");
    string literal = "hello";
    string counted("hello, world", 5);
    string from_view(std::string_view("hello"));   // explicit: the copy of a view spelled (DESIGN 985)
    std::string std_s = "hello";
    string from_std(std_s);
    string repeated(3, 'x');
    string from_range(std_s.begin(), std_s.end());
    string from_list{'h', 'i'};
    EXPECT_EQ(literal.size(), 5u);
    EXPECT_EQ(literal, "hello");
    EXPECT_EQ(counted, literal);
    EXPECT_EQ(from_view, literal);
    EXPECT_EQ(from_std, literal);
    EXPECT_EQ(repeated, "xxx");
    EXPECT_EQ(from_range, std_s);
    EXPECT_EQ(from_list, "hi");
    EXPECT_STREQ(literal.c_str(), "hello");    // terminated
    EXPECT_EQ(literal[5], '\0');
    EXPECT_EQ(literal.at(1), 'e');
    EXPECT_THROW(literal.at(5), std::out_of_range);
    EXPECT_EQ(literal.front(), 'h');
    EXPECT_EQ(literal.back(), 'o');
    EXPECT_EQ(std::string(literal.begin(), literal.end()), "hello");
    EXPECT_EQ(std::string(literal.rbegin(), literal.rend()), "olleh");
    EXPECT_EQ(literal.str(), "hello");
    EXPECT_EQ(std::string_view(literal), "hello");
    literal = "other";
    EXPECT_EQ(literal, "other");
    literal = std_s;
    EXPECT_EQ(literal, "hello");
    literal = std::string_view("view");
    EXPECT_EQ(literal, "view");
}

TEST(String_Tests, ACopyIsTheSameObject) {
    string a = "shared text";
    string b = a;
    string c;
    c = a;
    EXPECT_EQ(a.object(), b.object());
    EXPECT_EQ(a.data(), c.data());
    string d = "shared text";                   // made again: another object, equal contents
    EXPECT_NE(a.object(), d.object());
    EXPECT_EQ(a, d);
    EXPECT_EQ(a.substr(0), a);                  // the whole string: a slice that makes the same object again
    EXPECT_EQ(string(a.substr(0)).object(), a.object());
    EXPECT_EQ(a.substr(7), "text");
    EXPECT_EQ(a.substr(0, 6), "shared");
    EXPECT_THROW(a.substr(12), std::out_of_range);
    swap(a, c);
    EXPECT_EQ(a, c);
}

TEST(String_Tests, TheSearchesAndComparisonsOfStringView) {
    string s = "the quick brown fox";
    EXPECT_TRUE(s.starts_with("the") && s.starts_with('t') && !s.starts_with("fox"));
    EXPECT_TRUE(s.ends_with("fox") && s.ends_with('x') && !s.ends_with("the"));
    EXPECT_TRUE(s.contains("quick") && s.contains('q') && !s.contains("slow"));
    EXPECT_EQ(s.find("quick"), 4u);
    EXPECT_EQ(s.find('o'), 12u);
    EXPECT_EQ(s.find('o', 13), 17u);
    EXPECT_EQ(s.rfind('o'), 17u);
    EXPECT_EQ(s.find_first_of("xyz"), 18u);
    EXPECT_EQ(s.find_last_of("qt"), 4u);
    EXPECT_EQ(s.find_first_not_of("the "), 4u);
    EXPECT_EQ(s.find_last_not_of("xof "), 14u);
    EXPECT_EQ(s.find("missing"), string::npos);
    EXPECT_EQ(s.compare("the quick brown fox"), 0);
    EXPECT_LT(s.compare("the slow"), 0);
    EXPECT_EQ(s.compare(4, 5, "quick"), 0);
    char buffer[6] = {};
    EXPECT_EQ(s.copy(buffer, 5, 4), 5u);
    EXPECT_STREQ(buffer, "quick");
    string a = "apple", b = "banana", a2 = "apple";
    EXPECT_TRUE(a < b && b > a && a <= a2 && a >= a2 && a == a2 && a != b);
    EXPECT_TRUE((a <=> b) == std::strong_ordering::less);
    EXPECT_TRUE(a < std::string_view("apricot") && a == "apple" && "apple" == a && std::string_view("apple") == a);
    EXPECT_TRUE(a < "b" && "a" < a);
    std::ostringstream out;
    out << a << ' ' << b;
    EXPECT_EQ(out.str(), "apple banana");
}

TEST(String_Tests, ConcatenationMakesANewString) {
    string a = "hello", b = "world";
    string c = a + ", " + b + '!';
    EXPECT_EQ(c, "hello, world!");
    EXPECT_EQ("[" + a + "]", "[hello]");
    EXPECT_EQ('<' + a, "<hello");
    EXPECT_EQ(a + std::string_view(" there"), "hello there");
    EXPECT_EQ(std::string_view("oh ") + a, "oh hello");
    EXPECT_EQ(a + b, "helloworld");
    EXPECT_EQ(a, "hello");                       // untouched
}

TEST(String_Tests, AMapKeyedByStringsIsSearchedWithAViewAndNoStringIsMade) {
    static_assert(detail::TransparentLookup<std::hash<string>, std::equal_to<string>>);
    static_assert(detail::TransparentCompare<std::less<string>>);
    EXPECT_EQ(std::hash<string>()(std::string_view("alice")), string("alice").hash());   // the hash of a view is the string's
    EXPECT_EQ(std::hash<string>()("alice"), string("alice").hash());
    EXPECT_EQ(std::hash<string>()(std::string_view()), string().hash());
    EXPECT_TRUE(std::equal_to<string>()(string("a"), std::string_view("a")) && std::less<string>()(std::string_view("a"), string("b")));
    map<string, int> ages = {{"alice", 30}, {"bob", 40}};
    sorted_map<string, int> sorted = {{"alice", 30}, {"bob", 40}};
    sorted_set<string> names = {"alice", "bob"};
    set<string> hashed = {"alice", "bob"};
    std::string_view view = "alice";
    EXPECT_EQ(ages.find(view)->second, 30);       // a string_slice converts to no string: this is the transparent lookup
    EXPECT_EQ(ages.at(view), 30);
    EXPECT_EQ(ages.count(view), 1u);
    EXPECT_TRUE(ages.contains(view) && !ages.contains(std::string_view("carol")));
    EXPECT_EQ(sorted.find(view)->second, 30);
    EXPECT_EQ(sorted.at(view), 30);
    EXPECT_EQ(sorted.lower_bound(std::string_view("b"))->first, "bob");
    EXPECT_EQ(sorted.upper_bound(view)->first, "bob");
    EXPECT_EQ(sorted.equal_range(view).first->second, 30);
    EXPECT_TRUE(names.contains(view) && hashed.contains(view) && names.find(view) != names.end());
    EXPECT_THROW(ages.at(std::string_view("carol")), std::out_of_range);
    EXPECT_THROW(sorted.at(std::string_view("carol")), std::out_of_range);
    EXPECT_EQ(ages.erase(std::string_view("bob")), 1u);
    EXPECT_EQ(sorted.erase(std::string_view("bob")), 1u);
    EXPECT_EQ(ages.size(), 1u);
    EXPECT_EQ(sorted.size(), 1u);
    settle_heap();
    auto before = collector::get_statistics().live_bytes;   // managed memory in use: a temporary string would add to it
    int sum = 0;
    for (int i = 0; i < 10000; ++i) {
        sum += ages.find("alice")->second + sorted.at("alice") + (int)names.count("bob") + (int)hashed.contains("alice");
    }
    EXPECT_EQ(sum, 10000 * 62);
    EXPECT_LE(collector::get_statistics().live_bytes, before);   // no string made for any lookup (a sweep meanwhile can only lower the count)
}

TEST(String_Tests, ASliceOfAStringHoldsTheObject) {
    static_assert(sizeof(string_slice) == 3 * sizeof(void*));   // the owner and two pointers
    string s = "hello, world";
    string_slice whole = s.as_slice();
    string_slice world = s.as_slice(7, 5);
    EXPECT_EQ(whole, "hello, world");
    EXPECT_EQ(world, "world");
    EXPECT_EQ(world.size(), 5u);
    EXPECT_EQ(whole.owner().get(), s.object());                // the same object, held
    EXPECT_EQ(world.owner().get(), s.object());
    EXPECT_EQ(world.substr(1, 3), "orl");
    EXPECT_EQ(world.substr(1, 3).owner().get(), s.object());    // a slice of a slice: still that object
    EXPECT_THROW(s.as_slice(13), std::out_of_range);
    EXPECT_THROW(world.substr(6), std::out_of_range);
    EXPECT_TRUE(world.starts_with("wo") && world.ends_with('d') && world.contains("rl") && world.find('r') == 2 && world.rfind('l') == 3);
    EXPECT_EQ(world.compare("world"), 0);
    EXPECT_EQ(world[0], 'w');
    EXPECT_EQ(world.at(4), 'd');
    EXPECT_THROW(world.at(5), std::out_of_range);
    EXPECT_EQ(world.front(), 'w');
    EXPECT_EQ(world.back(), 'd');
    EXPECT_EQ(std::string(world.begin(), world.end()), "world");
    std::string_view std_view = world;                          // converts to the std view
    EXPECT_EQ(std_view, "world");
    EXPECT_EQ(string(whole).object(), s.object());              // a string of the whole slice: the same object
    string copy(world);                                         // of a piece: a new string
    EXPECT_EQ(copy, "world");
    EXPECT_NE(copy.object(), s.object());
    EXPECT_EQ(world.str(), "world");
    string_slice padded = string("  x  ").as_slice();
    EXPECT_EQ(padded.trim(), "x");
    EXPECT_EQ(padded.trim_left(), "x  ");
    EXPECT_EQ(padded.trim_right(), "  x");
    EXPECT_EQ(padded.trim().owner(), padded.owner());           // trimming makes slices, not strings
    EXPECT_EQ(whole.trim_prefix("hello"), ", world");
    EXPECT_EQ(whole.trim_suffix("world"), "hello, ");
    EXPECT_EQ(whole.trim_prefix("x"), whole);
    string_slice narrowed = world;
    narrowed.remove_prefix(1);
    narrowed.remove_suffix(1);
    EXPECT_EQ(narrowed, "orl");
    string_slice empty;
    EXPECT_TRUE(empty.empty() && empty == "" && empty.owner() == nullptr && string(empty).empty());
    EXPECT_TRUE(whole == s && s == whole && whole != world && whole < string("z") && (whole <=> "hello, world") == 0 && "hello, world" == whole);
    EXPECT_EQ(std::hash<string_slice>()(world), string("world").hash());   // the hash a string of the characters has
    EXPECT_EQ(std::hash<string_slice>()(whole), s.hash());
    std::ostringstream out;
    out << whole << '|' << world;
    EXPECT_EQ(out.str(), "hello, world|world");
    map<string, int> ages = {{"world", 1}};           // a view finds a string key, transparently
    EXPECT_EQ(ages.find(world)->second, 1);
    set<string_slice> views;                          // and keys a container of slices
    views.insert(world);
    EXPECT_TRUE(views.contains(world) && views.contains(std::string_view("world")) && views.contains("world"));
    settle_heap();
    auto base = live_string_objects();
    string_slice kept;
    off_frame([&] {
        string temporary = "a,b";
        kept = *temporary.split(',').begin();                   // the piece holds the object
    });
    settle_heap();
    EXPECT_EQ(kept, "a");                                       // alive: the slice is a root
    EXPECT_EQ(live_string_objects(), base + 1);
    off_frame([&] {
        kept = string_slice();
    });
    settle_heap();
    EXPECT_EQ(live_string_objects(), base);                     // and gone once no slice holds it
}

TEST(String_Tests, ASliceIsTheOnlyHolderOfAStringOfAnySize) {
    // A string of every size class and past them (a slot, a buffer of a
    // page, a buffer of many pages) held by nothing but a slice of a piece
    // in its middle, across full collections: the slice's owner is the
    // object's own address, so the collector sees the object whole
    settle_heap();
    auto base = live_string_objects();
    sgcl::vector<string_slice> views;
    sgcl::vector<size_t> sizes = {5, 40, 300, 5000, 70000, 300000};
    off_frame([&] {
        for (size_t n : sizes) {
            std::string text(n, 'x');
            text[n / 2] = 'M';
            string s(text);
            views.push_back(s.as_slice(n / 2 - 1, 3));          // "xMx", the string held by the slice alone
        }
    });
    settle_heap();
    EXPECT_EQ(live_string_objects(), base + sizes.size());
    off_frame([&] {                                             // the reads in a frame of their own: a slice copied here would root its string
        for (auto& v : views) {
            EXPECT_EQ(v, "xMx");
            EXPECT_EQ(v.size(), 3u);
        }
        string whole(views.back().substr(0, 0));                // nothing of it: empty, no allocation
        EXPECT_TRUE(whole.empty());
        views.clear();
    });
    settle_heap();
    EXPECT_EQ(live_string_objects(), base);
}

// split by a view keeps a separator of up to 16 bytes inside the range
// rather than in a string of its own: walking the pieces allocates
// nothing, whatever overload the separator comes through (a string made
// of the view each call before); a longer one is still copied, and a
// temporary separator never dangles
// A string past the size classes of the strings lies in a buffer of
// StringByte (string_data.h): a class of a page of the buffers (Array<65520>,
// the strings of 49 952 to 65 511 characters) or a range of pages (Array<>,
// longer). The string flag is the buffer's own (ArrayMetadata::is_string,
// DESIGN 679), so a string made of the whole of such a string, of its slice
// or of a piece that is the whole, is the same object, as for a string in a
// size class; a piece is a copy. Made by the program's inline code
// (make_buffer) and by the library's (string(n, c): _unfilled_large), for
// every character type. On the code before DESIGN 679 every buffer string
// was copied: the identities fail from 49 952 characters on.
namespace {
    template<class CharT>
    void whole_of_a_long_string_is_the_same_object(size_t n, bool by_library) {
        using S = basic_string<CharT>;
        std::basic_string<CharT> text(n, CharT('x'));
        text[n / 2] = CharT('M');
        S s = by_library ? S(n, CharT('x')) : S(std::basic_string_view<CharT>(text));
        if (by_library) {
            text = std::basic_string<CharT>(n, CharT('x'));
        }
        ASSERT_EQ(s.size(), n);
        auto& m = detail::Page::metadata_of(s.object());
        ASSERT_TRUE(m.is_array && !m.is_string) << n << ": not a buffer past the size classes, the case is not reached";
        typename S::slice_type whole = s.as_slice();
        EXPECT_EQ(whole.owner().get(), s.object());
        EXPECT_EQ(S(whole).object(), s.object()) << n;                       // the slice of the whole: the same object
        EXPECT_EQ(S(s.substr(0)).object(), s.object()) << n;                 // a piece that is the whole
        EXPECT_EQ(S(s.trim()).object(), s.object()) << n;                    // nothing to trim
        const CharT y = CharT('y');
        EXPECT_EQ(S(s.trim_prefix(std::basic_string_view<CharT>(&y, 1))).object(), s.object()) << n;   // not a prefix
        S assigned;
        assigned = whole;
        EXPECT_EQ(assigned.object(), s.object()) << n;
        S piece(s.substr(1));                                                 // a piece: a copy of its own
        EXPECT_NE(piece.object(), s.object());
        EXPECT_EQ(piece.size(), n - 1);
        EXPECT_TRUE(piece.as_string_view() == std::basic_string_view<CharT>(text).substr(1));
        S shorter(s.as_slice(0, n - 1));
        EXPECT_NE(shorter.object(), s.object());
        EXPECT_TRUE(shorter.as_string_view() == std::basic_string_view<CharT>(text).substr(0, n - 1));
    }
}

TEST(String_Tests, TheWholeOfAStringPastTheSizeClassesIsTheSameObject) {
    // 49 951 characters: the largest class (49 960 bytes); 49 952: the first
    // buffer, of a page's class; 65 511: that class's last (65 520 bytes);
    // 65 512: the first range of pages
    for (size_t n : {49952, 65511, 65512, 70000, 1000000}) {
        whole_of_a_long_string_is_the_same_object<char>(n, false);
        whole_of_a_long_string_is_the_same_object<char>(n, true);
    }
    whole_of_a_long_string_is_the_same_object<char16_t>(40000, false);
    whole_of_a_long_string_is_the_same_object<char32_t>(20000, true);
    string outside(std::string(70000, 'o'));                             // the whole of a long string as a slice:
    string_slice owned = outside.as_slice();                             // a string's object, which a string of it is again
    EXPECT_EQ(string(owned).object(), owned.owner().get());
    string last_class(std::string(49951, 'x'));                          // a size class, as before
    ASSERT_TRUE(detail::Page::metadata_of(last_class.object()).is_string);
    EXPECT_EQ(string(last_class.as_slice()).object(), last_class.object());
}

// Only a buffer of StringByte is a string's: a buffer of plain characters
// whose first bytes read as a string's header (the length, then the
// characters at its ninth byte) is copied, in a buffer class and in a range
TEST(String_Tests, ABufferOfCharactersThatLooksLikeAStringIsCopied) {
    for (uint32_t n : {100u, 70000u}) {
        sgcl::vector<char> v(sizeof(detail::StringHeader) + n + 1, 'q');
        std::memcpy(v.data(), &n, sizeof(n));   // the length where a string's header has it
        string_slice looks = v.as_slice(sizeof(detail::StringHeader), n);
        ASSERT_EQ(looks.owner().get(), v.data());
        ASSERT_TRUE(detail::Page::metadata_of(v.data()).is_array);
        string copy(looks);
        EXPECT_NE(copy.object(), static_cast<const void*>(v.data())) << n;
        EXPECT_EQ(copy.size(), n);
        EXPECT_EQ(copy.as_string_view(), std::string(n, 'q'));
    }
}

// The statistics count a long string and the string made of its whole slice
// as one buffer of StringByte (before DESIGN 679: two, the second a copy)
TEST(String_Tests, AStringOfTheWholeOfALongStringIsOneObjectInTheStatistics) {
    for (size_t n : {60000, 70000, 1000000}) {
        settle_heap();
        auto base = live_string_objects();
        string s(std::string(n, 'w'));
        string t(s.as_slice());
        settle_heap();
        EXPECT_EQ(live_string_objects(), base + 1) << n;
        EXPECT_EQ(t.object(), s.object());
    }
}

// The separator is kept text (const string&, DESIGN 1025): a string's
// object shared, nothing allocated per split; a literal or a character
// kept inside the pieces
TEST(String_Tests, SplitByAStringOrACharacterAllocatesNothing) {
    string csv("alpha, beta, gamma, delta");
    const string sep(", ");
    size_t total = 0;
    EXPECT_EQ(managed_bytes_of(100000, [&] {
        for (std::string_view piece : csv.split(sep)) {
            total += piece.size();
        }
        for (std::string_view piece : csv.split(U'ß')) {   // a character of two bytes, as its encoding
            total += piece.size();
        }
    }), 0u);
    EXPECT_EQ(total, 200000u * (19 + 25));
    auto pieces = csv.split(std::string(", "));                  // a temporary: the range keeps its own copy
    EXPECT_EQ(std::ranges::distance(pieces), 4);
    EXPECT_EQ(*pieces.begin(), "alpha");
    auto copy = pieces;                                          // a copy walks its own separator
    EXPECT_EQ(string::join(copy, "|"), "alpha|beta|gamma|delta");
    string text("a<-- sixteen+ bytes -->b<-- sixteen+ bytes -->c");
    EXPECT_EQ(string::join(text.split(std::string("<-- sixteen+ bytes -->")), ","), "a,b,c");
    EXPECT_EQ(string::join(text.split(string(std::string_view("<-- sixteen+ bytes -->")), 2), ","), "a,b<-- sixteen+ bytes -->c");
    EXPECT_EQ(string::join(string("x0123456789abcdefy").split("0123456789abcdef"), ","), "x,y");   // 16 bytes: inside
    wstring w = L"a::b";
    EXPECT_EQ(wstring::join(w.split(wstring(std::wstring_view(L"::"))), L"-"), L"a-b");
}

// How the pieces are found is the function's that made the range (split by
// a separator, by characters, fields): no name of the range's own
namespace {
    template<class P>
    concept NamesItsMode = requires { typename P::Mode; } || requires { P::Separator; };
}

TEST(String_Tests, PiecesKeepTheirModeToThemselves) {
    static_assert(!NamesItsMode<string::pieces>);
    static_assert(!NamesItsMode<wstring::pieces>);
}

TEST(String_Tests, SplitAndFieldsAreARangeOfViewsJoinTakesAnyRange) {
    string csv = "a,b,,c";
    static_assert(std::ranges::forward_range<string::pieces>);
    static_assert(std::is_same_v<std::ranges::range_value_t<string::pieces>, string_slice>);   // slices that hold the string
    auto collect = [](auto&& pieces) {             // the pieces as they come, marked
        std::string s;
        for (std::string_view piece : pieces) {
            s += '[';
            s += piece;
            s += ']';
        }
        return s;
    };
    EXPECT_EQ(collect(csv.split(',')), "[a][b][][c]");
    EXPECT_EQ(collect(csv.split(",")), "[a][b][][c]");
    EXPECT_EQ(collect(csv.split(string(std::string_view(",")))), "[a][b][][c]");   // a view only spelled as a string
    EXPECT_EQ(collect(csv.split(string(","))), "[a][b][][c]");
    EXPECT_EQ(collect(csv.split(",", 2)), "[a][b,,c]");          // the last piece holds the rest
    EXPECT_EQ(collect(csv.split(',', 1)), "[a,b,,c]");
    EXPECT_EQ(collect(string("a::b::c").split("::")), "[a][b][c]");
    EXPECT_EQ(collect(string("a,").split(',')), "[a][]");        // a separator at the end: an empty piece
    EXPECT_EQ(collect(string(",a").split(',')), "[][a]");
    EXPECT_EQ(collect(csv.split(';')), "[a,b,,c]");              // no separator: the whole string
    EXPECT_EQ(collect(string("abc").split("")), "[a][b][c]");    // an empty separator: every character
    EXPECT_EQ(collect(string("abc").split("", 2)), "[a][bc]");
    EXPECT_TRUE(string().split(',').empty());                    // an empty string: no piece
    EXPECT_EQ(collect(string("  the quick\tbrown\n fox ").fields()), "[the][quick][brown][fox]");
    EXPECT_TRUE(string("   ").fields().empty());
    auto pieces = csv.split(',');                                // a value: the string held, the pieces views into it
    EXPECT_EQ(pieces.text().object(), csv.object());
    EXPECT_EQ(pieces.begin()->owner().get(), csv.object());      // each piece holds the string's object
    EXPECT_EQ(std::ranges::distance(pieces), 4);
    auto it = pieces.begin();
    EXPECT_EQ(*it, "a");
    EXPECT_EQ(*++it, "b");
    EXPECT_EQ(it->size(), 1u);
    auto before = collector::get_statistics().live_bytes;       // walking the pieces allocates nothing
    size_t total = 0;
    for (int i = 0; i < 1000; ++i) {
        for (std::string_view piece : csv.split(',')) {
            total += piece.size();
        }
    }
    EXPECT_EQ(total, 3000u);
    EXPECT_LE(collector::get_statistics().live_bytes, before);   // nothing allocated (a sweep meanwhile can only lower the count)
    for (string_slice piece : csv.split(',')) {                  // a string of a piece: explicit, as std's from a view
        EXPECT_LE(string(piece).size(), 1u);
    }
    vector<string> strings(from_range, csv.split(','));         // or a container of them: each constructed from its view
    EXPECT_EQ(strings.size(), 4u);
    EXPECT_EQ(strings[3], "c");
    EXPECT_EQ(string::join(csv.split(','), "-"), "a-b--c");     // join takes the range as it is
    EXPECT_EQ(string::join(csv.split(','), '+'), "a+b++c");
    EXPECT_EQ(string::join(csv.fields(), std::string_view(", ")), "a,b,,c");
    std::vector<std::string_view> views = {"x", "y", "z"};       // any range of what a view is made of
    EXPECT_EQ(string::join(views, ""), "xyz");
    EXPECT_EQ(string::join(vector<string>{}, ","), "");
    EXPECT_EQ(string::join(std::vector<const char*>{"only"}, ","), "only");
    wstring w = L"a b";
    EXPECT_EQ(wstring::join(w.split(L' '), L"-"), L"a-b");
}

TEST(String_Tests, TrimReplaceRepeatAndCase) {
    string padded = " \t hello \n";
    EXPECT_EQ(padded.trim(), "hello");
    EXPECT_EQ(padded.trim_left(), "hello \n");
    EXPECT_EQ(padded.trim_right(), " \t hello");
    EXPECT_EQ(string("xxhixx").trim("x"), "hi");
    EXPECT_EQ(string("xxhixx").trim_left("x"), "hixx");
    EXPECT_EQ(string("xxhixx").trim_right("x"), "xxhi");
    EXPECT_TRUE(string("   ").trim().empty() && string("   ").trim_left().empty() && string("   ").trim_right().empty());
    string plain = "hello";
    EXPECT_EQ(string(plain.trim()).object(), plain.object());  // nothing to trim: the whole, the same object again
    EXPECT_EQ(string(plain.trim_left()).object(), plain.object());
    EXPECT_EQ(string(plain.trim_right()).object(), plain.object());
    EXPECT_EQ(plain.trim_prefix("he"), "llo");
    EXPECT_EQ(plain.trim_suffix("lo"), "hel");
    EXPECT_EQ(string(plain.trim_prefix("lo")).object(), plain.object());   // not a prefix: the same object again
    EXPECT_EQ(string(plain.trim_suffix("he")).object(), plain.object());
    string text = "one two two three";
    EXPECT_EQ(text.replace("two", "2"), "one 2 2 three");
    EXPECT_EQ(text.replace("two", "2", 1), "one 2 two three");
    EXPECT_EQ(text.replace(' ', '_'), "one_two_two_three");
    EXPECT_EQ(text.replace("two", "twotwo"), "one twotwo twotwo three");   // no overlap with what was put in
    EXPECT_EQ(text.replace("aa", "b").object(), text.object());   // no occurrence: the same object
    EXPECT_EQ(text.replace("", "b").object(), text.object());     // an empty `from`: the same object
    EXPECT_EQ(string("aaa").replace("a", ""), "");
    EXPECT_EQ(string("ab").repeat(3), "ababab");
    EXPECT_TRUE(string("ab").repeat(0).empty());
    EXPECT_EQ(plain.repeat(1).object(), plain.object());
    string mixed = "Hello, World 42!";
    EXPECT_EQ(mixed.to_lower(), "hello, world 42!");
    EXPECT_EQ(mixed.to_upper(), "HELLO, WORLD 42!");
    string lower = "already lower";
    EXPECT_EQ(lower.to_lower().object(), lower.object());        // no letter changes: the same object
    string digits = "42!";
    EXPECT_EQ(digits.to_upper().object(), digits.object());      // no letter at all: the same object
    u8string u8 = u8"MiXed";                                     // the other character types
    EXPECT_TRUE(u8.to_lower() == u8"mixed" && u8.to_upper() == u8"MIXED");
    wstring w = L" a b ";
    EXPECT_EQ(wstring::join(wstring(w.trim()).split(L' '), L"-"), L"a-b");
    EXPECT_EQ(text, "one two two three");                        // every operation left its string as it was
}

TEST(String_Tests, TheHashIsComputedOnceAndKept) {
    string a = "some text to hash";
    string b = "some text to hash";
    string c = "some text to hasH";
    std::hash<string> h;
    EXPECT_EQ(h(a), h(b));
    EXPECT_NE(h(a), h(c));
    EXPECT_EQ(h(a), h(a));                       // the second time from the object
    EXPECT_EQ(h(string()), h(string()));
    EXPECT_NE(h(string()), h(a));
    EXPECT_TRUE(a == b);                         // equal after both hashes are known
    EXPECT_FALSE(a == c);                        // unequal by the hash, without the characters
    string d = "different length";
    EXPECT_FALSE(a == d);
    map<string, int> counts;
    ++counts[a];
    ++counts[b];
    ++counts[c];
    EXPECT_EQ(counts.size(), 2u);
    EXPECT_EQ(counts[string("some text to hash")], 2);
    sorted_map<string, int> ordered;
    ordered[b] = 1;
    ordered[c] = 2;
    ordered[string("a")] = 0;
    EXPECT_EQ(ordered.begin()->first, "a");
    sorted_set<string> sorted = {string("pear"), string("apple"), string("fig")};
    EXPECT_EQ(*sorted.begin(), "apple");
}

TEST(String_Tests, EverySizeClassAndPastThem) {
    // one object of exactly the class: 8 bytes of header, the characters,
    // a terminator, rounded up to 4 up to 256 bytes; by half again to a
    // page; a buffer past it
    settle_heap();
    const auto before = live_string_objects();
    vector<string> kept;
    for (size_t len : {0, 1, 7, 8, 15, 16, 23, 100, 247, 248, 255, 256, 300, 1000, 5000, 40000, 70000, 200000}) {
        std::string text(len, 'a' + (char)(len % 26));
        string s(text);
        EXPECT_EQ(s.size(), len);
        EXPECT_EQ(s, text);
        EXPECT_EQ(s.data()[len], '\0');
        kept.push_back(s);
    }
    settle_heap();
    EXPECT_EQ(live_string_objects(), before + 17);   // the empty one has no object
    size_t total = 0;
    for (auto& s : collector::get_type_statistics()) {
        if (std::string(s.type->name()).find("StringSlot") != std::string::npos) {
            EXPECT_EQ(s.object_size % 4, 0u);
            total += s.live_bytes;
        }
    }
    EXPECT_GT(total, 0u);
    kept.clear();
    settle_heap();
    EXPECT_EQ(live_string_objects(), before);         // gone with the last word, no destructor to run
}

TEST(String_Tests, TheOtherCharacters) {
    wstring w = L"wide";
    EXPECT_EQ(w.size(), 4u);
    EXPECT_EQ(w, L"wide");
    EXPECT_EQ(w[4], L'\0');
    u16string u = u"sixteen";
    EXPECT_EQ(u.size(), 7u);
    EXPECT_EQ(u.substr(0, 3), u"six");
    u32string u32 = U"thirty-two";
    EXPECT_EQ(u32.find(U"two"), 7u);
    u8string u8 = u8"eight";
    EXPECT_EQ(u8.size(), 5u);
}

namespace {
    struct Node {
        string name;
        tracked_ptr<Node> next;
    };
}

TEST(String_Tests, StringsInManagedObjectsAreSharedAndCollected) {
    settle_heap();
    const auto before = live_string_objects();
    tracked_ptr<Node> list;
    off_frame([&] {
        string shared = "the one name";
        for (int i = 0; i < 1000; ++i) {
            tracked_ptr node = make_tracked<Node>();
            node->name = i % 2 ? shared : string("own " + std::to_string(i));
            node->next = list;
            list = node;
        }
    });
    settle_heap();
    EXPECT_EQ(live_string_objects(), before + 501);   // one shared, five hundred own
    int shared_count = 0;
    off_frame([&] {
        for (auto n = list; n; n = n->next) {
            if (n->name == "the one name") {
                ++shared_count;
            }
        }
    });
    EXPECT_EQ(shared_count, 500);
    list = nullptr;
    settle_heap();
    EXPECT_EQ(live_string_objects(), before);
}

TEST(String_Tests, ALengthPastTheMaximumIsALengthError) {
    // a view longer than a string can be (its length is 32 bits): refused
    // before a byte of it is read, where the length would have been cut
    // short and another string made
    const char c = 'x';
    std::string_view past(&c, size_t(sgcl::string::max_size()) + 2);
    EXPECT_THROW(sgcl::string{past}, sgcl::length_error);
    std::u16string_view past16(u"x", size_t(sgcl::u16string::max_size()) + 1);
    EXPECT_THROW(sgcl::u16string{past16}, sgcl::length_error);
}

TEST(String_Tests, TheHashIsKeyedAndReadsEveryByte) {
    // every byte of every length up to 200 changes the hash, and the
    // length itself does ("a" and "a\0")
    std::string buf(200, '\0');
    for (size_t i = 0; i < buf.size(); ++i) {
        buf[i] = char(i * 31 + 7);
    }
    std::set<uint64_t> seen;
    for (size_t n = 0; n <= buf.size(); ++n) {
        auto h = sgcl::detail::hash_bytes(buf.data(), n);
        EXPECT_TRUE(seen.insert(h).second) << "length " << n;
        for (size_t at = 0; at < n; at += (n > 64 ? 7 : 1)) {
            std::string changed = buf.substr(0, n);
            changed[at] ^= 1;
            EXPECT_NE(sgcl::detail::hash_bytes(changed.data(), n), h) << "length " << n << ", byte " << at;
        }
    }
    // the string's hash and a view's are the one keyed hash
    sgcl::string s = "content-type";
    EXPECT_EQ(s.hash(), sgcl::string::hash_of("content-type"));
    EXPECT_EQ(std::hash<sgcl::string>()(s), std::hash<sgcl::string>()(std::string_view("content-type")));
    // the key: drawn per process, fixed by SGCL_HASH_SEED
    auto saved = std::getenv("SGCL_HASH_SEED") ? std::string(std::getenv("SGCL_HASH_SEED")) : std::string();
    ::setenv("SGCL_HASH_SEED", "12345", 1);
    auto a = sgcl::detail::make_hash_key(), b = sgcl::detail::make_hash_key();
    ::setenv("SGCL_HASH_SEED", "12346", 1);
    auto c = sgcl::detail::make_hash_key();
    ::unsetenv("SGCL_HASH_SEED");
    auto d = sgcl::detail::make_hash_key(), e = sgcl::detail::make_hash_key();
    if (!saved.empty()) {
        ::setenv("SGCL_HASH_SEED", saved.c_str(), 1);
    }
    EXPECT_EQ(std::memcmp(&a, &b, sizeof(a)), 0);
    EXPECT_NE(std::memcmp(&a, &c, sizeof(a)), 0);
    EXPECT_NE(std::memcmp(&d, &e, sizeof(d)), 0);
}

// parse<T> gives the number or the reason it read none, and where it stopped
TEST(String_Tests, ParseGivesTheNumberOrTheReason) {
    EXPECT_EQ(sgcl::parse<int>("42"), 42);
    EXPECT_EQ(sgcl::parse<int>("-ff", 16), -255);
    EXPECT_EQ(sgcl::parse<double>("2.5"), 2.5);
    EXPECT_EQ(sgcl::parse<bool>("true"), true);
    auto trailing = sgcl::parse<int>("4x");
    ASSERT_FALSE(trailing);
    EXPECT_EQ(trailing.error().why(), sgcl::number_error::reason::trailing);
    EXPECT_EQ(trailing.error().offset(), 1u);
    EXPECT_EQ(trailing.error().code(), std::errc::invalid_argument);
    EXPECT_EQ(trailing.error().message(), "more after the number");
    auto wide = sgcl::parse<uint8_t>("300");
    ASSERT_FALSE(wide);
    EXPECT_EQ(wide.error().why(), sgcl::number_error::reason::out_of_range);
    EXPECT_EQ(wide.error().code(), std::errc::result_out_of_range);
    EXPECT_EQ(wide.error().offset(), 3u);                  // where the number ends
    EXPECT_EQ(error_of(sgcl::parse<int>("")).why(), sgcl::number_error::reason::empty);
    EXPECT_EQ(error_of(sgcl::parse<int>(" 1")).why(), sgcl::number_error::reason::not_a_number);
    EXPECT_EQ(error_of(sgcl::parse<unsigned>("-1")).why(), sgcl::number_error::reason::not_a_number);
    EXPECT_EQ(error_of(sgcl::parse<bool>("yes")).message(), "not a number");
}

// Found by the fuzzer of the text primitives (tests/core/fuzz/text_fuzz.cpp):
// a base outside 2 to 36 went to std::from_chars, whose precondition it
// breaks (a read past libc++'s tables, UBSan's report; base 1 read "0" as
// a number). No number is written in such a base
TEST(String_Tests, ParseInABaseNoNumberIsWrittenIn) {
    for (int base : {-1, 0, 1, 37, 100}) {
        auto r = sgcl::parse<int>("0", base);
        ASSERT_FALSE(r) << base;
        EXPECT_EQ(r.error().why(), sgcl::number_error::reason::not_a_number);
        EXPECT_EQ(r.error().offset(), 0u);
    }
    EXPECT_EQ(error_of(sgcl::parse<int>("", 1)).why(), sgcl::number_error::reason::empty);
    EXPECT_EQ(sgcl::parse<int>("z", 36), 35);
    EXPECT_EQ(sgcl::parse<int>("11", 2), 3);
}

// A string made of bytes, explicitly: the same bytes as characters, from a
// slice of bytes, a vector<byte>, an array of bytes, an expected that holds
// them; text stays text, and bytes never become a string by themselves
TEST(String_Tests, AStringOfBytes) {
    vector<byte> v = {byte('h'), byte('i')};
    EXPECT_EQ(string(v), "hi");
    EXPECT_EQ(string(v.as_slice()), "hi");
    std::array<byte, 2> a{byte('o'), byte('k')};
    EXPECT_EQ(string(a), "ok");
    expected<vector<byte>, int> e = v;
    EXPECT_EQ(string(e), "hi");
    EXPECT_EQ(string(vector<byte>()), "");
    vector<byte> binary = {byte(0), byte(0xff)};
    EXPECT_EQ(string(binary).size(), 2u);   // not checked for UTF-8
    static_assert(!std::is_convertible_v<vector<byte>, string>);
    static_assert(!std::is_convertible_v<slice<const byte>, string>);
    EXPECT_EQ(string(std::string("std")), "std");
}

namespace {
    // The size of the managed object a string lives in: its size class
    size_t object_size_of(const string& s) {
        auto object = reinterpret_cast<const unsigned char*>(s.data()) - sizeof(detail::StringHeader);
        return detail::Page::metadata_of(object).object_size;
    }
}

// A string written in place (detail::StringAccess::filled, bounded): the
// characters are the fill's, the terminator and the header the maker's,
// at every size class, the small ones, the large ones and a buffer past
// a page; a bounded string keeps the size class of its bound with the
// length its fill wrote (never a part of the object given back), and one
// that wrote nothing is the empty string
TEST(String_Tests, AStringWrittenInPlace) {
    for (size_t n : {size_t(1), size_t(3), size_t(4), size_t(59), size_t(248), size_t(249), size_t(300), size_t(4000), size_t(20000),
                     size_t(100000)}) {
        std::string expect(n, ' ');
        for (size_t i = 0; i < n; ++i) {
            expect[i] = char('a' + i % 26);
        }
        string s = detail::StringAccess::filled<string>(n, [&](char* chars) {
            for (size_t i = 0; i < n; ++i) {
                chars[i] = char('a' + i % 26);
            }
        });
        EXPECT_EQ(s.size(), n);
        EXPECT_EQ(s.as_string_view(), expect);
        EXPECT_EQ(s.c_str()[n], '\0');
        EXPECT_EQ(object_size_of(s), object_size_of(string(expect))) << n;   // the class the same string made from a view takes
        EXPECT_EQ(s, string(expect));
        EXPECT_EQ(std::hash<string>()(s), std::hash<string>()(string(expect)));
    }
    // fewer than the bound: the class of the bound, the length written
    // at least half of the bound: the class of the bound, the length written
    for (auto [bound, used] : {std::pair<size_t, size_t>{100, 60}, {600, 300}, {5000, 4000}, {70000, 35000}}) {
        string s = detail::StringAccess::bounded<string>(bound, [&](char* chars) {
            std::fill_n(chars, used, 'x');
            return used;
        });
        EXPECT_EQ(s.size(), used);
        EXPECT_EQ(s.as_string_view(), std::string(used, 'x'));
        EXPECT_EQ(s.c_str()[used], '\0');
        EXPECT_EQ(object_size_of(s), object_size_of(string(std::string(bound, 'y')))) << bound << " " << used;
        EXPECT_GT(object_size_of(s), object_size_of(string(std::string(used, 'y')))) << bound << " " << used;
    }
    // less than half: copied into the exact class, the bound's object given
    // back whole (the two sides of the line: 299 and 300 of 600)
    for (auto [bound, used] : {std::pair<size_t, size_t>{100, 40}, {600, 299}, {600, 7}, {70000, 3}, {70000, 34999}}) {
        string s = detail::StringAccess::bounded<string>(bound, [&](char* chars) {
            std::fill_n(chars, used, 'x');
            return used;
        });
        EXPECT_EQ(s.size(), used);
        EXPECT_EQ(s.as_string_view(), std::string(used, 'x'));
        EXPECT_EQ(s.c_str()[used], '\0');
        EXPECT_EQ(object_size_of(s), object_size_of(string(std::string(used, 'y')))) << bound << " " << used;
    }
    // nothing written, and nothing asked for: the empty string
    string none = detail::StringAccess::bounded<string>(64, [](char*) { return size_t(0); });
    EXPECT_TRUE(none.empty());
    string zero = detail::StringAccess::filled<string>(0, [](char*) { ADD_FAILURE() << "a fill of nothing ran"; });
    EXPECT_TRUE(zero.empty());
    // a fill that throws lets its object go and the exception through
    EXPECT_THROW((void)detail::StringAccess::filled<string>(10, [](char*) { throw std::runtime_error("fill"); }), std::runtime_error);
    // past what a string holds
    EXPECT_THROW((void)detail::StringAccess::filled<string>(size_t(UINT32_MAX) + 1, [](char*) {}), length_error);
    // a wide string: the characters are units, not bytes
    auto w = detail::StringAccess::filled<basic_string<wchar_t>>(3, [](wchar_t* chars) {
        chars[0] = L'a';
        chars[1] = L'b';
        chars[2] = L'c';
    });
    EXPECT_EQ(w, basic_string<wchar_t>(L"abc"));
}

// The builders that write in place: the same text as before, and the same
// object where nothing changes
TEST(String_Tests, BuildersWriteInPlace) {
    string a = "abcdefghijklmnopqrstuvwxyz0123";
    string b = "0123456789abcdefghijklmnopqrst";
    EXPECT_EQ(a + b, "abcdefghijklmnopqrstuvwxyz01230123456789abcdefghijklmnopqrst");
    EXPECT_EQ(a + "!", "abcdefghijklmnopqrstuvwxyz0123!");
    EXPECT_EQ(string("x") + string(), "x");
    EXPECT_TRUE((string() + string()).empty());
    EXPECT_EQ(a.repeat(3).size(), 90u);
    EXPECT_EQ(string("ab").repeat(3), "ababab");
    EXPECT_EQ(string(4, 'z'), "zzzz");
    EXPECT_TRUE(string(0, 'z').empty());
    std::list<char> letters = {'l', 'i', 's', 't'};
    EXPECT_EQ(string(letters.begin(), letters.end()), "list");   // a forward range, counted
    std::istringstream in("stream");
    EXPECT_EQ(string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()), "stream");   // an input range, gathered
    string upper = "ALREADY UPPER 123";
    EXPECT_EQ(upper.to_upper().data(), upper.data());   // nothing changes: the same object
    EXPECT_EQ(string("Mixed Case 9").to_upper(), "MIXED CASE 9");
    EXPECT_EQ(string("Mixed Case 9").to_lower(), "mixed case 9");
    EXPECT_EQ(basic_string<wchar_t>(L"Wide").to_upper(), basic_string<wchar_t>(L"WIDE"));
}

// join walks a forward range twice: the lengths, then the text. A range
// whose second walk gives other parts than the first (an impure
// views::transform, against the equality a range promises) wrote past
// the string's object when longer (a heap overflow, seen by ASan) and
// left characters unwritten in it when shorter (audit core-cont 3). The
// second walk is now bounded by the first's count: longer is cut at it,
// shorter is the string it gave
TEST(String_Tests, JoinOfARangeWhoseSecondWalkDiffers) {
    std::vector<int> three = {1, 2, 3};
    int calls = 0;
    auto longer = three | std::views::transform([&calls](int) {
        return ++calls <= 3 ? std::string("ab") : std::string(1000, 'x');
    });
    string cut = string::join(longer, ",");   // 8 counted: "ab,ab,ab"
    EXPECT_EQ(cut.size(), 8u);
    EXPECT_EQ(cut.as_string_view(), "xxxxxxxx");
    EXPECT_EQ(cut.c_str()[8], '\0');
    calls = 0;
    auto shorter = three | std::views::transform([&calls](int) {
        return ++calls <= 3 ? std::string("abcd") : std::string("a");
    });
    string fewer = string::join(shorter, ", ");   // 16 counted, 7 written
    EXPECT_EQ(fewer.size(), 7u);
    EXPECT_EQ(fewer.as_string_view(), "a, a, a");
    EXPECT_EQ(fewer.c_str()[7], '\0');
    calls = 0;
    auto separators_only = three | std::views::transform([&calls](int) {   // the parts gone: the separators fit
        return ++calls <= 3 ? std::string("abc") : std::string();
    });
    EXPECT_EQ(string::join(separators_only, "--").as_string_view(), "----");
    calls = 0;
    auto none = three | std::views::transform([&calls](int) {   // nothing counted: no walk writes
        return ++calls <= 3 ? std::string() : std::string(50, 'y');
    });
    EXPECT_TRUE(string::join(none, "").empty());
    EXPECT_EQ(calls, 3);
}

// A builder's fill that says it wrote more than its bound ends the program
// with one line: before, a Release build wrote the terminator and the
// length past the object (an assert only; audit core-cont 3)
TEST(String_Tests, AFillPastItsBoundTerminates) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");   // a forked child may not allocate managed memory (os.h)
    EXPECT_DEATH((void)detail::StringAccess::bounded<string>(4, [](char* chars) {
        std::fill_n(chars, 4, 'x');
        return size_t(5);
    }), "a string's fill wrote 5 characters into room for 4");
    EXPECT_DEATH({
        auto room = detail::StringAccess::unfilled<string>(300);
        (void)detail::StringAccess::finish<string>(std::move(room), 301);
    }, "a string's fill wrote 301 characters into room for 300");
    // the bound itself is a string of the bound
    string full = detail::StringAccess::bounded<string>(4, [](char* chars) {
        std::fill_n(chars, 4, 'x');
        return size_t(4);
    });
    EXPECT_EQ(full.as_string_view(), "xxxx");
}

// join and replace, counted and written once: the same text as the
// appending they replaced, over many cases against a reference built with
// std::string (a forward range, an input range, empty parts and
// separators, a replacement longer, shorter and empty, a count)
TEST(String_Tests, JoinAndReplaceAgainstAppending) {
    auto join_ref = [](const std::vector<std::string>& parts, std::string_view sep) {
        std::string s;
        for (size_t i = 0; i < parts.size(); ++i) {
            if (i) {
                s += sep;
            }
            s += parts[i];
        }
        return s;
    };
    auto replace_ref = [](std::string v, std::string_view from, std::string_view to, size_t count) {
        if (from.empty()) {
            return v;
        }
        std::string s;
        size_t pos = 0, n = 0;
        auto at = v.find(from);
        while (at != std::string::npos) {
            s.append(v, pos, at - pos).append(to);
            pos = at + from.size();
            at = (count && ++n == count) ? std::string::npos : v.find(from, pos);
        }
        s.append(v, pos);
        return s;
    };
    std::mt19937 rng(7);
    for (int round = 0; round < 3000; ++round) {
        std::vector<std::string> parts(rng() % 6);
        for (auto& p : parts) {
            p = std::string(rng() % 5, char('a' + rng() % 3));
        }
        std::string sep = std::string(rng() % 3, ',');
        sgcl::vector<string> managed;
        for (auto& p : parts) {
            managed.push_back(string(p));
        }
        EXPECT_EQ(string::join(managed, sep).as_string_view(), join_ref(parts, sep));
        EXPECT_EQ(string::join(parts, sep).as_string_view(), join_ref(parts, sep));
        std::istringstream words("x yy zzz");
        EXPECT_EQ(string::join(std::ranges::istream_view<std::string>(words), sep).as_string_view(), join_ref({"x", "yy", "zzz"}, sep));   // an input range
        std::string text = join_ref(parts, sep);
        std::string from = std::string(1 + rng() % 2, char('a' + rng() % 3));
        std::string to = std::string(rng() % 4, 'X');
        size_t count = rng() % 3;
        EXPECT_EQ(string(text).replace(from, to, count).as_string_view(), replace_ref(text, from, to, count)) << text << " " << from << " " << to << " " << count;
    }
    string same = "nothing to find here";
    EXPECT_EQ(same.replace("zz", "y").data(), same.data());   // none found: the same object
    EXPECT_TRUE(string::join(sgcl::vector<string>{}, ", ").empty());
    EXPECT_EQ(string::join(sgcl::vector<string>{string("one")}, ", "), "one");
    EXPECT_TRUE(string("aaa").replace("a", "").empty());
}

namespace {
    // An array filled to the brim, with no NUL of its own, and characters
    // right after it: whoever reads past its end reads them too
    struct Brim {
        char text[4];
        char after[4];
    };

    template<class A>
    concept MakesString = requires(A a) { string(a); };
}

// The pair io's write_text and txt have: an array of characters up to its
// first NUL or its end, never past it; a pointer, char* or const char* and
// no other, up to its NUL
static_assert(MakesString<const char*> && MakesString<char*> && MakesString<const char (&)[3]> && MakesString<char (&)[3]>);
static_assert(!MakesString<std::nullptr_t> && !MakesString<const unsigned char*> && !MakesString<const int*>);
static_assert(std::is_convertible_v<const char (&)[4], string> && std::is_convertible_v<const char*, string>);

TEST(String_Tests, AnArrayIsReadToItsEndAndNoFurther) {
    Brim b = {{'a', 'b', 'c', 'd'}, {'x', 'y', 'z', '\0'}};
    string s = b.text;
    EXPECT_EQ(s.size(), 4u);                                    // not 7, with "xyz"
    EXPECT_EQ(s, "abcd");
    s = "zz";
    s = b.text;
    EXPECT_EQ(s.as_string_view(), "abcd");

    string l = "abc";                                           // a literal: no zero at the end
    EXPECT_EQ(l.size(), 3u);
    EXPECT_EQ(string("abcd") == b.text, true);
    EXPECT_FALSE(string("abcd") < b.text);
    EXPECT_EQ(b.text == string("abcd"), true);
    EXPECT_EQ(string("xabcd").find(b.text), 1u);
    EXPECT_EQ(string("abcdx").rfind(b.text), 0u);
    EXPECT_TRUE(string("abcdx").starts_with(b.text));
    EXPECT_FALSE(string("xabc").ends_with(b.text));
    EXPECT_FALSE(string("abcxyz").contains(b.text));
    EXPECT_EQ(string("abcd").compare(b.text), 0);
    EXPECT_EQ(string("zabcd").compare(1, 4, b.text), 0);
    EXPECT_EQ(string("dx").find_first_of(b.text), 0u);
    EXPECT_EQ(string("xd").find_first_not_of(b.text), 0u);
    EXPECT_TRUE(string("ABCD").equal_fold(b.text));
    EXPECT_EQ(string("a,b").replace(",", b.text), "aabcdb");
    EXPECT_EQ(string("a,b").replace(b.text, "-"), "a,b");
    EXPECT_EQ(string("abcd,abcd").replace(b.text, b.text), "abcd,abcd");
    EXPECT_EQ(string("abcdxyzabcd").trim(b.text), "xyz");
    EXPECT_EQ(string("abcd-").trim_prefix(b.text), "-");
    EXPECT_EQ(l + b.text, "abcabcd");
    EXPECT_EQ(b.text + l, "abcdabc");
    EXPECT_EQ(string::concat(l, b.text, '!'), "abcabcd!");
    EXPECT_EQ(string::join(sgcl::vector<string>{"1", "2"}, b.text), "1abcd2");
    size_t pieces = 0;
    for (auto piece : string("1abcd2").split(b.text)) {
        (void)piece;
        ++pieces;
    }
    EXPECT_EQ(pieces, 2u);
    EXPECT_EQ(std::hash<string>()(b.text), string("abcd").hash());

    // an array with a NUL inside stops at it, as a literal does
    char early[8] = {'a', 'b', '\0', 'c', 'd', 'e', 'f', 'g'};
    EXPECT_EQ(string(early).size(), 2u);
}

TEST(String_Tests, APointerIsReadToItsNul) {
    Brim b = {{'a', 'b', 'c', 'd'}, {'x', 'y', 'z', '\0'}};
    const char* p = b.after;
    char* q = b.after;
    EXPECT_EQ(string(p).size(), 3u);
    EXPECT_EQ(string(q), "xyz");
    string s;
    s = p;
    EXPECT_EQ(s, "xyz");
    EXPECT_EQ(s == p, true);
    EXPECT_EQ(string("axyz").find(q), 1u);
    EXPECT_EQ(string("a") + p, "axyz");
    EXPECT_EQ(p + string("a"), "xyza");
    EXPECT_EQ(string("a,b").replace(",", p), "axyzb");
}

// Every size class (string_data.h: StringPools, one pool per class described
// by a row of constants), for every character type: the shortest and the
// longest string of each class that holds more characters than the class
// before it, made from a view (make_slot) and written in place
// (make_unfilled_slot). The characters, the length and the terminator are
// the string's; the object is of the smallest class that holds it, of that
// class's own type (StringSlot<Bytes>), a string's storage. Past the
// largest class, a buffer. Four threads released together, so that run
// alone the test also races the making of every class's pool.
namespace {
    template<class CharT>
    void every_string_class() {
        using S = basic_string<CharT>;
        auto check = [](const S& s, const std::basic_string<CharT>& expect, size_t bytes) {
            ASSERT_EQ(s.size(), expect.size());
            ASSERT_TRUE(s.as_string_view() == std::basic_string_view<CharT>(expect));
            ASSERT_EQ(s.c_str()[expect.size()], CharT());
            auto& m = detail::Page::metadata_of(reinterpret_cast<const unsigned char*>(s.data()) - sizeof(detail::StringHeader));
            if (bytes) {
#if defined(SGCL_ASAN)
                ASSERT_EQ(m.user_size, bytes) << expect.size();   // object_size is the slot, with its redzone (page_info.h: SlotSize)
#else
                ASSERT_EQ(m.object_size, bytes) << expect.size();
#endif
                ASSERT_TRUE(m.is_string);
                ASSERT_NE(std::string(m.type_info.name()).find("StringSlot"), std::string::npos);
            } else {
                ASSERT_TRUE(m.is_array);   // a buffer of StringByte (maker.h)
            }
        };
        auto text = [](size_t n, size_t c) {
            std::basic_string<CharT> t(n, CharT());
            for (size_t i = 0; i < n; ++i) {
                t[i] = CharT('a' + (i + c) % 26);
            }
            return t;
        };
        size_t previous = 0;   // the most characters the classes so far hold
        for (size_t c = 0; c < detail::StringClassCount; ++c) {
            const size_t bytes = detail::string_class_bytes(c);
            if (bytes < sizeof(detail::StringHeader) + 2 * sizeof(CharT)) {
                continue;   // not even one character and the terminator
            }
            const size_t most = (bytes - sizeof(detail::StringHeader)) / sizeof(CharT) - 1;
            if (most <= previous) {
                continue;   // no more than the class before (wide characters, classes four bytes apart)
            }
            for (size_t n : {previous + 1, most}) {
                auto expect = text(n, c);
                check(S(std::basic_string_view<CharT>(expect)), expect, bytes);
                check(detail::StringAccess::filled<S>(n, [&](CharT* chars) { std::copy(expect.begin(), expect.end(), chars); }), expect, bytes);
            }
            previous = most;
        }
        auto past = text(previous + 1, 0);
        check(S(std::basic_string_view<CharT>(past)), past, 0);
        check(detail::StringAccess::filled<S>(past.size(), [&](CharT* chars) { std::copy(past.begin(), past.end(), chars); }), past, 0);
    }
}

TEST(String_Tests, EverySizeClassOfEveryCharacterType) {
    (void)make_tracked<int>();   // the heap made before the threads race (thread.cpp: ThreadsNumberANewTypeAtOnce)
    constexpr int Threads = 4;
    std::latch go(Threads);
    std::vector<std::thread> workers;
    for (int t = 0; t < Threads; ++t) {
        workers.emplace_back([&] {
            go.arrive_and_wait();
            every_string_class<char32_t>();
            every_string_class<char16_t>();
            every_string_class<wchar_t>();
            every_string_class<char8_t>();
            every_string_class<char>();
        });
    }
    for (auto& w : workers) {
        w.join();
    }
}

// An empty separator splits into the characters, as Go's strings.Split(s,
// ""): a code point a piece, never a part of one
TEST(String_Tests, SplitByNothingGivesTheCodePoints) {
    auto collect = [](auto&& pieces) {
        std::vector<std::string> out;
        for (auto piece : pieces) {
            out.emplace_back(piece.data(), piece.size());
        }
        return out;
    };
    EXPECT_EQ(collect(string("żół").split("")), (std::vector<std::string>{"ż", "ó", "ł"}));
    EXPECT_EQ(collect(string("ża😀").split("")), (std::vector<std::string>{"ż", "a", "😀"}));
    EXPECT_EQ(collect(string("żół").split("", 2)), (std::vector<std::string>{"ż", "ół"}));
    std::vector<size_t> sizes;
    for (auto piece : u16string(u"a😀b").split(u"")) {
        sizes.push_back(piece.size());
    }
    EXPECT_EQ(sizes, (std::vector<size_t>{1, 2, 1}));
}

// number_error is a constant expression whole, its readers as well as its
// constructor (the constructor was constexpr and why, offset and code not)
TEST(String_Tests, NumberErrorReadsInConstantExpressions) {
    using reason = sgcl::number_error::reason;
    constexpr sgcl::number_error trailing(reason::trailing, 3);
    static_assert(trailing.why() == reason::trailing);
    static_assert(trailing.offset() == 3);
    static_assert(trailing.code() == std::errc::invalid_argument);
    static_assert(sgcl::number_error(reason::out_of_range, 0).code() == std::errc::result_out_of_range);
    static_assert(sgcl::number_error(reason::empty, 0).code() == std::errc::invalid_argument);
    static_assert(sgcl::number_error(reason::not_a_number, SIZE_MAX).offset() == SIZE_MAX);   // the largest offset
    static_assert(trailing == sgcl::number_error(reason::trailing, 3));
    static_assert(!(trailing == sgcl::number_error(reason::trailing, 4)));
    EXPECT_EQ(trailing.message(), "more after the number");
}
