// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py), a unit of a module whose code reads outside data
// (encoding): no recursion whose depth outside data chooses (RULES 5 "Small stack"), code G2 — a function that calls
// itself, directly or through one other function of the unit, a lambda of its body counted as its own; reported at the
// call. A specialization of a template is a function of its own (a pack peeled one by one is no recursion), a
// recursion that counts its levels in a detail::DepthGuard (the budget of src/core/detail/depth_guard.h, DESIGN 540) is
// the rule's net and not listed, and a recursion whose depth no input chooses carries its mark. Each line with an "expect:" comment says what the lint must
// find on it; a line without one must give nothing.
#include <src/core/detail/depth_guard.h>

#include <cstddef>

namespace fixture {
    struct Node {
        const Node* child = nullptr;
        const Node* next = nullptr;
    };

    int depth(const Node* n) {
        return n ? 1 + depth(n->child) : 0;  // expect: G2: itself
    }

    int odd(const Node* n);
    int even(const Node* n) {
        return n ? odd(n->child) : 1;  // expect: G2: through one other
    }
    int odd(const Node* n) {
        return n ? even(n->child) : 0;  // expect: G2
    }

    struct Walker {
        int seen = 0;
        void walk(const Node* n) {
            for (; n; n = n->next) {
                ++seen;
                walk(n->child);  // expect: G2: a method
            }
        }
    };

    template<class Visit>
    void each(const Node* n, Visit v) {
        for (; n; n = n->next) v(n);
    }
    int leaves(const Node* n) {
        int count = 0;
        each(n, [&](const Node* c) { count += c->child ? leaves(c->child) : 1; });  // expect: G2: a lambda of the body
        return count;
    }

    template<class T>
    int chain(const T& t) {
        return t.next ? 1 + chain(*t.next) : 0;  // expect: G2: a template, in its instantiation
    }
    int chain_of(const Node& n) {
        return chain(n);
    }

    template<class T, class... Rest>
    size_t total(T first, Rest... rest) {
        if constexpr (sizeof...(Rest) > 0)
            return size_t(first) + total(rest...);  // expect: none: another specialization each time
        else
            return size_t(first);
    }
    size_t five() {
        return total(1, 2, 2);
    }

    int name(int x) {
        return x;
    }
    int name(const Node* n) {
        return name(n ? 1 : 0);  // expect: none: another overload
    }

    int third_a(const Node* n);
    int third_b(const Node* n);
    int third_c(const Node* n) {
        return n ? third_a(n->child) : 0;  // expect: none: through two others, not seen
    }
    int third_b(const Node* n) {
        return n ? third_c(n->child) : 0;  // expect: none
    }
    int third_a(const Node* n) {
        return n ? third_b(n->child) : 0;  // expect: none
    }

    struct Guarded {
        uint32_t depth = 0;
        bool value(const Node* n) {
            sgcl::detail::DepthGuard guard(depth);
            if (!guard) return false;
            return !n || list(n->child);  // expect: none: its levels counted against the budget
        }
        bool list(const Node* n) {
            for (; n; n = n->next)
                if (!value(n)) return false;  // expect: none: the other function of the cycle holds the guard
            return true;
        }
    };

    int bounded(int level) {
        // rules-lint: ok the level is a constant of the format, at most 4
        return level < 4 ? bounded(level + 1) : level;  // expect: G2/marked
    }
}
