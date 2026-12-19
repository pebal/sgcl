//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/crypto/nonce_counter.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/crypto/detail/bytes.h>
#include <sgcl/crypto/nonce_counter.h>

namespace sgcl::inline v1::crypto {
    auto nonce_counter::next() -> array<byte, 12> {
        if (_spent) {
            throw out_of_range("sgcl::crypto::nonce_counter: every nonce has been used (or the counter was moved from)");
        }
        array<byte, 12> n;
        detail::store_be32(detail::bytes(n.data()), _high);
        detail::store_be64(detail::bytes(n.data()) + 4, _low);
        if (++_low == 0 && ++_high == 0) {
            _spent = true;
        }
        return n;
    }
}
