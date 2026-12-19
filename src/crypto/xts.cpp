//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/crypto/xts.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/crypto/detail/aes_core.h>
#include <sgcl/crypto/detail/bytes.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/xts.h>

#include <cstddef>

namespace sgcl::inline v1::crypto {
    expected<aes_xts, error> aes_xts::from_key(span<const byte> key) noexcept {
        if (!_key_fits(key.size())) {
            return unexpected(error(errc::invalid_key, 0, string(_size_message(key.size()))));
        }
        if (_halves_equal(key)) {
            return unexpected(error(errc::invalid_key, 0, string("aes_xts: the data key and the tweak key are the same")));
        }
        aes_xts x;
        x._setup(key);
        return x;
    }
}

namespace sgcl::inline v1::crypto {
    void aes_xts::_setup(span<const byte> key) noexcept {
        const size_t h = key.size() / 2;
        detail::aes_setup(_key.data, detail::bytes(key.data()), h);
        detail::aes_setup_decrypt(_key.data_decrypt, _key.data);
        detail::aes_setup(_key.tweak, detail::bytes(key.data()) + h, h);
        _key_size = key.size();
    }
}
