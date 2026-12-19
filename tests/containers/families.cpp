//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// core: the families of their own operations (DESIGN 652, RULES §4 "Shared
// interfaces"), without the iteration mixins of the ranges (DESIGN 126): the
// container adapters (queue, stack, priority_queue) and the weak containers
// (weak_map, weak_multimap, weak_set). Every member declares its mixin and
// passes its requirement, a class outside the family does not, a look-alike
// of the program's either (the requirements are nominal); the members keep
// their size; and the methods the mixins carry answer what the classes'
// own answered: empty() and size() as the container's, of Derived's
// size_type and as noexcept as the container's; contains(object) as count.
#include <sgcl/core/list.h>
#include <sgcl/core/queue.h>
#include <sgcl/core/stack.h>
#include <sgcl/core/weak_map.h>
#include <sgcl/core/weak_set.h>
#include <tests/types.h>

#include <cstddef>
#include <queue>
#include <stack>
#include <string>
#include <type_traits>
#include <utility>

namespace {
    struct Node {
        explicit Node(int v) noexcept : value(v) {}
        virtual ~Node() = default;
        int value;
    };

    struct Leaf : Node {
        using Node::Node;
    };

    // Classes of the program's with the members of an adapter and of a
    // weak container, which do not declare the families
    struct LookAlikeAdapter {
        using value_type = int;
        using size_type = size_t;
        void push(int) noexcept;
        void pop() noexcept;
        bool empty() const noexcept;
        size_type size() const noexcept;
    };

    struct LookAlikeWeak {
        using key_pointer = tracked_ptr<Node>;
        size_t count(const key_pointer&) const noexcept;
        bool contains(const key_pointer&) const noexcept;
        size_t sweep() noexcept;
    };

    // A container whose operations may throw, and whose size_type is not
    // size_t: the adapters' empty and size follow it
    struct ThrowingSizes : deque<int> {
        using size_type = unsigned;
        bool empty() const { return deque<int>::empty(); }
        size_type size() const { return unsigned(deque<int>::size()); }
    };

    // The adapters
    static_assert(req::declares<queue<int>, family::container_adapter<>>);
    static_assert(req::declares<queue<int, list<int>>, family::container_adapter<>>);
    static_assert(req::declares<stack<int>, family::container_adapter<>>);
    static_assert(req::declares<stack<std::string, vector<std::string>>, family::container_adapter<>>);
    static_assert(req::declares<priority_queue<int>, family::container_adapter<>>);
    static_assert(req::declares<priority_queue<int, vector<int>, std::greater<int>>, family::container_adapter<>>);
    static_assert(req::declares<const queue<int>&, family::container_adapter<>>);   // as a parameter sees it
    static_assert(!req::declares<deque<int>, family::container_adapter<>>);         // the container, not an adapter
    static_assert(!req::declares<vector<int>, family::container_adapter<>>);
    static_assert(!req::declares<std::queue<int>, family::container_adapter<>>);
    static_assert(!req::declares<std::stack<int>, family::container_adapter<>>);
    static_assert(!req::declares<weak_set<Node>, family::container_adapter<>>);
    static_assert(!req::declares<LookAlikeAdapter, family::container_adapter<>>);
    // No iteration: the adapters are not ranges (DESIGN 126)
    static_assert(!req::declares<queue<int>, family::enumerable<>>);
    static_assert(!req::declares<stack<int>, family::enumerable<>>);
    static_assert(!req::declares<priority_queue<int>, family::enumerable<>>);

    // The weak containers
    static_assert(req::declares<weak_map<Node, int>, family::weak_container<>>);
    static_assert(req::declares<weak_multimap<Node, std::string>, family::weak_container<>>);
    static_assert(req::declares<weak_set<Node>, family::weak_container<>>);
    static_assert(req::declares<const weak_set<Node>&, family::weak_container<>>);
    static_assert(!req::declares<map<weak_ptr<Node>, int>, family::weak_container<>>);   // a map keyed by weak pointers is not one
    static_assert(!req::declares<set<int>, family::weak_container<>>);
    static_assert(!req::declares<weak_ptr<Node>, family::weak_container<>>);
    static_assert(!req::declares<queue<int>, family::weak_container<>>);
    static_assert(!req::declares<LookAlikeWeak, family::weak_container<>>);
    static_assert(!req::declares<weak_map<Node, int>, family::enumerable<>>);
    static_assert(!req::declares<weak_set<Node>, family::enumerable<>>);
    static_assert(!req::declares<weak_map<Node, int>, family::lookup<>>);

