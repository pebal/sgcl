//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/pop3/detail/wire.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/crypto/md5.h>
#include <sgcl/io/error.h>
#include <sgcl/net/connection.h>
#include <src/net/pop3/detail/wire.h>
#include <src/net/connection_state.h>
#include <src/core/detail/text_simd.h>
#include <src/net/detail/lent.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>

namespace sgcl::inline v1::net::pop3::detail {
    std::string apop_digest(std::string_view timestamp, std::string_view secret) {
        crypto::md5 h;
        h.update(timestamp);
        h.update(secret);
        const auto d = h.value();
        static constexpr char digits[] = "0123456789abcdef";
        std::string out(32, '0');
        for (size_t i = 0; i < 16; ++i) {
            out[2 * i] = digits[uint8_t(d[i]) >> 4];
            out[2 * i + 1] = digits[uint8_t(d[i]) & 15];
        }
        return out;
    }

    bool pop3_iequal(std::string_view a, std::string_view b) noexcept {
        if (a.size() != b.size()) {
            return false;
        }
        for (size_t i = 0; i < a.size(); ++i) {
            if (pop3_upper(a[i]) != pop3_upper(b[i])) {
                return false;
            }
        }
        return true;
    }

    size_t pop3_take_line(std::string_view v, std::string& line, size_t max, bool& too_long) {
        too_long = false;
        size_t nl = v.find('\n');
        if (nl == std::string_view::npos) {
            too_long = v.size() > max + 1;   // the line and the CR of its end
            return 0;
        }
        size_t end = nl > 0 && v[nl - 1] == '\r' ? nl - 1 : nl;
        if (end > max) {
            too_long = true;
            return 0;
        }
        line.assign(v.data(), end);
        return nl + 1;
    }

    size_t pop3_take_multiline(std::string_view v, std::string& out, bool& too_long, size_t max, size_t& scanned) {
        too_long = false;
        size_t end;
        if (v.substr(0, 3) == ".\r\n") {
            end = 0;
        } else {
            const size_t from = scanned > 4 ? scanned - 4 : 0;
            end = sgcl::detail::text_simd::find(v, "\r\n.\r\n", from);
            if (end == std::string_view::npos) {
                scanned = v.size();
                too_long = v.size() > max;
                return 0;
            }
            end += 2;
        }
        scanned = 0;
        out.clear();
        out.reserve(end);
        // the body less the dot that stuffs a line (RFC 1939 §3): the one
        // at its start and each after a CRLF, found by the block filter;
        // the bytes between them go over whole
        std::string_view body = v.substr(0, end);
        size_t copied = !body.empty() && body[0] == '.' ? 1 : 0;
        for (size_t at = copied;;) {
            const size_t dot = sgcl::detail::text_simd::find(body, "\r\n.", at);
            if (dot == std::string_view::npos) {
                break;
            }
            out.append(body.data() + copied, dot + 2 - copied);
            copied = at = dot + 3;
        }
        out.append(body.data() + copied, body.size() - copied);
        return end + 3;
    }

    auto Pop3Wire::try_fill() -> FillTry {
        FillTry t;
        compact();
        auto& impl = net::detail::ConnectionAccess::impl(c);
        auto r = impl.try_read(span<byte>(block->data(), block->size()), t.slow);
        if (t.slow) {
            return t;
        }
        if (!r) {
            t.result = net::detail::fail(r);
            t.done = true;
            return t;
        }
        if (*r) {
            took(**r);
            t.result = **r;
            t.done = true;
            return t;
        }
        t.ready = impl.raw_readable();
        return t;
    }

    bool Pop3Wire::take_line(std::string& line, size_t max, bool& too_long) {
        size_t n = pop3_take_line(std::string_view(buf.data() + at, buf.size() - at), line, max, too_long);
        at += n;
        taken = n;
        scanned = n ? 0 : scanned;   // what follows a line is not searched yet
        return n != 0;
    }

    void pop3_put_multiline(std::string& out, std::string_view text) {
        out.reserve(out.size() + text.size() + text.size() / 64 + 5);
        size_t at = 0;
        while (at < text.size()) {
            const void* found = std::memchr(text.data() + at, '\n', text.size() - at);
            size_t nl = found ? size_t(static_cast<const char*>(found) - text.data()) : text.size();
            if (text[at] == '.') {
                out += '.';
            }
            size_t end = nl;
            if (found && end > at && text[end - 1] == '\r') {
                --end;
            }
            out.append(text.data() + at, end - at);
            out += "\r\n";
            at = found ? nl + 1 : text.size();
        }
        out += ".\r\n";
    }

    bool pop3_put_multiline_part(std::string& out, std::string_view text, size_t& at, bool& line_start, size_t limit) {
        while (at < text.size()) {
            if (out.size() >= limit) {
                return false;
            }
            const size_t room = std::max<size_t>(limit - out.size(), 1024);
            const size_t w = at + std::min(text.size() - at, room);
            if (line_start && text[at] == '.') {
                out += '.';
            }
            const void* found = std::memchr(text.data() + at, '\n', w - at);
            if (found) {
                const size_t nl = size_t(static_cast<const char*>(found) - text.data());
                size_t end = nl;
                if (end > at && text[end - 1] == '\r') {
                    --end;
                }
                out.append(text.data() + at, end - at);
                out += "\r\n";
                at = nl + 1;
                line_start = true;
            } else if (w == text.size()) {
                out.append(text.data() + at, w - at);   // the last line, without a line break of its own
                out += "\r\n";
                at = w;
                line_start = true;
            } else {
                size_t cut = w;
                if (text[cut - 1] == '\r' && cut - 1 > at) {
                    --cut;
                }
                out.append(text.data() + at, cut - at);
                at = cut;
                line_start = false;
            }
        }
        out += ".\r\n";
        return true;
    }

    async::task<expected<size_t, io::error>> pop3_write(net::connection c, const std::string& out) noexcept {
        if (out.empty()) {
            co_return size_t(0);
        }
        co_return co_await net::detail::async_lent_write(c, span<const byte>(reinterpret_cast<const byte*>(out.data()), out.size()));
    }
}
