//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// box_ptr has every public member tracked_ptr has (owner 2026-10-17: the
// same public interface; ptr() its one intended extra). The names are read
// from the two headers' public sections, so a member added to tracked_ptr
// and not to box_ptr fails here; the overloads each name has are checked at
// compile time below, with each member's behaviour at its boundaries.
#include <tests/types.h>
#include <tests/source_root.h>

#include <fstream>
#include <memory>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace {
    // The names declared in the public sections of a class, its own name
    // read as "(constructor)" and "(destructor)", the class's name inside a
    // conversion's as "SELF": a declaration is a statement at the class's
    // brace depth, its name the first identifier before a parenthesis once
    // a leading template<...> is taken off
    std::set<std::string> public_members(const std::string& file, const std::string& head, const std::string& name) {
        std::ifstream in(source_root() / file);
        std::stringstream all;
        all << in.rdbuf();
        std::string s = std::regex_replace(all.str(), std::regex("//[^\n]*"), "");
        size_t at = s.find(head);
        EXPECT_NE(at, std::string::npos) << file << ": " << head;
        at = s.find('{', at) + 1;
        std::vector<std::pair<std::string, std::string>> statements;   // access, text
        std::string access = "private", text;
        int depth = 0;
        for (size_t k = at; k < s.size(); ++k) {
            char c = s[k];
            if (c == '{') {
                if (depth == 0) {
                    statements.emplace_back(access, text);
                    text.clear();
                }
                ++depth;
            } else if (c == '}') {
                if (depth == 0) {
                    break;
                }
                --depth;
            } else if (depth == 0) {
                if (c == ';') {
                    statements.emplace_back(access, text);
                    text.clear();
                    continue;
                }
                text += c;
                std::smatch m;
                if (std::regex_search(text, m, std::regex("\\b(public|protected|private)\\s*:\\s*$")) && text.substr(text.size() - 2) != "::") {
                    access = m[1];
                    text.clear();
                }
            }
        }
        std::set<std::string> names;
        std::regex templ("template\\s*<[^;{]*?>\\s*(?=[A-Za-z~])");
        std::regex decl("(operator\\s*[^\\s(]+(?:\\(\\))?|~?\\b[A-Za-z_]\\w*)\\s*\\(");
        for (auto& [a, t] : statements) {
            if (a != "public") {
                continue;
            }
            std::string d = std::regex_replace(t, templ, "", std::regex_constants::format_first_only);
            std::smatch m;
            if (!std::regex_search(d, m, decl)) {
                continue;
            }
            std::string n = m[1];
            if (n == "requires" || n == "noexcept" || n == "enable_if_t" || n == "decltype") {
                continue;
            }
            if (n == name) {
                n = "(constructor)";
            } else if (n == "~" + name) {
                n = "(destructor)";
            } else if (auto p = n.find(name + "<"); p != std::string::npos && n.starts_with("operator")) {
                n = "operator SELF" + n.substr(p + name.size());
            }
            names.insert(n);
        }
        return names;
    }

    struct Node {
        explicit Node(int v) : value(v) {}
        int value;
    };

    struct Holder {
        box_ptr<Node> p;
    };

    template<class T>
    bool traced(const box_ptr<T>& p) {
        return static_cast<const void*>(&p.ptr()) == static_cast<const void*>(&p);
    }
}

TEST(BoxPtrParity_Tests, EveryPublicMemberOfTrackedPtr) {
    auto tracked = public_members("sgcl/core/tracked_ptr.h", "class tracked_ptr : detail::Tracked", "tracked_ptr");
    auto boxed = public_members("sgcl/core/box_ptr.h", "class box_ptr {", "box_ptr");
    ASSERT_GT(tracked.size(), 15u);   // the parse found the class
    for (auto& n : tracked) {
        EXPECT_TRUE(boxed.count(n)) << "box_ptr lacks tracked_ptr's public member " << n;
    }
    for (auto& n : boxed) {
        EXPECT_TRUE(tracked.count(n) || n == "ptr" || n == "operator tracked_ptr<T>&") << "box_ptr has a member tracked_ptr has not: " << n;
    }
}

// The overloads, as tracked_ptr declares them
static_assert(std::is_constructible_v<box_ptr<Bar>, Foo*> && !std::is_convertible_v<Foo*, box_ptr<Bar>>);   // the raw constructor, explicit
static_assert(std::is_constructible_v<box_ptr<Bar>, const root_ptr<Foo>&>);
static_assert(std::is_constructible_v<box_ptr<Foo>, const box_ptr<Foo>&, barrier::off_t>);
static_assert(requires(box_ptr<Foo> p, const box_ptr<Foo> c, const tracked_ptr<Foo> t, Foo* raw) {
    p.reset(raw);
    p.store(c, barrier::off);
    p.store(t, barrier::off);
    c.shade();
    { c.if_alive() } -> std::same_as<box_ptr<Foo>>;
    { c.to_shared() } -> std::same_as<std::shared_ptr<Foo>>;   // std-shared: to_shared's result type is std's
    { static_cast<box_ptr<void>&>(p) };
    { static_cast<const box_ptr<void>&>(c) };
});

