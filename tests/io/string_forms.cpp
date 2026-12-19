//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The text forms of io after the string_view migration (DESIGN 962, 963):
// a function that only reads a text takes string_view, one that keeps it
// takes const string& (DESIGN 962 as amended), both checked at compile time
// in both directions
// (RULES 7 "Compile-time properties"): what each form takes and what it
// refuses
#include <tests/types.h>
#include <tests/common/temp_dir.h>

#include <sgcl/io/error.h>
#include <sgcl/io/exec.h>
#include <sgcl/io/file.h>
#include <sgcl/io/flags.h>
#include <sgcl/io/fs.h>
#include <sgcl/io/glob.h>
#include <sgcl/io/os.h>
#include <sgcl/io/path.h>
#include <sgcl/io/stream.h>

#include <cstddef>
#include <ranges>
#include <string>
#include <string_view>

namespace {
    namespace io = sgcl::io;
    using sgcl::byte;
    using sgcl::slice;
    using sgcl::span;
    using sgcl::string;
    using sgcl::string_slice;
    using sgcl::vector;

    // A text built on each call (a document node's shape): no view of its
    // own, so a read-only parameter refuses it and the call writes
    // .as_string(); a keeping one takes it through string's constructor
    struct Built : sgcl::mixin::text<Built> {
        using families = sgcl::families<sgcl::family::text>;
        string as_string() const {
            return string("built");
        }
    };

    // A text of the family with an as_slice() of its own: it converts to a
    // string and to a slice alike, so a call of a pair spells .as_slice()
    struct OwnSlice : sgcl::mixin::text<OwnSlice> {
        using families = sgcl::families<sgcl::family::text>;
        string text = string("a/own.txt");
        string_slice as_slice() const noexcept {
            return text.as_slice();
        }
    };

    // --- read only: string_view (io::stat, path::match)
    template<class T>
    concept StatTakes = requires(const T& t) { io::stat(t); };
    template<class T>
    concept MatchTakes = requires(const T& t) { io::path::match(t, t); };

    static_assert(StatTakes<string> && StatTakes<string_slice> && StatTakes<const char*> && StatTakes<char[4]>);
    static_assert(StatTakes<std::string> && StatTakes<std::string_view>);
    static_assert(!StatTakes<int> && !StatTakes<Built> && !StatTakes<vector<byte>>);
    static_assert(MatchTakes<string> && MatchTakes<const char*> && !MatchTakes<Built>);

    // --- a piece of the text: the pair f(const string&), f(const
    // string_slice&), the result a string_slice (path::base, ext, stem;
    // DESIGN 978). Every text reaches one of the two: a string and a slice
    // their own form, a literal, a std::string and a text built per call
    // the string form (a string made at the call), a view neither (its copy
    // spelled, string(v), DESIGN 985); a family object with its own
    // as_slice() is ambiguous and spells x.as_slice()
    template<class T>
    concept BaseTakes = requires(const T& t) { { io::path::base(t) } -> std::same_as<string_slice>; };
    template<class T>
    concept ExtTakes = requires(const T& t) { { io::path::ext(t) } -> std::same_as<string_slice>; };
    template<class T>
    concept StemTakes = requires(const T& t) { { io::path::stem(t) } -> std::same_as<string_slice>; };
    template<class T>
    concept PieceTakes = BaseTakes<T> && ExtTakes<T> && StemTakes<T>;
    template<class T>
    concept PieceRefuses = !requires(const T& t) { io::path::base(t); } && !requires(const T& t) { io::path::ext(t); }
                        && !requires(const T& t) { io::path::stem(t); };

