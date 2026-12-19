// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): G2 reads the modules whose code parses, decodes or
// writes outside data (encoding, codec, compress, net, txt, office); a recursion elsewhere is not its case. A line
// without an "expect:" comment must give nothing.
namespace fixture_other {
    struct Tree {
        const Tree* left = nullptr;
    };

    int height(const Tree* t) {
        return t ? 1 + height(t->left) : 0;  // expect: none: outside the modules G2 reads
    }
}
