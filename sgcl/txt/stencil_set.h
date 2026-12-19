//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API
#include <sgcl/core/detail/handle_word.h>   // the atomic protocol

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/family.h>
#include <sgcl/core/sorted_map.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/txt/html_stencil.h>
#include <sgcl/txt/family.h>
#include <sgcl/txt/mixin/renderer_set.h>
#include <sgcl/txt/stencil.h>

#include <cstddef>

// Templates that call one another: a page and the layout it renders
// through, the partials both share. Each file is a template of stencil's
// syntax (html_stencil's for html_stencil_set) with three more actions:
//
//     {{ define "name" }} … {{ end }}         a named template, in the file that holds it
//     {{ template "name" }}                   runs it with nothing as its dot
//     {{ template "name" pipeline }}          runs it with the pipeline's value as its dot
//     {{ block "name" pipeline }} … {{ end }} a define and its call: the body is the default
//
// A name is looked up in order: the defines of the file being rendered,
// the defines of the file whose template is running, then the files of the
// set by their names ("layout.html") and the defines of the files whose
// name begins with _ (shared partials, "_nav.html"). So two pages that each
// define "content" render through one layout's {{ block "content" . }} in
// one set, each its own: where Go's html/template keeps one namespace per
// set and a project clones the layout per page, here the page being
// rendered comes first. Every call is linked when the set is read, so a
// name nobody defines is an error of parse and a render looks nothing up
// by its text.
namespace sgcl::inline v1::txt {
    // The files of a set: a name ("layout.html", "mail/welcome.txt") to its
    // source (io::read_text_files reads them from a tree)
    using stencil_files = sorted_map<string, string>;

    namespace detail {
        struct StencilSetState;   // src/txt/stencil_set.cpp (the library's alone)
    }

    // Templates that call one another: every file parsed, every call
    // linked, once. Immutable; copies share it; any number of threads
    // render at once. A handle of one word
    class stencil_set
    : public mixin::renderer_set<stencil_set> {
    public:
        using families = sgcl::families<family::renderer_set>;

        // Empty: a render answers that it holds no such template
        SGCL_API stencil_set() noexcept;

        // The set of the files, with the six built-in functions; or the
        // first error, its file() the file it is in
        SGCL_API static expected<stencil_set, stencil_error> parse(const stencil_files& files) noexcept;

        // The same with a table of functions (stencil_functions), copied
        SGCL_API static expected<stencil_set, stencil_error> parse(const stencil_files& files,
                                                                   const stencil_functions& functions);

        // Whether name is a file of the set or a define of a shared file
        SGCL_API bool contains(string_view name) const noexcept;

        // The names a render takes: the files and the shared defines, sorted
        SGCL_API vector<string> names() const;

        // The template `name` rendered (a file, or a define of a shared
        // file), within the options' limits
        SGCL_API expected<string, stencil_error> render(string_view name, const value& data,
                                                        const stencil_options& options = {}) const;

        // A value of the program through a view of its type (as
        // stencil::render): from mixin::renderer_set
        using mixin::renderer_set<stencil_set>::render;

        // The same into room the caller lends: what fits is written and the
        // whole size comes back (stencil::render_to)
        SGCL_API expected<size_t, stencil_error> render_to(span<char> buffer, string_view name,
                                                           const value& data, const stencil_options& options = {}) const;

        // The same set: one parse and its copies
        friend bool operator==(const stencil_set& a, const stencil_set& b) noexcept {
            return a._s.get() == b._s.get();
        }

    private:
        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT stencil_set(sgcl::detail::FromWord, const tracked_ptr<detail::StencilSetState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::StencilSetState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::StencilSetState>& _handle_word() const noexcept {
            return _s;
        }

        tracked_ptr<detail::StencilSetState> _s;
    };

    // The same for HTML: every file an html_stencil, every field escaped
    // for its context, a template called from a context read in that
    // context (a copy for each context it is called from, all when the set
    // is read) and required to end in it
    class html_stencil_set
    : public mixin::renderer_set<html_stencil_set> {
    public:
        using families = sgcl::families<family::renderer_set>;

        SGCL_API html_stencil_set() noexcept;

        SGCL_API static expected<html_stencil_set, stencil_error> parse(const stencil_files& files) noexcept;

        SGCL_API static expected<html_stencil_set, stencil_error> parse(const stencil_files& files,
                                                                        const stencil_functions& functions);

        SGCL_API bool contains(string_view name) const noexcept;

        SGCL_API vector<string> names() const;

        SGCL_API expected<string, stencil_error> render(string_view name, const value& data,
                                                        const stencil_options& options = {}) const;

        using mixin::renderer_set<html_stencil_set>::render;

        SGCL_API expected<size_t, stencil_error> render_to(span<char> buffer, string_view name,
                                                           const value& data, const stencil_options& options = {}) const;

        // Within the options' limits and with their nonce written into the
        // templates' own <script> and <style> tags (html_render_options)
        SGCL_API expected<string, stencil_error> render(string_view name, const value& data,
                                                        const html_render_options& options) const;

        friend bool operator==(const html_stencil_set& a, const html_stencil_set& b) noexcept {
            return a._s.get() == b._s.get();
        }

    private:
        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT html_stencil_set(sgcl::detail::FromWord, const tracked_ptr<detail::StencilSetState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::StencilSetState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::StencilSetState>& _handle_word() const noexcept {
            return _s;
        }

        tracked_ptr<detail::StencilSetState> _s;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::txt::stencil_set) == 8);
    static_assert(alignof(sgcl::txt::stencil_set) == 8);
    static_assert(sizeof(sgcl::txt::html_stencil_set) == 8);
    static_assert(alignof(sgcl::txt::html_stencil_set) == 8);
}
#endif
// ABI layout end
