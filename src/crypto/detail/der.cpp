//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/crypto/detail/der.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/crypto/detail/der.h>

#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::crypto::detail {
    bool DerReader::read_bool(bool& value) noexcept {
        DerReader c;
        size_t pos = _pos;
        if (!read(der::boolean, c) || c._n != 1 || (c._p[0] != 0x00 && c._p[0] != 0xff)) {
            _pos = pos;
            return false;
        }
        value = c._p[0] != 0;
        return true;
    }

    bool DerReader::read_bit_string(const unsigned char*& p, size_t& n, unsigned& unused) noexcept {
        DerReader c;
        size_t pos = _pos;
        if (!read(der::bit_string, c) || c._n == 0) {
            _pos = pos;
            return false;
        }
        unsigned u = c._p[0];
        if (u > 7 || (c._n == 1 && u != 0) || (c._n > 1 && (c._p[c._n - 1] & ((1u << u) - 1)) != 0)) {
            _pos = pos;
            return false;
        }
        p = c._p + 1;
        n = c._n - 1;
        unused = u;
        return true;
    }

    bool DerReader::read_small_unsigned(uint64_t& value) noexcept {
        const unsigned char* p;
        size_t n;
        size_t pos = _pos;
        if (!read_unsigned_bytes(p, n) || n > 8 || (n == 8 && (p[0] & 0x80) != 0)) {
            _pos = pos;
            return false;
        }
        uint64_t v = 0;
        for (size_t i = 0; i < n; ++i) {
            v = v << 8 | p[i];
        }
        value = v;
        return true;
    }

    bool DerReader::read_time(int64_t& seconds) noexcept {
        DerReader c;
        size_t pos = _pos;
        unsigned char tag = peek(der::utc_time) ? der::utc_time : der::generalized_time;
        if (!read(tag, c) || !time_of(tag, c._p, c._n, seconds)) {
            _pos = pos;
            return false;
        }
        return true;
    }

    bool DerReader::read_unsigned_bytes(const unsigned char*& p, size_t& n) noexcept {
        DerReader c;
        size_t pos = _pos;
        if (!read(der::integer, c)) {
            return false;
        }
        const unsigned char* q = c.data();
        size_t m = c.size();
        if (m == 0 || (q[0] & 0x80) != 0 || (m > 1 && q[0] == 0 && (q[1] & 0x80) == 0)) {
            _pos = pos;
            return false;
        }
        if (q[0] == 0 && m > 1) {
            ++q;
            --m;
        }
        p = q;
        n = m;
        return true;
    }
}
