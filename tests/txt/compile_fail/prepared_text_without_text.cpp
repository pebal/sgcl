//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A class deriving mixin::prepared_text with its find and no text() (DESIGN
// 1028): the provider's constructor names what is missing
// expect: mixin::prepared_text: the class gives no text
#include <sgcl/core/aliases.h>

#include <cstddef>
#include <sgcl/txt/family.h>
#include <sgcl/txt/mixin/prepared_text.h>

struct NoText
: public sgcl::txt::mixin::prepared_text<NoText> {
    using families = sgcl::families<sgcl::txt::family::prepared_text>;

    sgcl::optional<std::size_t> find(sgcl::string_view) const noexcept {
        return {};
    }
};

int main() {
    NoText t;
    (void)t;
    return 0;
}
