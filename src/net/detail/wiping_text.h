//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the input buffer of a server
// whose lines may carry a password (pop3's wire, smtp's machine, imap's
// reader; RULES 3.17, DESIGN 975, 1006). Such a line is zeroed in place once it is answered;
// these keep a copy from being left where the buffer was: a growth copies
// the bytes into a new block and zeroes the block it leaves before it is
// freed (a line cut by the network waits there, part of it, while the rest
// comes with a long burst), and dropping the bytes read out moves the rest
// to the front and zeroes what the move leaves behind. Both cost a zeroing
// of the bytes moved, once a growth or a drop, never per byte read. Each
// takes a std::string or a text of another allocator (imap's session keeps
// its command in counted plain memory, sgcl::detail::CountedString).
#include <sgcl/core/detail/bytes.h>
#include <sgcl/crypto/secure_zero.h>

#include <algorithm>
#include <cstddef>

namespace sgcl::inline v1::net::detail {
    // Room for n bytes in s: a growth doubles the room into a new block and
    // zeroes the bytes of the block it leaves
    template<class S>
    void wiping_reserve(S& s, size_t n) {
        if (n > s.capacity()) {
            S grown;
            grown.reserve(std::max(n, s.capacity() * 2));
            grown.append(s);
            crypto::detail::secure_zero(s.data(), s.size());
            s.swap(grown);
        }
    }

    // n bytes appended to s, a growth as wiping_reserve's
    template<class S>
    void wiping_append(S& s, const char* p, size_t n) {
        if (n > s.capacity() - s.size()) {
            wiping_reserve(s, s.size() + n);
        }
        s.append(p, n);
    }

    // A buffer that held a secret (a command line written out) zeroed and
    // emptied, its room kept: the bytes never left for the allocator
    template<class S>
    void wiping_clear(S& s) noexcept {
        crypto::detail::secure_zero(s.data(), s.size());
        s.clear();
    }

    // The first `at` bytes of s dropped: the rest moved to the front, the
    // bytes behind it zeroed
    template<class S>
    void wiping_drop_front(S& s, size_t at) noexcept {
        const size_t rest = s.size() - at;
        sgcl::detail::move_bytes(s.data(), s.data() + at, rest);
        crypto::detail::secure_zero(s.data() + rest, at);
        s.resize(rest);
    }
}
