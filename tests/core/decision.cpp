//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// decision<T> (DESIGN 534 suppl. 1): what a hook decided about its subject.
// The factories and the defaults, the named form of an aggregate, the
// in-place specialization decision<void>, the noexcept of each factory as
// T's construction makes it, and the strings and the value kept alive by
// the collector where a decision lives on a stack or in a managed object.
#include <tests/types.h>

#include <stdexcept>
#include <type_traits>

namespace {
    struct ThrowingDefault {
        ThrowingDefault() noexcept(false) {
        }
    };

    struct Holder {
        decision<vector<string>> d;
    };

    SGCL_NOINLINE tracked_ptr<Holder> make_holder() {
        tracked_ptr h = make_tracked<Holder>();
        vector<string> targets;
        for (int i = 0; i < 100; ++i) {
            targets.push_back(string::concat("user", std::to_string(i), "@example.com"));
        }
        h->d = decision<vector<string>>::replace(std::move(targets));
        h->d.rule = string::concat("aliases", "-v2");
        return h;
    }
}

TEST(Decision_Tests, TheDefaultIsAllowWithNothingElse) {
    decision<int> d;
    EXPECT_EQ(d.verdict, verdict::allow);
    EXPECT_EQ(d.value, 0);
    EXPECT_TRUE(d.reason.empty());
    EXPECT_EQ(d.code, 0);
    EXPECT_TRUE(d.rule.empty());

    decision<> v;
    static_assert(std::is_same_v<decltype(v), decision<void>>);
    EXPECT_EQ(v.verdict, verdict::allow);
    EXPECT_TRUE(v.reason.empty());
    EXPECT_EQ(v.code, 0);
    EXPECT_TRUE(v.rule.empty());
}

TEST(Decision_Tests, TheFactories) {
    auto a = decision<string>::allow();
    EXPECT_EQ(a.verdict, verdict::allow);
    EXPECT_TRUE(a.value.empty());

    auto d = decision<string>::deny("no such user", 550);
    EXPECT_EQ(d.verdict, verdict::deny);
    EXPECT_EQ(d.reason, "no such user");
    EXPECT_EQ(d.code, 550);
    EXPECT_TRUE(d.value.empty());

    auto d0 = decision<string>::deny("refused");
    EXPECT_EQ(d0.code, 0);   // the hook's default

    auto r = decision<string>::replace("/srv/home/alice");
    EXPECT_EQ(r.verdict, verdict::replace);
    EXPECT_EQ(r.value, "/srv/home/alice");
    EXPECT_TRUE(r.reason.empty());
    EXPECT_EQ(r.code, 0);

    auto va = decision<void>::allow();
    auto vd = decision<void>::deny("forbidden", 403);
    auto vr = decision<void>::replace();
    EXPECT_EQ(va.verdict, verdict::allow);
    EXPECT_EQ(vd.verdict, verdict::deny);
    EXPECT_EQ(vd.reason, "forbidden");
    EXPECT_EQ(vd.code, 403);
    EXPECT_EQ(vr.verdict, verdict::replace);
    EXPECT_TRUE(vr.reason.empty());
}

TEST(Decision_Tests, TheBoundariesOfReasonAndCode) {
    auto empty = decision<int>::deny("");
    EXPECT_EQ(empty.verdict, verdict::deny);
    EXPECT_TRUE(empty.reason.empty());
    auto negative = decision<int>::deny("drop", -1);   // a module's own meaning (net::dns::drop)
    EXPECT_EQ(negative.code, -1);
    std::string long_reason(100000, 'x');
    auto big = decision<int>::deny(string(long_reason));
    EXPECT_EQ(big.reason.size(), long_reason.size());
    auto zero = decision<int>::replace(0);   // a replacement equal to the default is still a replacement
    EXPECT_EQ(zero.verdict, verdict::replace);
}

