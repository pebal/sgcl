//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The text form of concurrent after the string_view migration (DESIGN 962,
// 963), checked at compile time in both directions (RULES 7 "Compile-time
// properties"): the error keeps its message (const string&, explicit)
#include <tests/types.h>
#include <sgcl/concurrent/error.h>

#include <cstddef>
#include <string>
#include <string_view>
#include <type_traits>

namespace {
    namespace concurrent = sgcl::concurrent;
    using sgcl::slice;
    using sgcl::string_slice;
    using sgcl::string;

    struct Built : sgcl::mixin::text<Built> {
        using families = sgcl::families<sgcl::family::text>;
        string as_string() const {
            return string("built");
        }
    };

    static_assert(std::is_constructible_v<concurrent::error, string> && std::is_constructible_v<concurrent::error, const char (&)[4]>);
    static_assert(std::is_constructible_v<concurrent::error, std::string>);
    // a view is copied only where the call spells it (DESIGN 985)
    static_assert(!std::is_constructible_v<concurrent::error, std::string_view>);
    static_assert(requires(std::string_view v) { concurrent::error(string(v)); });
    static_assert(std::is_constructible_v<concurrent::error, string_slice> && std::is_constructible_v<concurrent::error, Built>);
    static_assert(!std::is_convertible_v<string, concurrent::error>);
    static_assert(!std::is_constructible_v<concurrent::error, std::nullptr_t> && !std::is_constructible_v<concurrent::error, int>);
}

// The error keeps the caller's string itself: one word, no copy
TEST(ConcurrentStringForms_Tests, TheMessageIsTheCallersString) {
    const string m("the queue is closed");
    const concurrent::error e(m, 3);
    EXPECT_EQ(e.message().data(), m.data());
    EXPECT_EQ(e.offset(), 3u);
    EXPECT_EQ(concurrent::error(std::string("x")).message(), string("x"));
}
