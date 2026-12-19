//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/net/http/headers.h>
#include <sgcl/net/http/server.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>

#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::io {
    class fs;   // virtual_fs.h
}

namespace sgcl::inline v1::txt {
    class stencil_functions;   // stencil.h
}

// Static files served under content fingerprints, without a bundler: each
// file's URL carries the first 12 hex characters of its SHA-256 —
// /assets/app.3f9a1c0b7e21.js — so it is cached forever and a change is a
// new URL. For ES modules an import map lets the browser
// resolve "app.js" and the modules' relative imports to the fingerprinted
// URLs, so the JavaScript is served byte for byte as written; a module's
// static import graph (a lexer of import and export specifiers, never an
// evaluation) gives modulepreload lists, Link fields for 103 Early Hints
// and Subresource Integrity (sha384). Bundling, TypeScript and JSX stay
// with external tools (esbuild); their output is served by this.
namespace sgcl::inline v1::net::http {
    struct assets_options {
        string prefix = "/assets/";                    // the URLs' prefix, with its slashes
        string pattern = "**/*";                       // the files taken from the tree (glob_pattern's syntax)
        bool compress = true;                          // .br, .zst, .gz of the text types made once, kept when smaller
        int brotli_level = 11;                         // the levels of that once: the costly ones
        int zstd_level = 19;
        uint64_t max_bytes = uint64_t(256) << 20;      // the files' bytes taken in all (held in memory with their variants)
        size_t max_files = 10000;
        bool module_graph = true;                      // the JS modules' static imports read for the preload lists
    };

    namespace detail {
        struct AssetsState;   // src/net/http/assets.cpp (the library's alone)
    }

    // The files of a tree, fingerprinted, in memory. Immutable once made;
    // a handle of one word, copies share the files
    //
    //     auto files = net::http::assets::load(io::dir_fs("static").value()).value();
    //     srv.route("GET /assets/{path...}", files.serve());
    //     // in a template: <script type="importmap">{{ "" | importmap }}</script>
    //     //                <script type="module" src="{{ "app.js" | asset }}" integrity="{{ "app.js" | integrity }}"></script>
    class assets {
    public:
        // None: every name unknown
        assets() noexcept = default;

        // The tree's files of the pattern read, hashed (SHA-256 for the
        // name, SHA-384 for the integrity), the text types compressed once
        // (brotli, zstd, gzip at the options' levels: a 200 MB tree at
        // brotli 11 takes minutes, which is what build() is for), the
        // modules' imports read. Past max_files or max_bytes:
        // errc::invalid_argument, before the file past them is read
        SGCL_API static expected<assets, io::error> load(const io::fs& tree, const assets_options& o = {});

        // The same from what build() wrote: no hashing, no compression
        SGCL_API static expected<assets, io::error> from_manifest(const io::fs& built, const assets_options& o = {});

        // Ahead of time (a build step, a program's subcommand): the
        // fingerprinted files, their .br, .zst and .gz, and manifest.json
        // written into out
        SGCL_API static expected<void, io::error> build(const io::fs& tree, const io::fs& out, const assets_options& o = {});

        // The URL of a file by its name in the tree ("app.js" →
        // "/assets/app.3f9a1c0b7e21.js"); std::out_of_range for a name the
        // tree had not
        SGCL_API string url(string_view name) const;

        // Its Subresource Integrity: "sha384-" and the base64 of the digest
        SGCL_API string integrity(string_view name) const;

        // The import map, JSON for <script type="importmap">: {"imports":
        // {...}} with each module's logical URL ("/assets/lib/x.js") and its
        // name ("lib/x.js") mapped to its fingerprinted URL
        SGCL_API string import_map() const;

        // The URLs of the module's static imports, transitively, each once,
        // in the order they are reached (depth first, as written); a
        // dynamic import() is not among them
        SGCL_API vector<string> preload(string_view entry) const;

        // Those as <link rel="modulepreload" href="…" integrity="…"> tags
        SGCL_API string preload_links(string_view entry) const;

        // Those as Link fields (<…>; rel=modulepreload) for a 103 Early
        // Hints (response_writer::send_informational)
        SGCL_API http::headers early_hints(string_view entry) const;

        // The template functions of a pipeline, the name piped in:
        // {{ "app.css" | asset }} (the URL), {{ "app.js" | integrity }},
        // {{ "app.js" | preload | safe_html }} (the links), and
        // {{ "" | importmap }} (the map as a value, which a
        // <script type="importmap"> writes as JSON), added to a table a
        // program passes to parse. A name the files have not: the render
        // throws std::out_of_range
        SGCL_API void add_functions(txt::stencil_functions& f) const;

        // The handler of the prefix: a fingerprinted URL with
        // Cache-Control: public, max-age=31536000, immutable; a logical one
        // ("/assets/app.js") with no-cache; the variants by Accept-Encoding
        // (Vary), a strong ETag of the content's digest, the conditionals and
        // the ranges; any other name 404
        SGCL_API handler serve() const;

        // The files held
        SGCL_API size_t size() const noexcept;

        // The same files: copies of one handle (DESIGN 1002)
        SGCL_INLINE_HOT friend bool operator==(const assets& a, const assets& b) noexcept {
            return a._s == b._s;
        }

    private:
        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT assets(sgcl::detail::FromWord, const tracked_ptr<detail::AssetsState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::AssetsState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::AssetsState>& _handle_word() const noexcept {
            return _s;
        }

        tracked_ptr<detail::AssetsState> _s;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::http::assets_options) == 56);
    static_assert(alignof(sgcl::net::http::assets_options) == 8);
    static_assert(sizeof(sgcl::net::http::assets) == 8);
    static_assert(alignof(sgcl::net::http::assets) == 8);
}
#endif
// ABI layout end
