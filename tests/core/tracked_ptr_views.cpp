//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// tracked_ptr<T> seen as a tracked_ptr<const void> (DESIGN 1019): the two
// conversion operators are the same word as the object, never a temporary;
// a parameter `const tracked_ptr<const void>&` binds the object itself; a
// store through the non-const view is a store into the object's word.
#include <tests/types.h>

#include <type_traits>

namespace {
    struct Node {
        int value = 0;
        tracked_ptr<Node> next;
    };

    const void* address_of_bound(const tracked_ptr<const void>& p) noexcept {
        return &p;
    }

    bool same_bound(const tracked_ptr<const void>& p, const void* where) noexcept {
        return &p == where;
    }
}

TEST(TrackedPtrViews_Tests, TheConstVoidViewIsTheSameWord) {
    tracked_ptr<Node> p = make_tracked<Node>();
    const tracked_ptr<Node>& cp = p;
    const tracked_ptr<const void>& c = cp;   // operator const tracked_ptr<const void>&() const
    tracked_ptr<const void>& m = p;          // operator tracked_ptr<const void>&()
    EXPECT_EQ(static_cast<const void*>(&c), static_cast<const void*>(&p));
    EXPECT_EQ(static_cast<const void*>(&m), static_cast<const void*>(&p));
    EXPECT_EQ(c.get(), p.get());
    // a parameter binds the object, with no temporary built for the call
    EXPECT_EQ(address_of_bound(p), static_cast<const void*>(&p));
    EXPECT_TRUE(same_bound(cp, &p));
    EXPECT_TRUE(same_bound(p, &p));
    // a const tracked_ptr<const void>: the object's own type, its own word
    const tracked_ptr<const void> own = p;
    EXPECT_TRUE(same_bound(own, &own));
    // tracked_ptr<void> and a pointer to const reach the view too
    tracked_ptr<void> v = p;
    tracked_ptr<const Node> k = p;
    EXPECT_TRUE(same_bound(v, &v));
    EXPECT_TRUE(same_bound(k, &k));
}

TEST(TrackedPtrViews_Tests, AStoreThroughTheViewIsAStoreIntoTheObject) {
    tracked_ptr<Node> p = make_tracked<Node>();
    tracked_ptr<Node> q = make_tracked<Node>();
    q->value = 7;
    tracked_ptr<const void>& view = p;
    view = q;   // the word of p, written through the view with its barrier
    EXPECT_EQ(p.get(), q.get());
    EXPECT_EQ(p->value, 7);
    view = nullptr;
    EXPECT_FALSE(p);
    // the object's own stores are seen through the view
    p = q;
    EXPECT_EQ(view.get(), static_cast<const void*>(q.get()));
}

TEST(TrackedPtrViews_Tests, AViewKeptOfAMemberKeepsTheObjectAlive) {
    // a member word seen through the view: an owner given to a slice is the
    // object's word; the slice holds a copy, the object lives while it does
    weak_ptr<Node> watch;
    slice<const int> s;
    off_frame([&] {
        tracked_ptr<Node> n = make_tracked<Node>();
        n->value = 3;
        watch = n;
        s = slice<const int>(n, &n->value, 1);   // the owner bound through the view
    });
    collector::force_collect(true);
    ASSERT_FALSE(watch.expired());
    int seen = 0;
    off_frame([&] { seen = s[0]; });   // the read's words stay in that frame
    EXPECT_EQ(seen, 3);
    s = slice<const int>();
    collector::clear_stack();
    collector::force_collect(true);
    collector::force_collect(true);
    EXPECT_TRUE(watch.expired());
}

TEST(TrackedPtrViews_Tests, TheLayoutOfTheViews) {
    static_assert(sizeof(tracked_ptr<Node>) == sizeof(tracked_ptr<const void>));
    static_assert(alignof(tracked_ptr<Node>) == alignof(tracked_ptr<const void>));
    static_assert(std::is_standard_layout_v<tracked_ptr<Node>> && std::is_standard_layout_v<tracked_ptr<const void>>);
    // the views are lvalue references: no conversion builds a tracked_ptr
    static_assert(std::is_lvalue_reference_v<decltype(static_cast<const tracked_ptr<const void>&>(std::declval<const tracked_ptr<Node>&>()))>);
    static_assert(std::is_nothrow_convertible_v<tracked_ptr<Node>&, tracked_ptr<const void>&>);
    static_assert(std::is_nothrow_convertible_v<const tracked_ptr<Node>&, const tracked_ptr<const void>&>);
    // a const pointer gives no writable view, as before
    static_assert(!std::is_convertible_v<const tracked_ptr<Node>&, tracked_ptr<const void>&>);
}
