//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): how html_stencil and
// html_stencil_set compile a template of a program in the HTML context a
// call enters it in (src/txt/html_stencil.cpp)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/txt/html_stencil.h>
#include <sgcl/txt/stencil.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace sgcl::inline v1::txt::detail {
    // A template of the program read as HTML from a context: its steps
    // rewritten (targets counted from its first), its calls with the
    // context each stands in, and the context at its ret
    struct HtmlCopy {
        std::vector<StencilStep> steps;
        struct Call {
            size_t step;         // the call's step in steps
            uint32_t call;       // its call in the program's links
            HtmlCtx ctx;         // where it stands
        };
        std::vector<Call> calls;
        HtmlCtx end;
        bool ends = false;       // a ret was reached
    };

    // The steps [begin, end) of s's program read from `start`; the text it
    // rewrites appended to extra. An error where the HTML gives a field no
    // safe place (as html_stencil::parse refuses it)
    optional<stencil_error> html_compile(const stencil& s, std::string_view source, size_t begin, size_t end,
                                         const HtmlCtx& start, std::string& extra, HtmlCopy& out,
                                         HtmlStencilBuilder::SplitHeads& heads);

    // The context a called template begins in, and the one after its call:
    // the call's, but the token a script's text ended with, which the
    // template's text (or the text after it) may continue, is any token
    HtmlCtx html_call_ctx(HtmlCtx c) noexcept;

    // The context after a call: the call's, with what a called template's
    // text may leave otherwise than it found it made unknown (the reading of
    // a slash, the part of a URL, the token before), as where branches meet
    HtmlCtx html_after_call(HtmlCtx c) noexcept;

    // Whether a called template ends in the context it began in: the same
    // but for what html_after_call makes unknown
    bool html_same_end(HtmlCtx a, HtmlCtx b) noexcept;

    // The context table of a set: each distinct context a call stands in,
    // numbered (a copy of a template per context it is entered in)
    // (a call in each of n contexts — a different script token before
    // each — was n² comparisons by a scan: each context is its bytes, what
    // operator== reads of them, in an ordered map)
    struct HtmlCtxTable {
        std::vector<HtmlCtx> list;
        using Key = std::array<char, sizeof(HtmlCtx)>;
        std::map<Key, uint32_t> index;

        uint32_t id(const HtmlCtx& c) {
            HtmlCtx n = c;
            // what operator== does not read: the tail's text past its size,
            // the braces' depths past their count
            for (size_t k = std::min<size_t>(n.js_tail_size, 10); k < 10; ++k) {
                n.js_tail_text[k] = 0;
            }
            for (size_t k = std::min<size_t>(n.braces, 8); k < 8; ++k) {
                n.depth[k] = 0;
            }
            Key key;
            static_assert(alignof(HtmlCtx) == 1, "HtmlCtx: bytes only, no padding between its fields");
            std::memcpy(key.data(), &n, sizeof n);   // fixed size: the context's bytes, every one a field (no padding)
            auto [i, fresh] = index.try_emplace(key, uint32_t(list.size()));
            if (fresh) {
                list.push_back(c);
            }
            return i->second;
        }
    };

    // A step of the program whose b is a step (moved with a copy)
    SGCL_INLINE_HOT bool html_targets(StencilOp op) noexcept {
        return op == StencilOp::branch || op == StencilOp::jump || op == StencilOp::enter
            || op == StencilOp::loop || op == StencilOp::repeat;
    }

    // The expansion a program's contexts may make of it: a template
    // entered in many contexts is a copy in each, all at parse; past this
    // many times the steps it was read into, the parse is refused
    inline constexpr size_t HtmlMaxExpansion = 16;
}