    // The empty bases cost nothing: the sizes of the members as they were
    static_assert(sizeof(queue<int>) == sizeof(deque<int>));
    static_assert(sizeof(stack<int>) == sizeof(deque<int>));
    static_assert(sizeof(queue<int, list<int>>) == sizeof(list<int>));
    struct PriorityQueueFields {   // the members of priority_queue, c and comp, without a base
        vector<int> c;
        std::less<int> comp;
    };
    static_assert(sizeof(priority_queue<int>) == sizeof(PriorityQueueFields));
    static_assert(sizeof(weak_set<Node>) == sizeof(detail::WeakTable<Node, set<weak_ptr<Node>, detail::WeakHash<Node>, detail::WeakEqual<Node>>>));
    static_assert(sizeof(weak_map<Node, int>) == sizeof(detail::WeakTable<Node, map<weak_ptr<Node>, int, detail::WeakHash<Node>, detail::WeakEqual<Node>>>));

    // empty() and size(): Derived's size_type, the container's noexcept
    static_assert(std::is_same_v<decltype(std::declval<const queue<int>&>().size()), queue<int>::size_type>);
    static_assert(std::is_same_v<decltype(std::declval<const stack<int>&>().size()), stack<int>::size_type>);
    static_assert(std::is_same_v<decltype(std::declval<const priority_queue<int>&>().size()), priority_queue<int>::size_type>);
    static_assert(std::is_same_v<decltype(std::declval<const queue<int, ThrowingSizes>&>().size()), unsigned>);
    static_assert(noexcept(std::declval<const queue<int>&>().empty()));
    static_assert(noexcept(std::declval<const stack<int>&>().size()));
    static_assert(noexcept(std::declval<const priority_queue<int>&>().empty()));
    static_assert(!noexcept(std::declval<const queue<int, ThrowingSizes>&>().empty()));
    static_assert(!noexcept(std::declval<const stack<int, ThrowingSizes>&>().size()));

    // contains: noexcept as count is; a key_pointer of Derived's, so a
    // pointer to a derived object converts as before
    static_assert(noexcept(std::declval<const weak_map<Node, int>&>().contains(std::declval<const tracked_ptr<Node>&>())));
    static_assert(noexcept(std::declval<const weak_set<Node>&>().contains(std::declval<const tracked_ptr<Leaf>&>())));
    template<class S, class D>
    concept ContainsAs = requires(const S& s) { s.template contains<D>(tracked_ptr<Node>()); };
    static_assert(ContainsAs<weak_set<Node>, weak_set<Node>>);
    static_assert(!ContainsAs<weak_set<Node>, weak_set<Leaf>>);   // D is Derived only

    // The minimal classes of the program's (DESIGN 734): the line, the
    // contract and the provider for the shared code; a function over the
    // family takes them as it takes the library's
    class MinimalAdapter
    : public mixin::container_adapter<MinimalAdapter> {
        friend class mixin::container_adapter<MinimalAdapter>;
    public:
        using container_type = std::vector<int>;
        using value_type = int;
        using size_type = size_t;
        using families = sgcl::families<family::container_adapter<int>>;
        void push(const int& v) { c.push_back(v); }
        void pop() { c.pop_back(); }
    protected:
        container_type c;
    };

    class MinimalWeak
    : public mixin::weak_container<MinimalWeak> {
    public:
        using key_type = Node;
        using key_pointer = tracked_ptr<Node>;
        using families = sgcl::families<family::weak_container<Node>>;
        size_t count(const key_pointer& p) const noexcept { return p && _held == p ? 1 : 0; }
        size_t size() const noexcept { return _held ? 1 : 0; }
        bool empty() const noexcept { return !_held; }
        size_t sweep() noexcept { return 0; }
        void clear() noexcept { _held.reset(); }
        const tracked_ptr<Node>* begin() const noexcept { return _held ? &_held : nullptr; }
        const tracked_ptr<Node>* end() const noexcept { return _held ? &_held + 1 : nullptr; }
        void hold(const tracked_ptr<Node>& p) noexcept { _held = p; }
    private:
        tracked_ptr<Node> _held;
    };

    static_assert(req::declares<MinimalAdapter, family::container_adapter<>> && req::declares<MinimalAdapter, family::container_adapter<int>> && !req::declares<MinimalAdapter, family::container_adapter<long>>);
    static_assert(req::declares<MinimalWeak, family::weak_container<>> && req::declares<MinimalWeak, family::weak_container<Node>> && !req::declares<MinimalWeak, family::weak_container<Leaf>>);
    static_assert(req::declares<queue<int>, family::container_adapter<int>> && !req::declares<queue<int>, family::container_adapter<long>>);
    static_assert(req::declares<weak_set<Node>, family::weak_container<Node>> && !req::declares<weak_set<Node>, family::weak_container<Leaf>>);
    static_assert(!req::declares<MinimalAdapter, family::enumerable<>> && !req::declares<MinimalWeak, family::enumerable<>>);

