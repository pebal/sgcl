//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The text forms of sim after the string_view migration (DESIGN 962, 963),
// checked at compile time in both directions (RULES 7 "Compile-time
// properties"): a machine keeps its name and sometimes its property's name
// (const string&: a std::string_view only as the copy the call spells,
// string(v), DESIGN 985; sometimes took a string_view it kept until DESIGN
// 1005), check reads its signature (string_view)
#include <tests/types.h>
#include <sgcl/async.h>
#include <sgcl/sim.h>
#include <tests/sim/sim_test.h>

#include <cstddef>
#include <string>
#include <string_view>

namespace {
    namespace async = sgcl::async;
    namespace sim = sgcl::sim;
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
    concept MachineTakes = requires(sim::world& w, const T& t) { w.add_machine(t); };
    template<class T>
    concept MachineTakesCopyOf = requires(sim::world& w, const T& t) { w.add_machine(string(t)); };
    template<class T>
    concept CheckTakes = requires(const sim::world& w, const T& t) { w.check(true, t); };
    template<class T>
    concept SometimesTakes = requires(const sim::world& w, const T& t) { w.sometimes(true, t); };
    template<class T>
    concept SometimesTakesCopyOf = requires(const sim::world& w, const T& t) { w.sometimes(true, string(t)); };

    static_assert(MachineTakes<string> && MachineTakes<const char*> && MachineTakes<std::string>);
    static_assert(!MachineTakes<std::string_view> && MachineTakesCopyOf<std::string_view>);
    static_assert(MachineTakes<string_slice> && MachineTakes<Built>);
    static_assert(!MachineTakes<int> && !MachineTakes<std::nullptr_t>);
    static_assert(CheckTakes<string> && CheckTakes<const char*> && CheckTakes<std::string> && CheckTakes<std::string_view>);
    static_assert(CheckTakes<string_slice>);
    static_assert(!CheckTakes<Built> && !CheckTakes<int>);
    static_assert(SometimesTakes<string> && SometimesTakes<const char*> && SometimesTakes<std::string>);
    static_assert(!SometimesTakes<std::string_view> && SometimesTakesCopyOf<std::string_view>);
    static_assert(SometimesTakes<string_slice> && SometimesTakes<Built>);
    static_assert(!SometimesTakes<int> && !SometimesTakes<std::nullptr_t>);
}

// A machine's name kept from every kind of text; a check's signature read
// from every kind
TEST(SimStringForms_Tests, EveryKindOfText) {
    auto r = sim::run(1, [](sim::world w) -> async::task<> {
        const std::string std_name("db");
        auto db = w.add_machine(std_name);
        w.check(db.name() == string("db"), std::string("a std::string kept"));
        const string web_name("web");
        auto web = w.add_machine(web_name);
        w.check(web.name().data() == web_name.data(), "a string kept as the same object");
        const string wrapped("<cache>");
        auto cache = w.add_machine(wrapped.substr(1, 5));
        w.check(cache.name() == string("cache"), wrapped.substr(1, 5));
        w.sometimes(true, "a literal");
        w.sometimes(true, web_name);
        w.sometimes(true, std::string("a std::string"));
        w.sometimes(true, wrapped.substr(1, 5));
        w.sometimes(true, string(std::string_view("a view")));
        co_return;
    }, sim_test::quiet());
    EXPECT_TRUE(r) << r.error().message();
}
