// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): a second unit that reads sgcl/fixture/elements.hxx
// and holds none of the bodies src/elements.cxx holds. Its answers for those parameters ("undecided": the body lies
// in another unit) give way to the answers of the unit with the body, an exempt parameter stays out, and a template
// it instantiates otherwise (maybe_keep<double> reads, maybe_keep<int> keeps) keeps (DESIGN 1031). V10 the same:
// note(string_view) hands its bytes to the span constructor, whose body only src/elements.cxx holds; here it reads,
// there it keeps, and the driver answers "keeps".
#include "../sgcl/fixture/elements.hxx"

namespace sgcl::fixture {
    size_t use_elements_elsewhere() {
        bag<string> b;
        b.put(vector<string>{});
        return maybe_keep(vector<double>{1.0}) + first_of(vector<size_t>{2});
    }
}
