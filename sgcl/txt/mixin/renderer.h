//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/string.h>

namespace sgcl::inline v1::txt::mixin {
    // renderer<D>: the provider of a template read from a source once and
    // rendered with a value many times (family::renderer): stencil, and html_stencil, which escapes
    // every value for the place of the page it lands in. D's parse
    // (the template or a stencil_error), its constructors from a literal,
    // render and render_to (with and without the options' limits) and
    // source() are its own: what a source may hold and how a value is
    // written differ. What it carries is parses, whose body is the same in
    // both: D's parse of the source, kept or not. In the form of MIXINS.md
    // §6: D is the final class (its static parse named, no object of it
    // reached); a public default constructor, a protected copy
    template<class D>
    class renderer {
    public:
        // The one check, where the class is complete (MIXINS §6): the static
        // parse of a source that parses is made of
        constexpr renderer() noexcept {
            static_assert(requires(const string& s) { bool(D::parse(s).has_value()); },
                          "sgcl::txt::mixin::renderer: the class gives no static parse(source) answering an expected, "
                          "which parses(source) is made of (the contract of family::renderer)");
        }

        // Whether a source is a template at all, with nothing kept. For a
        // program that reads a directory of them at startup and wants to
        // say which one is broken before it needs any of them
        static bool parses(const string& source) noexcept {
            return D::parse(source).has_value();
        }

    protected:
        renderer(const renderer&) noexcept = default;
        renderer& operator=(const renderer&) noexcept = default;
    };
}