TEST(Decision_Tests, TheNamedFormOfAnAggregate) {
    static_assert(std::is_aggregate_v<decision<int>> && std::is_aggregate_v<decision<void>>);
    decision<int> d{.verdict = verdict::deny, .reason = "too many", .code = 452, .rule = "limits"};
    EXPECT_EQ(d.verdict, verdict::deny);
    EXPECT_EQ(d.value, 0);
    EXPECT_EQ(d.reason, "too many");
    EXPECT_EQ(d.code, 452);
    EXPECT_EQ(d.rule, "limits");
    decision<void> v{.verdict = verdict::replace, .rule = "rewrite"};
    EXPECT_EQ(v.verdict, verdict::replace);
    EXPECT_EQ(v.rule, "rewrite");
}

TEST(Decision_Tests, ReplaceTakesItsOwnValueAndMoves) {
    auto d = decision<vector<string>>::replace({"a@example.com", "b@example.com"});
    d = decision<vector<string>>::replace(d.value);   // aliasing: the old value copied in before d is assigned
    ASSERT_EQ(d.value.size(), 2u);
    EXPECT_EQ(d.value[1], "b@example.com");

    vector<string> list = {"x"};
    auto m = decision<vector<string>>::replace(std::move(list));
    ASSERT_EQ(m.value.size(), 1u);
    EXPECT_EQ(m.value[0], "x");

    auto copy = m;
    copy.value.push_back("y");
    EXPECT_EQ(m.value.size(), 1u);   // a value: the copy's vector is its own
    auto moved = std::move(copy);
    EXPECT_EQ(moved.value.size(), 2u);
    copy = decision<vector<string>>::allow();   // a moved-from decision takes a new value
    EXPECT_EQ(copy.verdict, verdict::allow);
    EXPECT_TRUE(copy.value.empty());
}

TEST(Decision_Tests, TheFactoriesAreNoexceptAsTMakesThem) {
    static_assert(noexcept(decision<int>::allow()));
    static_assert(noexcept(decision<int>::deny(string())));
    static_assert(noexcept(decision<int>::replace(1)));
    static_assert(noexcept(decision<string>::replace(string())));
    static_assert(noexcept(decision<void>::allow()));
    static_assert(noexcept(decision<void>::deny(string(), 1)));
    static_assert(noexcept(decision<void>::replace()));
    static_assert(!noexcept(decision<ThrowingDefault>::allow()));
    static_assert(!noexcept(decision<ThrowingDefault>::deny(string())));
    static_assert(std::is_same_v<decltype(decision<optional<ThrowingDefault>>::allow().value), optional<ThrowingDefault>>);
}

TEST(Decision_Tests, AHookReturnsOneThroughAFunction) {
    function<decision<string>(const string&)> hook = [](const string& path) {
        if (path.starts_with("/private/")) {
            return decision<string>::deny("private", 403);
        }
        if (path.starts_with("/old/")) {
            return decision<string>::replace(string::concat("/new/", path.as_string_view().substr(5)));
        }
        return decision<string>::allow();
    };
    EXPECT_EQ(hook("/private/x").code, 403);
    auto r = hook("/old/page");
    EXPECT_EQ(r.verdict, verdict::replace);
    EXPECT_EQ(r.value, "/new/page");
    EXPECT_EQ(hook("/").verdict, verdict::allow);
}

TEST(Decision_Tests, ItsStringsAndValueLiveInAManagedObject) {
    tracked_ptr<Holder> h = make_holder();
    settle_heap();
    ASSERT_EQ(h->d.verdict, verdict::replace);
    ASSERT_EQ(h->d.value.size(), 100u);
    EXPECT_EQ(h->d.value[0], "user0@example.com");
    EXPECT_EQ(h->d.value[99], "user99@example.com");
    EXPECT_EQ(h->d.rule, "aliases-v2");

    decision<string> on_stack = decision<string>::deny(string::concat("over ", std::to_string(42), " bytes"), 552);
    settle_heap();
    EXPECT_EQ(on_stack.reason, "over 42 bytes");
}
