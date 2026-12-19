//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The text forms of async after the string_view migration (DESIGN 962, 963),
// checked at compile time in both directions (RULES 7 "Compile-time
// properties"): singleflight's run keeps its key for the call in flight
// (const string&), forget reads it (string_view); a supervisor_error keeps
// its child's name and its error's text (const string&; by value until
// DESIGN 1005)
#include <tests/types.h>
#include <sgcl/async/singleflight.h>
#include <sgcl/async/supervisor.h>

#include <cstddef>
#include <string>
#include <string_view>

namespace {
    namespace async = sgcl::async;
    using sgcl::slice;
    using sgcl::string_slice;
    using sgcl::string;

    // A text built on each call: no view of its own
    struct Built : sgcl::mixin::text<Built> {
        using families = sgcl::families<sgcl::family::text>;
        string as_string() const {
            return string("built");
        }
    };

    template<class T>
    concept RunTakes = requires(const async::singleflight& f, const T& t) { f.run(t, [] { return 1; }); };
    template<class T>
    concept ForgetTakes = requires(const async::singleflight& f, const T& t) { f.forget(t); };

    static_assert(RunTakes<string> && RunTakes<const char*> && RunTakes<std::string>);
    // a view is copied only where the call spells it (DESIGN 985)
    static_assert(!RunTakes<std::string_view>);
    static_assert(requires(const async::singleflight& f, std::string_view v) { f.run(string(v), [] { return 1; }); });
    static_assert(RunTakes<string_slice> && RunTakes<Built>);
    static_assert(!RunTakes<int> && !RunTakes<std::nullptr_t>);
    static_assert(ForgetTakes<string> && ForgetTakes<const char*> && ForgetTakes<std::string> && ForgetTakes<std::string_view>);
    static_assert(ForgetTakes<string_slice>);
    static_assert(!ForgetTakes<Built> && !ForgetTakes<int>);

    template<class T>
    concept ErrorTakes = requires(const T& t) { async::supervisor_error(t, t, 1, sgcl::duration::zero()); };

    static_assert(ErrorTakes<string> && ErrorTakes<const char*> && ErrorTakes<std::string>);
    static_assert(!ErrorTakes<std::string_view>);
    static_assert(requires(std::string_view v) { async::supervisor_error(string(v), string(v), 1, sgcl::duration::zero()); });
    static_assert(ErrorTakes<string_slice> && ErrorTakes<Built>);
    static_assert(!ErrorTakes<int> && !ErrorTakes<std::nullptr_t>);
}

// A supervisor_error keeps its texts from every kind: a string as the same
// object, the others copied
TEST(AsyncStringForms_Tests, ASupervisorErrorKeepsItsTexts) {
    const string child("worker");
    const async::supervisor_error a(child, "boom", 3, sgcl::duration::zero());
    EXPECT_EQ(a.child().data(), child.data());
    EXPECT_EQ(a.error(), string("boom"));
    const std::string std_child("worker");
    const string wrapped("<boom>");
    const async::supervisor_error b(std_child, wrapped.substr(1, 4), 3, sgcl::duration::zero());
    EXPECT_EQ(b.child(), child);
    EXPECT_EQ(b.error(), string("boom"));
    EXPECT_EQ(a.message(), b.message());
}

// A key given as any kind of text finds the same call: run from a
// std::string, forgotten by a view, run again from a piece of a string
TEST(AsyncStringForms_Tests, AKeyOfEveryKind) {
    async::singleflight flights;
    const std::string key("k");
    EXPECT_EQ(flights.run(key, [] { return 1; }).wait(), 1);
    flights.forget(std::string_view(key));
    const string wrapped("<k>");
    EXPECT_EQ(flights.run(wrapped.substr(1, 1), [] { return 2; }).wait(), 2);
    flights.forget(wrapped.substr(1, 1));
}
