//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/encoding/hex.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/encoding/hex.h>
#include <sgcl/io/error.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::encoding {
    namespace detail {
        char* dump_line(char* o, uint64_t offset, const uint8_t* p, size_t n) noexcept {
            static constexpr char Digits[] = "0123456789abcdef";
            int digits = 8;
            while (digits < 16 && (offset >> (4 * digits)) != 0) {
                ++digits;
            }
            for (int i = digits - 1; i >= 0; --i) {
                *o++ = Digits[(offset >> (4 * i)) & 15];
            }
            *o++ = ' ';
            *o++ = ' ';
            for (size_t i = 0; i < 16; ++i) {
                if (i < n) {
                    *o++ = Digits[p[i] >> 4];
                    *o++ = Digits[p[i] & 15];
                } else {
                    *o++ = ' ';
                    *o++ = ' ';
                }
                *o++ = ' ';
                if (i == 7) {
                    *o++ = ' ';
                }
            }
            *o++ = ' ';
            *o++ = '|';
            for (size_t i = 0; i < n; ++i) {
                *o++ = p[i] >= 0x20 && p[i] < 0x7F ? char(p[i]) : '.';
            }
            *o++ = '|';
            *o++ = '\n';
            return o;
        }
    }

    auto hex::dump(span<const byte> data) -> string {
        auto p = reinterpret_cast<const uint8_t*>(data.data());
        size_t n = data.size();
        // A line of 16 bytes is at most 87 characters: past what a
        // string holds, length_error, before the sum can wrap
        if (n / 16 >= string::max_size() / (detail::DumpLineChars + 8)) {
            throw length_error("sgcl::hex::dump: a dump longer than a string can hold");
        }
        // written in place into a string for the bound (only the last
        // line is shorter), its length what the lines took
        return sgcl::detail::StringAccess::bounded<string>((n + 15) / 16 * (detail::DumpLineChars + 8), [&](char* chars) {
            char* o = chars;
            for (size_t i = 0; i < n; i += 16) {
                o = detail::dump_line(o, i, p + i, n - i < 16 ? n - i : 16);
            }
            return size_t(o - chars);
        });
    }

    namespace detail {
        auto HexDumperState::write(span<const byte> data) -> expected<size_t, io::error> {
            if (_error) {
                return io::detail::fail(*_error);
            }
            if (_closed) {
                return io::detail::fail(io::error(io::errc::closed, "write", "hex dump"));
            }
            auto p = reinterpret_cast<const uint8_t*>(data.data());
            auto end = p + data.size();
            for (;;) {
                size_t n = _fill(p, end);
                if (n == 0) {
                    return data.size();
                }
                auto w = _out.write(_span(n));
                if (!w) {
                    _error = w.error();
                    return io::detail::fail(w);
                }
            }
        }

        auto HexDumperState::async_write(slice<const byte> data) noexcept -> async::task<expected<size_t, io::error>> {
            if (_error) {
                co_return io::detail::fail(*_error);
            }
            if (_closed) {
                co_return io::detail::fail(io::error(io::errc::closed, "write", "hex dump"));
            }
            auto p = reinterpret_cast<const uint8_t*>(data.data());
            auto end = p + data.size();
            for (;;) {
                size_t n = _fill(p, end);
                if (n == 0) {
                    co_return data.size();
                }
                auto w = co_await _out.async_write(_chunk(n));
                if (!w) {
                    _error = w.error();
                    co_return io::detail::fail(w);
                }
            }
        }

        auto HexDumperState::close() -> expected<void, io::error> {
            if (_closed || _error) {
                _closed = true;
                return _error ? expected<void, io::error>(io::detail::fail(*_error)) : expected<void, io::error>();
            }
            _closed = true;
            if (size_t n = _final()) {
                auto w = _out.write(_span(n));
                if (!w) {
                    _error = w.error();
                    return io::detail::fail(w);
                }
            }
            return {};
        }

        auto HexDumperState::async_close() noexcept -> async::task<expected<void, io::error>> {
            if (_closed || _error) {
                _closed = true;
                co_return _error ? expected<void, io::error>(io::detail::fail(*_error)) : expected<void, io::error>();
            }
            _closed = true;
            if (size_t n = _final()) {
                auto w = co_await _out.async_write(_chunk(n));
                if (!w) {
                    _error = w.error();
                    co_return io::detail::fail(w);
                }
            }
            co_return expected<void, io::error>();
        }

        size_t HexDumperState::_fill(const uint8_t*& p, const uint8_t* end) noexcept {
            char* o = _chars();
            char* o_end = o + _block->size();
            while (p != end && size_t(o_end - o) >= detail::DumpLineChars + 8) {
                size_t k = std::min(size_t(16 - _n), size_t(end - p));
                detail::copy_bytes(_line + _n, p, k);
                _n += uint8_t(k);
                p += k;
                if (_n == 16) {
                    o = detail::dump_line(o, _offset, _line, 16);
                    _offset += 16;
                    _n = 0;
                }
            }
            return size_t(o - _chars());
        }
    }
}