    // A function over any adapter: the requirement as a parameter
    size_t count_by_popping(req::declares<family::container_adapter<>> auto&& a) {
        size_t n = 0;
        for (; !a.empty(); a.pop()) {
            ++n;
        }
        return n;
    }

    bool known(const req::declares<family::weak_container<>> auto& c, const tracked_ptr<Node>& p) {
        return c.contains(p);
    }
}

TEST(ContainerFamilies_Tests, AnAdaptersEmptyAndSizeAreItsContainers) {
    queue<int> q;
    EXPECT_TRUE(q.empty());
    EXPECT_EQ(q.size(), 0u);
    q.push(1);
    EXPECT_FALSE(q.empty());
    EXPECT_EQ(q.size(), 1u);
    q.push(2);
    q.pop();
    EXPECT_EQ(q.size(), 1u);
    q.pop();
    EXPECT_TRUE(q.empty());

    stack<int, vector<int>> s;
    EXPECT_TRUE(s.empty());
    for (int i = 0; i < 1000; ++i) {
        s.push(i);
    }
    EXPECT_EQ(s.size(), 1000u);
    EXPECT_FALSE(s.empty());

    priority_queue<int> p;
    EXPECT_TRUE(p.empty());
    p.push(3);
    p.push(1);
    EXPECT_EQ(p.size(), 2u);
    EXPECT_EQ(p.top(), 3);
}

TEST(ContainerFamilies_Tests, AMovedFromAdapterIsEmpty) {
    // the container's move leaves it empty (sgcl::deque, vector, list), and
    // the adapter's empty and size say what the container says
    queue<int> q;
    q.push(1);
    queue<int> r(std::move(q));
    EXPECT_TRUE(q.empty());   // NOLINT(bugprone-use-after-move): the boundary tested
    EXPECT_EQ(q.size(), 0u);
    EXPECT_EQ(r.size(), 1u);

    stack<int, list<int>> s;
    s.push(1);
    s.push(2);
    stack<int, list<int>> t = std::move(s);
    EXPECT_TRUE(s.empty());   // NOLINT(bugprone-use-after-move)
    EXPECT_EQ(t.size(), 2u);

    priority_queue<int> p;
    p.push(1);
    priority_queue<int> o(std::move(p));
    EXPECT_TRUE(p.empty());   // NOLINT(bugprone-use-after-move)
    EXPECT_EQ(o.size(), 1u);
}

TEST(ContainerFamilies_Tests, AnyAdapterThroughTheRequirement) {
    queue<int> q(from_range, vector<int>{1, 2, 3});
    stack<int> s(from_range, vector<int>{1, 2});
    priority_queue<int> p(from_range, vector<int>{5, 1, 4, 2});
    EXPECT_EQ(count_by_popping(q), 3u);
    EXPECT_EQ(count_by_popping(s), 2u);
    EXPECT_EQ(count_by_popping(p), 4u);
    EXPECT_EQ(count_by_popping(queue<int>()), 0u);
    EXPECT_TRUE(q.empty() && s.empty() && p.empty());
    // every operation of the family through the form, on a member and on
    // the minimal class: push, pop, empty, size
    auto fill_and_count = [](req::declares<family::container_adapter<>> auto& a) {
        EXPECT_TRUE(a.empty());
        a.push(1);
        a.push(2);
        EXPECT_EQ(a.size(), 2u);
        EXPECT_FALSE(a.empty());
        a.pop();
        EXPECT_EQ(a.size(), 1u);
        return count_by_popping(a);
    };
    queue<int> q2;
    stack<int> s2;
    priority_queue<int> p2;
    MinimalAdapter m;
    EXPECT_EQ(fill_and_count(q2), 1u);
    EXPECT_EQ(fill_and_count(s2), 1u);
    EXPECT_EQ(fill_and_count(p2), 1u);
    EXPECT_EQ(fill_and_count(m), 1u);
}

TEST(ContainerFamilies_Tests, AnAdapterOverAContainerOfItsOwnSizeType) {
    queue<int, ThrowingSizes> q;
    EXPECT_TRUE(q.empty());
    q.push(7);
    unsigned n = q.size();
    EXPECT_EQ(n, 1u);
    static_assert(std::is_same_v<decltype(q.size()), queue<int, ThrowingSizes>::size_type>);
}

