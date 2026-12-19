//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A class deriving mixin::renderer with a render and no static parse
// (DESIGN 1028): the provider's constructor names what is missing
// expect: mixin::renderer: the class gives no static parse
#include <sgcl/txt/family.h>
#include <sgcl/txt/mixin/renderer.h>
#include <sgcl/txt/stencil.h>

struct NoParse
: public sgcl::txt::mixin::renderer<NoParse> {
    using families = sgcl::families<sgcl::txt::family::renderer>;

    sgcl::string render(const sgcl::txt::value&) const {
        return {};
    }
};

int main() {
    NoParse r;
    (void)r;
    return 0;
}
