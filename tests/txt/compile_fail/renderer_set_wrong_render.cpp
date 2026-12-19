//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A class deriving mixin::renderer_set whose render by name gives a string,
// not an expected (DESIGN 1028): the provider's constructor names what is
// missing
// expect: mixin::renderer_set: the class gives no render
#include <sgcl/txt/family.h>
#include <sgcl/txt/mixin/renderer_set.h>
#include <sgcl/txt/stencil.h>

struct WrongRender
: public sgcl::txt::mixin::renderer_set<WrongRender> {
    using families = sgcl::families<sgcl::txt::family::renderer_set>;

    sgcl::string render(sgcl::string_view, const sgcl::txt::value&, const sgcl::txt::stencil_options& = {}) const {
        return {};
    }
};

int main() {
    WrongRender s;
    (void)s;
    return 0;
}
