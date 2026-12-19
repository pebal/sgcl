//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A class deriving mixin::prepared_text with its text() and no find(pattern)
// (DESIGN 1028): the provider's constructor names what is missing
// expect: mixin::prepared_text: the class gives no find
#include <sgcl/core/aliases.h>

#include <sgcl/txt/family.h>
#include <sgcl/txt/mixin/prepared_text.h>

struct NoFind
: public sgcl::txt::mixin::prepared_text<NoFind> {
    using families = sgcl::families<sgcl::txt::family::prepared_text>;

    sgcl::string_view text() const noexcept {
        return {};
    }
};

int main() {
    NoFind t;
    (void)t;
    return 0;
}