    static_assert(PieceTakes<string> && PieceTakes<string_slice> && PieceTakes<char[6]> && PieceTakes<const char*>);
    static_assert(PieceTakes<std::string>);
    static_assert(PieceRefuses<std::string_view>);
    static_assert(requires(std::string_view v) { { io::path::ext(string(v)) } -> std::same_as<string_slice>; });
    static_assert(PieceTakes<Built>, "a text with as_string() alone: the string form, through string's constructor");
    static_assert(PieceRefuses<OwnSlice>, "a family object with its own as_slice() converts to both: ambiguous");
    static_assert(requires(const OwnSlice& x) { { io::path::ext(x.as_slice()) } -> std::same_as<string_slice>; });
    static_assert(PieceRefuses<int> && PieceRefuses<std::nullptr_t> && PieceRefuses<double> && PieceRefuses<vector<byte>>);

    // --- kept: const string& (io::open keeps the path in the file's
    // state, io::error its op and path), a string made at the call from
    // any other text but a view, whose copy the call spells (DESIGN 985)
    template<class T>
    concept OpenTakes = requires(const T& t) { io::open(t); };
    template<class T>
    concept ErrorTakes = requires(const T& t) { io::error(io::errc::closed, t, t); };

    static_assert(OpenTakes<string> && OpenTakes<string_slice> && OpenTakes<const char*> && OpenTakes<std::string>);
    static_assert(!OpenTakes<std::string_view>, "a std::string_view is copied into a string only where the call spells it (DESIGN 985)");
    static_assert(requires(std::string_view v) { io::open(string(v)); });
    static_assert(OpenTakes<Built>, "a text of the family: string's constructor from it");
    static_assert(!OpenTakes<std::nullptr_t> && !OpenTakes<int> && !OpenTakes<vector<byte>>);
    static_assert(ErrorTakes<string> && ErrorTakes<const char*> && !ErrorTakes<std::string_view> && !ErrorTakes<int>);
    static_assert(requires(std::string_view v) { io::error(io::errc::closed, string(v), string(v)); });

    // --- a text beside bytes: the synchronous forms a view beside a span
    // (no template), the asynchronous ones a const string& beside a slice,
    // a text slice and the literals through the TextArgument template
    template<class T>
    concept WriteTakes = requires(const T& t) { io::write_file("p", t); };
    template<class T>
    concept AsyncWriteTakes = requires(const T& t) { io::async_write_file("p", t); };
    template<class T>
    concept AppendTakes = requires(const T& t) { io::append_file(string("p"), t); };

    static_assert(WriteTakes<string> && WriteTakes<string_slice> && WriteTakes<char[3]> && WriteTakes<const char*>);
    static_assert(WriteTakes<std::string> && WriteTakes<std::string_view>);
    static_assert(WriteTakes<vector<byte>> && WriteTakes<slice<const byte>> && WriteTakes<span<const byte>>);
    static_assert(!WriteTakes<int> && !WriteTakes<Built>);
    static_assert(AsyncWriteTakes<string> && AsyncWriteTakes<string_slice> && AsyncWriteTakes<char[3]>);
    static_assert(AsyncWriteTakes<std::string> && AsyncWriteTakes<std::string_view>);
    static_assert(AsyncWriteTakes<vector<byte>> && AsyncWriteTakes<slice<const byte>>);
    static_assert(!AsyncWriteTakes<int>);
    static_assert(AppendTakes<string> && AppendTakes<char[3]> && AppendTakes<vector<byte>> && !AppendTakes<int>);

    // --- path::join: every argument read where it lies
    template<class A, class B>
    concept JoinTakes = requires(const A& a, const B& b) { io::path::join(a, b); };

    static_assert(JoinTakes<string, string> && JoinTakes<const char*, string> && JoinTakes<std::string, string_slice>);
    static_assert(JoinTakes<string, std::string_view>);
    static_assert(!JoinTakes<string, Built> && !JoinTakes<Built, string> && !JoinTakes<string, int>);
    // a null pointer is no text: refused at compile time, as the base's
    // string(rest) refused it (a string_view would take it, C++20)
    static_assert(!JoinTakes<string, std::nullptr_t> && !JoinTakes<const char*, std::nullptr_t>);
    // noexcept as the parts' conversions to a view are (RULES 4 noexcept)
    struct ThrowingView {
        operator std::string_view() const { return "x"; }
    };
    static_assert(noexcept(io::path::join(std::declval<std::string_view>(), std::declval<const string&>())));
    static_assert(JoinTakes<string, ThrowingView> && !noexcept(io::path::join(std::declval<std::string_view>(), std::declval<const ThrowingView&>())));

