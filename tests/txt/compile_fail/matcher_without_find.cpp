//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A class deriving mixin::matcher with neither the find its contains is made
// of nor a contains of its own (DESIGN 1028): the provider's constructor
// names what is missing
// expect: mixin::matcher: the class gives no find
#include <sgcl/txt/family.h>
#include <sgcl/txt/mixin/matcher.h>

struct NoFind
: public sgcl::txt::mixin::matcher<NoFind> {
    using families = sgcl::families<sgcl::txt::family::matcher>;
};

int main() {
    NoFind m;
    (void)m;
    return 0;
}
