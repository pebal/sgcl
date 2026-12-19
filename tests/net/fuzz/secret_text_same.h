//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The invariant of the harnesses whose lines carry a secret's text (DESIGN
// 1582): net's constant-time road (src/net/detail/secret_base64.h) answers
// every text as encoding's codec answers it, the same verdict and the same
// bytes. The texts tried are the input's lines (a '\r' before the '\n'
// taken off) and each line's last word (the argument of an AUTH line, a
// Basic token), so that what the protocol reads is among them whatever the
// harness feeds. Traps on a difference.
#pragma once

#include <sgcl/core/aliases.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/encoding/base32.h>
#include <sgcl/encoding/base64.h>
#include <src/net/detail/secret_base64.h>

#include <algorithm>
#include <cstddef>
#include <string_view>

namespace sgcl_fuzz_secret_text {
    inline void same(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    // base64 (RFC 4648 section 4, padded, strict)
    inline void base64_text(std::string_view t) {
        sgcl::crypto::secret_bytes got;
        const bool ok = sgcl::net::detail::decode_base64_secret(t, got);
        auto want = sgcl::encoding::base64::standard.decode(t);
        same(ok == want.has_value());
        if (ok) {
            same(got.size() == want->size() && std::equal(want->begin(), want->end(), got.as_span().begin()));
        }
    }

    // base32 without padding, strict (an NKEY seed)
    inline void base32_text(std::string_view t) {
        sgcl::crypto::secret_bytes got;
        const bool ok = sgcl::net::detail::decode_base32_secret(t, got);
        auto want = sgcl::encoding::base32::standard.without_padding().decode(t);
        same(ok == want.has_value());
        if (ok) {
            same(got.size() == want->size() && std::equal(want->begin(), want->end(), got.as_span().begin()));
        }
    }

    // Each line of the input and its last word through `f`; at most 64
    // lines of at most 4 KiB, so that the check stays a fraction of the run
    template<class F>
    void lines_and_words(std::string_view in, F f) {
        size_t lines = 0;
        while (!in.empty() && lines++ < 64) {
            const size_t nl = in.find('\n');
            std::string_view line = in.substr(0, nl);
            in.remove_prefix(nl == std::string_view::npos ? in.size() : nl + 1);
            if (!line.empty() && line.back() == '\r') {
                line.remove_suffix(1);
            }
            if (line.size() > 4096) {
                continue;
            }
            f(line);
            const size_t sp = line.rfind(' ');
            if (sp != std::string_view::npos) {
                f(line.substr(sp + 1));
            }
        }
    }

    inline void base64_lines(std::string_view in) {
        lines_and_words(in, [](std::string_view t) { base64_text(t); });
    }

    inline void base32_lines(std::string_view in) {
        lines_and_words(in, [](std::string_view t) { base32_text(t); });
    }
}