    // --- a constructor that reads a text: io::buffer, explicit; nullptr and
    // the literal 0, which a string_view would take in C++20, refused
    static_assert(std::is_constructible_v<io::buffer, string> && std::is_constructible_v<io::buffer, const char (&)[3]>);
    static_assert(std::is_constructible_v<io::buffer, std::string> && std::is_constructible_v<io::buffer, span<const byte>>);
    static_assert(!std::is_convertible_v<const char (&)[3], io::buffer>);
    static_assert(!std::is_constructible_v<io::buffer, std::nullptr_t>);
    template<class T>
    concept BufferOfZero = requires { T(0); };
    static_assert(!BufferOfZero<io::buffer>);

    // --- the literal constructor of glob_pattern keeps its text (a string):
    // nullptr and 0 refused by string's own deleted constructor
    static_assert(std::is_constructible_v<io::glob_pattern, const char (&)[5]> && std::is_constructible_v<io::glob_pattern, string>);
    static_assert(!std::is_constructible_v<io::glob_pattern, std::nullptr_t>);
    static_assert(!BufferOfZero<io::glob_pattern>);
    static_assert(!std::is_convertible_v<const char (&)[5], io::glob_pattern>);

    // --- kept by the program's command line: flags and command
    static_assert(std::is_constructible_v<io::flags, const char (&)[5]> && std::is_constructible_v<io::flags, string>);
    static_assert(!std::is_constructible_v<io::flags, std::nullptr_t>);
    static_assert(std::is_constructible_v<io::command, const char (&)[3]> && std::is_constructible_v<io::command, string, vector<string>>);
}

// A string given to a keeping form is kept as the same object: one word,
// no copy of its characters
TEST(IoStringForms_Tests, AKeptStringIsTheSameObject) {
    sgcl_test::TempDir dir("string-forms");
    const string path(io::path::join(dir.str(), "kept.txt"));
    ASSERT_TRUE(io::write_file(path, std::string_view("abc")));
    auto f = io::open(path);
    ASSERT_TRUE(f);
    EXPECT_EQ(f->path().data(), path.data());   // the file keeps the caller's string itself
    ASSERT_TRUE(f->close());
}

// A read-only form reads every kind of text where it lies, with the same
// answer
TEST(IoStringForms_Tests, EveryKindOfTextReadsTheSame) {
    const string s("a/b.txt");
    const std::string std_s("a/b.txt");
    const string_slice piece = string("xa/b.txt").substr(1);
    EXPECT_EQ(io::path::base(s).as_string_view(), "b.txt");
    EXPECT_EQ(io::path::base("a/b.txt").as_string_view(), "b.txt");
    EXPECT_EQ(io::path::base(std_s).as_string_view(), "b.txt");
    EXPECT_EQ(io::path::base(string(std::string_view(std_s))).as_string_view(), "b.txt");
    EXPECT_EQ(io::path::base(piece).as_string_view(), "b.txt");
    EXPECT_EQ(io::path::base(Built()).as_string_view(), "built");
    EXPECT_EQ(io::path::join("a", s, std_s, piece), string("a/a/b.txt/a/b.txt/a/b.txt"));
}

