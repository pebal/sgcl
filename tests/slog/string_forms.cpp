//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The text forms of slog after the string_view migration (DESIGN 962, 963),
// checked at compile time in both directions (RULES 7 "Compile-time
// properties"): a message reads every kind of text where it lies, an
// attribute's key is read and copied into the attribute's own storage, the
// handlers' opens keep their path or name (const string&)
#include <tests/types.h>

#include <sgcl/io/stream.h>
#include <sgcl/slog/audit.h>
#include <sgcl/slog/logger.h>
#include <sgcl/slog/record.h>
#include <sgcl/slog/rotating_file.h>
#include <sgcl/slog/syslog.h>

#include <cstddef>
#include <string>
#include <string_view>
#include <type_traits>

namespace {
    namespace slog = sgcl::slog;
    using sgcl::slice;
    using sgcl::string_slice;
    using sgcl::string;

    // A text built on each call: no view of its own, so a read-only
    // parameter refuses it (the call writes .as_string()), a keeping one
    // takes it through string's constructor
    struct Built : sgcl::mixin::text<Built> {
        using families = sgcl::families<sgcl::family::text>;
        string as_string() const {
            return string("built");
        }
    };

    // --- a message: every text, read where it lies
    static_assert(std::is_convertible_v<const char (&)[4], slog::message> && std::is_convertible_v<const char*, slog::message>);
    static_assert(std::is_convertible_v<string, slog::message> && std::is_convertible_v<string_slice, slog::message>);
    static_assert(std::is_convertible_v<std::string, slog::message> && std::is_convertible_v<std::string_view, slog::message>);
    static_assert(!std::is_convertible_v<std::nullptr_t, slog::message> && !std::is_convertible_v<int, slog::message>);
    static_assert(!std::is_convertible_v<Built, slog::message>);
    // noexcept as the text's conversion to a view is (RULES 4 noexcept)
    struct ThrowingView {
        operator std::string_view() const { return "x"; }
    };
    static_assert(std::is_nothrow_constructible_v<slog::message, const string&>);
    static_assert(std::is_constructible_v<slog::message, const ThrowingView&> && !std::is_nothrow_constructible_v<slog::message, const ThrowingView&>);

    // --- an attribute's key: read, copied into the attribute's arena
    static_assert(std::is_constructible_v<slog::attr, const char (&)[2], int> && std::is_constructible_v<slog::attr, string, int>);
    static_assert(std::is_constructible_v<slog::attr, std::string, int> && std::is_constructible_v<slog::attr, std::string_view, int>);
    static_assert(std::is_constructible_v<slog::attr, string_slice, int>);
    static_assert(!std::is_constructible_v<slog::attr, Built, int> && !std::is_constructible_v<slog::attr, int, int>);
    // a key from nullptr or the literal 0 refused (a string_view would
    // take both in C++20), a literal and a string taken
    template<class V>
    concept AttrOfZero = requires(const V& v) { slog::attr(0, v); };
    template<class V>
    concept AttrOfNull = requires(const V& v) { slog::attr(nullptr, v); };
    template<class V>
    concept AttrOfLiteral = requires(const V& v) { slog::attr("k", v); slog::attr(string("k"), v); };
    static_assert(!AttrOfZero<int> && !AttrOfNull<int> && AttrOfLiteral<int>);

    // --- kept (const string&): the rotating file's path, journald's identifier
    template<class T>
    concept RotatingTakes = requires(const T& t) { slog::rotating_file::open(t); };
    template<class T>
    concept JournaldTakes = requires(const T& t) { slog::journald::open(t); };

    static_assert(RotatingTakes<string> && RotatingTakes<const char*> && RotatingTakes<std::string>);
    // a view is copied only where the call spells it (DESIGN 985)
    static_assert(!RotatingTakes<std::string_view> && requires(std::string_view v) { slog::rotating_file::open(string(v)); });
    static_assert(RotatingTakes<string_slice> && RotatingTakes<Built>);
    static_assert(!RotatingTakes<int> && !RotatingTakes<std::nullptr_t>);
    static_assert(JournaldTakes<string> && JournaldTakes<const char*> && !JournaldTakes<int>);

    // --- kept (const string&): a logger's group name (copied into the
    // logger's context; a const char* until DESIGN 1005)
    template<class T>
    concept GroupTakes = requires(const slog::logger& l, const T& t) { l.group(t); };

    static_assert(GroupTakes<string> && GroupTakes<const char*> && GroupTakes<std::string> && GroupTakes<const char (&)[2]>);
    static_assert(!GroupTakes<std::string_view> && requires(const slog::logger& l, std::string_view v) { l.group(string(v)); });
    static_assert(GroupTakes<string_slice> && GroupTakes<Built>);
    static_assert(!GroupTakes<int> && !GroupTakes<std::nullptr_t>);
}

// A message of every kind of text reads the same characters, where they lie
TEST(SlogStringForms_Tests, AMessageReadsWhereTheTextLies) {
    const string s("hello");
    const std::string std_s("hello");
    const string_slice piece = s.substr(1, 3);
    const slog::message a(s), b(std_s), c(piece), d{std::string_view(std_s)}, e("hello");
    EXPECT_EQ(a.text().data(), s.data());
    EXPECT_EQ(b.text().data(), std_s.data());
    EXPECT_EQ(c.text().data(), s.data() + 1);
    EXPECT_EQ(c.text(), "ell");
    EXPECT_EQ(d.text().data(), std_s.data());
    EXPECT_EQ(e.text(), "hello");
}

// An attribute's key outlives the text it was made from
TEST(SlogStringForms_Tests, AnAttributesKeyIsItsOwn) {
    std::string key("user");
    const slog::attr a(key, 7);
    key.assign("xxxx");
    EXPECT_EQ(a.key(), "user");
}

// A group's name of every kind of text: the same group (module review D7,
// DESIGN 1005)
TEST(SlogStringForms_Tests, AGroupNameOfEveryKind) {
    io::buffer out;
    slog::logger log(out);
    const string s("req");
    const std::string std_s("req");
    const string wrapped("<req>");
    log.group("req").info("m", "k", 1);
    log.group(s).info("m", "k", 1);
    log.group(std_s).info("m", "k", 1);
    log.group(wrapped.substr(1, 3)).info("m", "k", 1);
    log.group(string(std::string_view(std_s))).info("m", "k", 1);
    const string t = out.text();
    const std::string all(t.data(), t.size());
    size_t n = 0;
    for (size_t at = all.find("req.k=1"); at != std::string::npos; at = all.find("req.k=1", at + 1)) {
        ++n;
    }
    EXPECT_EQ(n, 5u) << all;
}
