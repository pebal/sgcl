//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/encoding/binary.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/binary.h>
#include <sgcl/encoding/error.h>
#include <sgcl/io/buffered.h>
#include <sgcl/io/error.h>

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <utility>

namespace sgcl::inline v1::encoding {
    size_t varint::write(span<byte> at, uint64_t v) noexcept {
        uint8_t b[max_size];
        size_t n = _put(b, v);
        assert(at.size() >= n);
        auto p = reinterpret_cast<uint8_t*>(at.data());
        for (size_t i = 0; i < n; ++i) {
            p[i] = b[i];
        }
        return n;
    }

    auto varint::read(span<const byte> at) noexcept -> expected<pair<uint64_t, size_t>, error> {
        auto p = reinterpret_cast<const uint8_t*>(at.data());
        size_t n = at.size() < max_size ? at.size() : max_size;
        uint64_t v = 0;
        for (size_t i = 0; i < n; ++i) {
            uint8_t b = p[i];
            if (i == max_size - 1 && b > 1) {
                return unexpected<error>(error(errc::out_of_range, i, string("a varint past 64 bits")));
            }
            v |= uint64_t(b & 0x7F) << (7 * i);
            if (b < 0x80) {
                return pair<uint64_t, size_t>(v, i + 1);
            }
        }
        return unexpected<error>(error(errc::unexpected_end, at.size(), string("the bytes end inside a varint")));
    }

    size_t varint::_put(uint8_t* b, uint64_t v) noexcept {
        size_t n = 0;
        while (v >= 0x80) {
            b[n++] = uint8_t(v) | 0x80;
            v >>= 7;
        }
        b[n++] = uint8_t(v);
        return n;
    }

    auto varint::_step(uint64_t& v, size_t i, const expected<size_t, io::error>& r, byte byte) noexcept -> optional<expected<optional<uint64_t>, io::error>> {
        using out = expected<optional<uint64_t>, io::error>;
        if (!r) {
            return out(io::detail::fail(r));
        }
        if (*r == 0) {
            if (i == 0) {
                return out(optional<uint64_t>());
            }
            return out(io::detail::fail(io::error(io::errc::unexpected_eof, "read", "varint")));
        }
        auto b = uint8_t(byte);
        if (i == max_size - 1 && b > 1) {
            return out(io::detail::fail(io::error(make_error_code(errc::out_of_range), "read", "varint")));
        }
        v |= uint64_t(b & 0x7F) << (7 * i);
        if (b < 0x80) {
            return out(optional<uint64_t>(v));
        }
        return nullopt;
    }

    auto varint::_block_read(const io::buffered_reader& in) -> expected<optional<uint64_t>, io::error> {
        uint64_t v = 0;
        for (size_t i = 0;; ++i) {
            byte b {};
            if (auto r = _step(v, i, in.read(span<byte>(&b, 1)), b)) {
                return std::move(*r);
            }
        }
    }

    auto varint::_co_read(io::buffered_reader in) noexcept -> async::task<expected<optional<uint64_t>, io::error>> {   // by value: the task holds the reader
        uint64_t v = 0;
        vector<byte> one(1);   // the byte a read is given, managed: a slice holds its owner (DESIGN 825)
        for (size_t i = 0;; ++i) {
            if (auto r = _step(v, i, co_await in.async_read(one.as_slice()), one[0])) {
                co_return std::move(*r);
            }
        }
    }
}