// The pair's result is a piece of its argument's owner: the string and the
// slice forms point into the text given, with its owner; an empty result
// holds none
TEST(IoStringForms_Tests, APieceIsTheArgumentsOwn) {
    const string s("logs/app.tar.gz");
    const auto owner = s.as_slice().owner();
    const string_slice e = io::path::ext(s);
    EXPECT_EQ(e.as_string_view(), ".gz");
    EXPECT_EQ(e.data(), s.data() + 12);
    EXPECT_TRUE(e.owner() == owner);
    const string_slice b = io::path::base(s);
    EXPECT_EQ(b.as_string_view(), "app.tar.gz");
    EXPECT_EQ(b.data(), s.data() + 5);
    EXPECT_TRUE(b.owner() == owner);
    const string_slice t = io::path::stem(s);
    EXPECT_EQ(t.as_string_view(), "app.tar");
    EXPECT_EQ(t.data(), s.data() + 5);
    EXPECT_TRUE(t.owner() == owner);

    // the slice form: a piece of another string, the same owner
    const string whole("x/logs/app.tar.gz");
    const string_slice piece = whole.substr(2);
    EXPECT_EQ(io::path::ext(piece).data(), whole.data() + 14);
    EXPECT_TRUE(io::path::ext(piece).owner() == piece.owner());
    EXPECT_EQ(io::path::base(piece).data(), whole.data() + 7);
    EXPECT_EQ(io::path::stem(piece).as_string_view(), "app.tar");

    // the whole, the first byte's "/", the empty
    const string name("name");
    EXPECT_EQ(io::path::base(name).data(), name.data());
    EXPECT_EQ(io::path::base(name).size(), name.size());
    const string slashes("///");
    EXPECT_EQ(io::path::base(slashes).data(), slashes.data());
    EXPECT_EQ(io::path::base(slashes).as_string_view(), "/");
    EXPECT_EQ(io::path::base(string("a/b/")).as_string_view(), "b");
    EXPECT_TRUE(io::path::ext(name).empty());
    EXPECT_FALSE(io::path::ext(name).owner());
    EXPECT_FALSE(io::path::base(string()).owner());
    EXPECT_FALSE(io::path::stem(string(".bashrc")).owner());
    EXPECT_EQ(io::path::stem(name).data(), name.data());

    // a family object with its own as_slice(): spelled at the call, a piece of its text
    const OwnSlice own;
    EXPECT_EQ(io::path::ext(own.as_slice()).data(), own.text.data() + 5);
}

// A literal, a std::string and a view (spelled string(v)) become a string at
// the call, which the result holds: the piece outlives the argument and a
// collection
TEST(IoStringForms_Tests, APieceOfATextMadeAtTheCallOutlivesIt) {
    string_slice from_literal, from_std, from_view, from_built;
    const char* std_chars = nullptr;
    {
        const std::string std_s("dir/report.pdf");
        std_chars = std_s.data();
        from_literal = io::path::ext("dir/report.pdf");
        from_std = io::path::base(std_s);
        from_view = io::path::stem(string(std::string_view(std_s)));
        from_built = io::path::base(Built());
        EXPECT_FALSE(from_std.data() >= std_chars && from_std.data() < std_chars + std_s.size());   // not into the std::string
    }
    sgcl::collector::force_collect(true);
    EXPECT_TRUE(from_literal.owner() && from_std.owner() && from_view.owner() && from_built.owner());
    EXPECT_EQ(from_literal.as_string_view(), ".pdf");
    EXPECT_EQ(from_std.as_string_view(), "report.pdf");
    EXPECT_EQ(from_view.as_string_view(), "report");
    EXPECT_EQ(from_built.as_string_view(), "built");

    // the string and slice forms: the argument dropped, the piece holds its owner
    string_slice kept;
    {
        string s("a/kept.txt");
        kept = io::path::ext(s.substr(0));
        s = string();
    }
    sgcl::collector::force_collect(true);
    EXPECT_EQ(kept.as_string_view(), ".txt");
}