// The raw pointer, the root_ptr and reset(raw) in either form
TEST(BoxPtrParity_Tests, FromARawPointerARootAndReset) {
    tracked_ptr foo = make_tracked<Foo>(1);
    root_ptr<Foo> root = foo;
    for (bool unmanaged : {false, true}) {
        box_ptr<Bar> local(foo.get());
        auto* made = unmanaged ? new box_ptr<Bar>(foo.get()) : nullptr;
        box_ptr<Bar>& p = unmanaged ? *made : local;
        EXPECT_EQ(traced(p), !unmanaged);
        EXPECT_EQ(p.get(), static_cast<Bar*>(foo.get()));
        box_ptr<Bar> from_root(root);
        EXPECT_EQ(from_root.get(), p.get());
        p.reset(static_cast<Bar*>(nullptr));
        EXPECT_FALSE(p);
        p.reset(static_cast<Bar*>(foo.get()));
        EXPECT_TRUE(p == foo);
        box_ptr<Bar> none(static_cast<Bar*>(nullptr));
        EXPECT_FALSE(none);
        delete made;
    }
}

// store without the barrier and shade, in either form: the word as stored,
// the target kept once shaded and held
TEST(BoxPtrParity_Tests, StoreWithoutTheBarrierAndShade) {
    for (bool unmanaged : {false, true}) {
        box_ptr<Node> source = make_tracked<Node>(4);
        box_ptr<Node> local;
        auto* made = unmanaged ? new box_ptr<Node>() : nullptr;
        box_ptr<Node>& p = unmanaged ? *made : local;
        p.store(source, barrier::off);
        source.shade();
        EXPECT_EQ(p.get(), source.get());
        tracked_ptr<Node> t = make_tracked<Node>(5);
        p.store(t, barrier::off);
        t.shade();
        EXPECT_EQ(p->value, 5);
        box_ptr<Node> copy(p, barrier::off);
        p.shade();
        EXPECT_EQ(copy.get(), p.get());
        p.store(box_ptr<Node>(), barrier::off);
        EXPECT_FALSE(p);
        box_ptr<Node>().shade();   // null: nothing
        collector::force_collect(true);
        EXPECT_EQ(copy->value, 5);
        delete made;
    }
}

// if_alive outside a sweep is the pointer, null for null; in a destructor
// the sweep runs, null for a peer that dies with the object (the traced
// form in a managed object)
namespace {
    struct Peer {
        int value = 6;
    };

    struct Watcher {
        box_ptr<Peer> peer;
        ~Watcher() {
            if (detail::sweeping) {
                seen = peer.if_alive() ? 1 : 0;
            }
        }
        inline static sgcl::atomic<int> seen = {-1};
    };
}

TEST(BoxPtrParity_Tests, IfAlive) {
    box_ptr<Node> p = make_tracked<Node>(1);
    EXPECT_EQ(p.if_alive().get(), p.get());
    EXPECT_FALSE(box_ptr<Node>().if_alive());
    auto* u = new box_ptr<Node>(p);
    EXPECT_EQ(u->if_alive().get(), p.get());
    delete u;
    Watcher::seen = -1;
    // Under a stepper, as dying_checks.cpp's collect_a_dying_pair (DESIGN
    // 1110): a cycle in flight ends first and no cycle flips the epoch until
    // finish_cycle, so the cycle that sweeps the watcher registered its peer
    // too. A cycle running by itself that flipped between the two makes left
    // the peer Fresh, unregistered by that cycle and alive through the sweep
    // that destroyed the watcher, whose if_alive() then read it (DESIGN 1146)
    collector::stepper s;
    off_frame([] {
        tracked_ptr w = make_tracked<Watcher>();
        w->peer = make_tracked<Peer>();   // dies with the watcher
    });
    collector::clear_stack();
    for (int i = 0; i < 3 && Watcher::seen.load() == -1; ++i) {
        s.finish_cycle();   // a full cycle: the stepper's default
    }
    EXPECT_EQ(Watcher::seen.load(), 0);
}

// to_shared in either form: the object held from unmanaged memory
TEST(BoxPtrParity_Tests, ToShared) {
    std::shared_ptr<Node> kept;   // std-shared: to_shared's holder keeps the object from unmanaged memory
    for (bool unmanaged : {false, true}) {
        box_ptr<Node> local = make_tracked<Node>(7);
        auto* made = unmanaged ? new box_ptr<Node>(local) : nullptr;
        box_ptr<Node>& p = unmanaged ? *made : local;
        kept = p.to_shared();
        EXPECT_EQ(kept.get(), p.get());
        EXPECT_FALSE(box_ptr<Node>().to_shared());
        delete made;
    }
    collector::clear_stack();
    collector::force_collect(true);
    EXPECT_EQ(kept->value, 7);
}

// The conversion to box_ptr<void>&: the same word, in either form
TEST(BoxPtrParity_Tests, TheVoidForm) {
    tracked_ptr holder = make_tracked<Holder>();
    holder->p = make_tracked<Node>(8);
    box_ptr<void>& v = holder->p;
    EXPECT_EQ(v.get(), holder->p.get());
    EXPECT_TRUE(traced(v));
    std::vector<box_ptr<Node>> cells;
    cells.emplace_back(make_tracked<Node>(9));
    const box_ptr<void>& cv = cells[0];
    EXPECT_FALSE(traced(cv));
    EXPECT_EQ(cv.get(), cells[0].get());
    v = nullptr;                                      // a store through the void form
    EXPECT_FALSE(holder->p);
}
