//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/mapper.h>
#include <sgcl/core/string.h>
#include <sgcl/txt/stencil.h>

#include <concepts>
#include <memory>
#include <type_traits>

namespace sgcl::inline v1::txt::mixin {
    // renderer_set<D>: the provider of templates that call one another
    // (family::renderer_set), every file
    // parsed and every call linked once, and rendered by name: stencil_set,
    // and html_stencil_set, whose files are html_stencils. D's parse,
    // contains(name), names(), render(name, value[, options]) and render_to
    // are its own, in the library. What it carries is the render of a value
    // of the program through a view of its type, whose body is the same in
    // both: the value made, then D's render of it. A class that declares a
    // render of its own (all of them) names this one with `using`. In the
    // form of MIXINS.md §6: D is the final class, reached by self(); a
    // public default constructor, a protected copy
    template<class D>
    class renderer_set {
    public:
        // The one check, where the class is complete (MIXINS §6): the
        // render of a value by name that the render of a program's value
        // ends in
        constexpr renderer_set() noexcept {
            static_assert(requires(const D& d, string_view n, const value& v, const stencil_options& o) {
                              requires std::same_as<decltype(d.render(n, v, o)), expected<string, stencil_error>>;
                          },
                          "sgcl::txt::mixin::renderer_set: the class gives no render(name, value, options) answering "
                          "expected<string, stencil_error> (the contract of family::renderer_set)");
        }

        // A value of the program through a view of its type (as
        // stencil::render): a record a mapping of the view's readable
        // entries, every value under it data of the template; made into a
        // value, then rendered
        template<class T>
            requires(!std::is_convertible_v<const T&, value>)
        expected<string, stencil_error> render(string_view name, const T& data,
                                               const mapper_view<T>& view = mapper_view<T>(),
                                               const stencil_options& options = {}) const {
            return self().render(name, detail::viewed_value(std::addressof(data), sgcl::detail::value_ops<T>(),
                                                             sgcl::detail::MapperAccess::call(view)),
                                  options);
        }

    protected:
        renderer_set(const renderer_set&) noexcept = default;
        renderer_set& operator=(const renderer_set&) noexcept = default;

    private:
        SGCL_INLINE_HOT const D& self() const noexcept {
            return static_cast<const D&>(*this);
        }
    };
}