// join made once at its size and cleaned where it lies: the same text as
// clean of the parts joined, at two and five parts, with what clean
// resolves (Go's filepath.Join gives these)
TEST(IoStringForms_Tests, JoinIsCleanOfThePartsJoined) {
    EXPECT_EQ(io::path::join("a", "b"), string("a/b"));
    EXPECT_EQ(io::path::join("a/", "/b/"), string("a/b"));
    EXPECT_EQ(io::path::join("a", ".."), string("."));
    EXPECT_EQ(io::path::join("/", "..", "a"), string("/a"));
    EXPECT_EQ(io::path::join("..", "..", "a", ".", "b"), string("../../a/b"));
    EXPECT_EQ(io::path::join("", ""), string());
    EXPECT_EQ(io::path::join("", "a"), string("a"));
    EXPECT_EQ(io::path::join("a", "b/../../.."), string(".."));
    EXPECT_EQ(io::path::join("usr", "local", "lib", "sgcl", "x.a"), string("usr/local/lib/sgcl/x.a"));
    const vector<string> parts{string("a"), string(""), string("b/./c"), string("..")};
    EXPECT_EQ(io::path::join(parts), string("a/b"));
    EXPECT_EQ(io::path::join({string("/"), string("x")}), string("/x"));
    // a clean result has no room left over: its size is what was written
    const string j = io::path::join("aa", "bb/../cc");
    EXPECT_EQ(j, string("aa/cc"));
    EXPECT_EQ(io::path::clean(string("a//b/./c/..")), string("a/b"));
    EXPECT_EQ(io::path::clean(string("/../x")), string("/x"));
    EXPECT_EQ(io::path::clean(string("")), string("."));
}

// A char array without a NUL is read to its end, never past it: the array
// form of io::buffer's constructor (RULES 4, DESIGN 980)
TEST(IoStringForms_Tests, ABufferOfACharArrayStopsAtItsEnd) {
    struct {
        char a[3];
        char after[4];
    } s{{'a', 'b', 'c'}, {'x', 'y', 'z', 0}};
    const io::buffer full(s.a);
    EXPECT_EQ(full.size(), 3u);
    EXPECT_EQ(full.text(), string("abc"));
    char with_nul[5] = {'a', 'b', 0, 'd', 'e'};
    EXPECT_EQ(io::buffer(with_nul).size(), 2u);
    EXPECT_EQ(io::buffer("abc").size(), 3u);
    const char* p = "abcd";
    EXPECT_EQ(io::buffer(p).size(), 4u);   // a pointer: to its NUL, through the view
}

// join over a range that makes its strings when read (a views::transform)
// reads each once: the gathering walk, not the measured one, which would
// read twice (D3 of the review)
TEST(IoStringForms_Tests, JoinReadsAViewThatMakesItsStringsOnce) {
    const vector<int> ids{1, 2, 3};
    int calls = 0;
    auto part = [&calls](int i) {
        ++calls;
        return string(i == 1 ? "a" : i == 2 ? "b/.." : "c");
    };
    const auto parts = ids | std::views::transform(part);
    EXPECT_EQ(io::path::join(parts), string("a/c"));
    EXPECT_EQ(calls, 3);
    const vector<string> held{string("a"), string("b/.."), string("c")};
    EXPECT_EQ(io::path::join(held), io::path::join(parts));
}

namespace {
    // A range holding its strings whose second walk gives longer ones (it
    // breaks the equality a range promises): join's measured walk is cut at
    // the size the first walk measured, never written past it
    struct Growing {
        vector<string>* parts;
        mutable int walks = 0;
        const string* begin() const {
            if (++walks == 2) {
                for (auto& p : *parts) {
                    p = p + p;
                }
            }
            return parts->data();
        }
        const string* end() const {
            return parts->data() + parts->size();
        }
    };
}

TEST(IoStringForms_Tests, JoinCutsASecondWalkAtTheMeasuredSize) {
    vector<string> parts{string("a"), string("b")};
    const Growing g{&parts};
    static_assert(std::ranges::forward_range<const Growing>);
    const string j = io::path::join(g);
    EXPECT_EQ(g.walks, 2);                      // measured, then written
    EXPECT_EQ(j, string("aa"));                 // "aa/" of the 3 measured bytes, cleaned
    EXPECT_LE(j.size(), 3u);
}
