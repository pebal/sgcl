//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/smtp/detail/wire.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/text_checks.h>
#include <sgcl/core/expected.h>
#include <sgcl/io/error.h>
#include <sgcl/net/connection.h>
#include <src/net/smtp/detail/wire.h>
#include <src/net/connection_state.h>
#include <src/core/detail/text_simd.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace sgcl::inline v1::net::smtp::detail {
    auto SmtpWire::try_fill() -> FillTry {
        FillTry t;
        _compact();
        auto& impl = net::detail::ConnectionAccess::impl(c);
        auto r = impl.try_read(span<byte>(block->data(), block->size()), t.slow);
        if (t.slow) {
            return t;
        }
        if (!r) {
            t.result = fail(r);
            t.done = true;
            return t;
        }
        if (*r) {
            buf.append(reinterpret_cast<const char*>(block->data()), **r);
            t.result = **r;
            t.done = true;
            return t;
        }
        t.ready = impl.raw_readable();
        return t;
    }

    auto SmtpWire::read_exact(uint64_t n, std::string& out, uint64_t keep_max) noexcept -> async::task<expected<bool, io::error>> {
        while (n) {
            if (buffered() == 0) {
                auto r = co_await fill();
                if (!r) {
                    co_return fail(r);
                }
                if (*r == 0) {
                    co_return false;
                }
            }
            size_t k = size_t(std::min<uint64_t>(n, buffered()));
            if (out.size() < keep_max) {
                out.append(buf.data() + at, size_t(std::min<uint64_t>(k, keep_max - out.size())));
            }
            at += k;
            n -= k;
        }
        co_return true;
    }

    bool smtp_path_ok(std::string_view a) noexcept {
        if (a.size() > 1024 || sgcl::detail::has_control(a) || a.find_first_of("<>") != std::string_view::npos) {
            return false;   // '<' and '>' anywhere, a quoted pair's too
        }
        bool quoted = false;
        for (size_t i = 0; i < a.size(); ++i) {
            const char c = a[i];
            if (c == ' ' && !quoted) {
                return false;
            }
            if (quoted && c == '\\') {
                ++i;   // a quoted pair: the next byte as it is
            } else if (c == '"') {
                quoted = !quoted;
            }
        }
        return !quoted;   // a quoted string closed (a quoted pair's '\\' not the last byte)
    }

    bool smtp_atom(std::string_view s) noexcept {
        bool ok = !s.empty();
        for (char c : s) {
            ok &= smtp_atext(c);
        }
        return ok;
    }

    bool smtp_notify_ok(std::string_view s) noexcept {
        if (smtp_iequal(s, "NEVER")) {
            return true;
        }
        size_t at = 0;
        for (;;) {
            size_t comma = s.find(',', at);
            std::string_view w = s.substr(at, comma == std::string_view::npos ? std::string_view::npos : comma - at);
            if (!smtp_iequal(w, "SUCCESS") && !smtp_iequal(w, "FAILURE") && !smtp_iequal(w, "DELAY")) {
                return false;
            }
            if (comma == std::string_view::npos) {
                return true;
            }
            at = comma + 1;
        }
    }

    std::string xtext_encode(std::string_view s) {
        static constexpr char Hex[] = "0123456789ABCDEF";
        std::string out;
        for (char c : s) {
            uint8_t u = uint8_t(c);
            if (u < 33 || u > 126 || c == '+' || c == '=') {
                out += '+';
                out += Hex[u >> 4];
                out += Hex[u & 15];
            } else {
                out += c;
            }
        }
        return out;
    }

    void smtp_stuffed(std::string_view m, std::string& out, bool dots) {
        out.reserve(out.size() + m.size() + m.size() / 64 + 8);
        // the CRs and LFs of the message 64 bytes at a time in one mask: a
        // CRLF goes over as it is, a bare CR or LF is written as CRLF, a dot
        // at a line's start doubled; the bytes between go over whole
        namespace text_simd = sgcl::detail::text_simd;
        const size_t n = m.size();
        const char* const base = m.data();
        auto breaks = text_simd::block_scanner(base, base + n, text_simd::small_set('\r', '\n'));
        size_t from = 0;   // the bytes from here on not written yet
        size_t at = 0;     // the start of the line
        for (;;) {
            if (dots && at < n && m[at] == '.') {
                out.append(base + from, at - from);
                out += '.';
                from = at;   // the dot itself goes with the line
            }
            const char* q = breaks.next();
            if (q == base + n) {
                break;
            }
            const size_t k = size_t(q - base);
            if (*q == '\r' && k + 1 < n && m[k + 1] == '\n') {
                breaks.next();   // its LF
                at = k + 2;
            } else {
                out.append(base + from, k - from);
                out += "\r\n";
                from = at = k + 1;
            }
        }
        out.append(base + from, n - from);
        const bool line_start = at == n;
        if (!line_start) {
            out += "\r\n";
        }
        if (dots) {
            out += ".\r\n";
        }
    }
}
