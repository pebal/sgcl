// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py), the fix round of package 1459: a breach written the
// old way keeps its old state where a road of the package reaches a part beside it (the review of the package, its
// probe's lines 22, 37, 38 and 48). C1 of a type whose first breach only a template argument pack shows and a later
// one the old reading shows; D3 of a copy on the right of an assignment whose left side only a road reaches (a local
// reference to a member, an element of a member container), the road's own store beside it in the row (the test
// reads both findings); D3 of a copy in the init-statement of a range-for over a member container. And two lines
// that stay silent: get_plain() in a container's own destruction (D3 reads it as get(): an explicit specialization
// of a container tracked_ptr befriends, for a type of this file), and a local of a callable type made by a
// parenthesized list of a template's dependent arguments, then handed to a deferred call (the callable road's guard:
// such an initializer has no type in the template's pattern). Each line with an "expect:" comment says what the lint
// must find on it; a line without one must give nothing.
#include <sgcl/core/core.h>
#include <sgcl/core/dynamic_array.h>
#include <sgcl/core/function.h>
#include <tuple>
#include <utility>
#include <vector>

namespace sgcl::fixture_roads_beside {
    // ---- C1: the first breach through a pack, the second the old way --------------------------------------------
    void pack_first() {
        std::pair<std::tuple<std::vector<tracked_ptr<int>>>, std::vector<tracked_ptr<int>>> p;  // expect: C1
        (void)p;
    }

    // ---- D3: an old copy on the right, a road's store on the left -----------------------------------------------
    struct Peer {
        tracked_ptr<Peer> a;
        tracked_ptr<Peer> b;
        vector<tracked_ptr<Peer>> items;
        ~Peer() {
            auto& x = a;
            x = b;                                  // expect: D3
            if (!items.empty()) items.front() = b;  // expect: D3
            a = b;                                  // expect: D3
        }
    };

    // ---- D3: an old copy in the init-statement of a range-for over a member container -----------------------------
    struct Ring {
        tracked_ptr<Ring> a;
        vector<tracked_ptr<Ring>> items;
        ~Ring() {
            for (tracked_ptr<Ring> c = a; auto& k : items) (void)k;  // expect: D3
        }
    };
    void make_peers() {
        tracked_ptr<Peer> p = make_tracked<Peer>();
        tracked_ptr<Ring> q = make_tracked<Ring>();
        (void)p;
        (void)q;
    }

    struct Tag {};
}

namespace sgcl {
    // a container of the library destroying its own part: get_plain() is get() without the atomic load
    template<>
    class dynamic_array<fixture_roads_beside::Tag> {
    public:
        tracked_ptr<int> _p;
        ~dynamic_array() {
            (void)_p.get_plain();  // expect: none: get() without the atomic load (silent)
        }
    };
}

namespace sgcl::fixture_roads_beside {
    void make_own() {
        tracked_ptr<dynamic_array<Tag>> own = make_tracked<dynamic_array<Tag>>();
        (void)own;
    }

    // ---- the callable road's guard: a local made by a parenthesized list of dependent arguments ------------------
    void keep(function<void()> f);
    struct Count {
        int n;
        void operator()() const {}
    };
    template<class T>
    void paren_job(T n) {
        Count c(n);
        keep(c);  // expect: none: a callable of plain fields, its initializer typeless in the pattern (silent)
    }
    void paren_user() { paren_job(1); }
}