// container_adapter's size() names its result, the adapter's size_type, by
// a trailing type (MIXINS 6: no deduced return types; DESIGN 1025), and
// empty() is bool, on every member and the minimal class
TEST(ContainerFamilies_Tests, TheResultsOfTheAdapterProviderByName) {
    static_assert(std::is_same_v<decltype(std::declval<const queue<int>&>().size()), queue<int>::size_type>);
    static_assert(std::is_same_v<decltype(std::declval<const stack<int>&>().size()), stack<int>::size_type>);
    static_assert(std::is_same_v<decltype(std::declval<const priority_queue<int>&>().size()), priority_queue<int>::size_type>);
    static_assert(std::is_same_v<decltype(std::declval<const MinimalAdapter&>().size()), size_t>);
    static_assert(std::is_same_v<decltype(std::declval<const queue<int>&>().empty()), bool>);
    static_assert(std::is_same_v<decltype(std::declval<const MinimalAdapter&>().empty()), bool>);
    MinimalAdapter a;
    a.push(4);
    EXPECT_EQ(a.size(), 1u);
}

TEST(ContainerFamilies_Tests, AWeakContainersContainsIsItsCount) {
    tracked_ptr<Node> a = make_tracked<Node>(1);
    tracked_ptr<Node> b = make_tracked<Node>(2);
    tracked_ptr<Leaf> leaf = make_tracked<Leaf>(3);
    tracked_ptr<Node> null;

    weak_map<Node, int> m;
    EXPECT_FALSE(m.contains(a));    // empty
    EXPECT_FALSE(m.contains(null)); // a null pointer has no entry
    m.insert(a, 10);
    m.insert(leaf, 30);
    EXPECT_TRUE(m.contains(a));
    EXPECT_FALSE(m.contains(b));
    EXPECT_TRUE(m.contains(leaf));  // a tracked_ptr<Leaf> converts to the key_pointer
    EXPECT_FALSE(m.contains(null));
    EXPECT_EQ(m.erase(a), 1u);
    EXPECT_FALSE(m.contains(a));

    weak_multimap<Node, std::string> mm;
    mm.insert(b, "x");
    mm.insert(b, "y");
    EXPECT_EQ(mm.count(b), 2u);
    EXPECT_TRUE(mm.contains(b));
    EXPECT_FALSE(mm.contains(a));
    mm.erase(b);
    EXPECT_FALSE(mm.contains(b));

    weak_set<Node> s;
    s.insert(b);
    const weak_set<Node>& cs = s;
    EXPECT_TRUE(cs.contains(b));
    EXPECT_FALSE(cs.contains(a));
    EXPECT_FALSE(cs.contains(null));
    s.clear();
    EXPECT_FALSE(cs.contains(b));
}

TEST(ContainerFamilies_Tests, AWeakContainerMovedFromHasNoEntry) {
    tracked_ptr<Node> a = make_tracked<Node>(1);
    weak_set<Node> s;
    s.insert(a);
    weak_set<Node> t(std::move(s));
    EXPECT_FALSE(s.contains(a));   // NOLINT(bugprone-use-after-move): the table moved out is empty
    EXPECT_TRUE(t.contains(a));
}

TEST(ContainerFamilies_Tests, AnyWeakContainerThroughTheRequirement) {
    tracked_ptr<Node> a = make_tracked<Node>(1);
    weak_map<Node, int> m;
    weak_multimap<Node, int> mm;
    weak_set<Node> s;
    EXPECT_FALSE(known(m, a));
    EXPECT_FALSE(known(mm, a));
    EXPECT_FALSE(known(s, a));
    m.insert(a, 1);
    mm.insert(a, 1);
    s.insert(a);
    EXPECT_TRUE(known(m, a));
    EXPECT_TRUE(known(mm, a));
    EXPECT_TRUE(known(s, a));
    // every operation of the family through the form, on a member and on
    // the minimal class: count, contains, size, empty, begin, end, sweep,
    // clear
    auto walk = [&](req::declares<family::weak_container<>> auto& c) {
        EXPECT_EQ(c.count(a), 1u);
        EXPECT_TRUE(c.contains(a) && !c.empty() && c.size() == 1u);
        size_t n = 0;
        for (auto it = c.begin(); it != c.end(); ++it) {
            ++n;
        }
        EXPECT_EQ(n, 1u);
        (void)c.sweep();
        EXPECT_TRUE(c.contains(a));
        c.clear();
        EXPECT_TRUE(c.empty() && !c.contains(a) && c.count(a) == 0u);
    };
    walk(m);
    walk(mm);
    walk(s);
    MinimalWeak w;
    w.hold(a);
    walk(w);
}
