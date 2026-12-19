//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The curves' key shares, instantiated once (key_share.h, DESIGN 574)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/crypto/p256.h>
#include <sgcl/crypto/p384.h>
#include <sgcl/crypto/p521.h>
#include <src/net/tls/detail/key_share.h>

#include <cstdint>

namespace sgcl::inline v1::net::tls::detail::key_share_detail {
    template SGCL_API crypto::p256::ecdh_key ec_key<crypto::p256::ecdh_key, 32>(const Entropy&) noexcept;
    template SGCL_API crypto::p384::ecdh_key ec_key<crypto::p384::ecdh_key, 48>(const Entropy&) noexcept;
    template SGCL_API crypto::p521::ecdh_key ec_key<crypto::p521::ecdh_key, 66>(const Entropy&) noexcept;
    template SGCL_API bool ec_shared<crypto::p256::ecdh_key, crypto::p256::public_key>(const crypto::p256::ecdh_key&, span<const byte>, uint8_t*) noexcept;
    template SGCL_API bool ec_shared<crypto::p384::ecdh_key, crypto::p384::public_key>(const crypto::p384::ecdh_key&, span<const byte>, uint8_t*) noexcept;
    template SGCL_API bool ec_shared<crypto::p521::ecdh_key, crypto::p521::public_key>(const crypto::p521::ecdh_key&, span<const byte>, uint8_t*) noexcept;
}
