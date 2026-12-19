//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/crypto/secret.h>

#include <span>
#include <string_view>

// A secret of a test's bytes, for a field of options that holds a secret by
// value (hpke::options::psk, blake2_options::key, pkcs12::secret_entry::value;
// DESIGN 838): the bytes copied into a secret_bytes of its own, zeroed when it
// goes, never into a vector
inline sgcl::crypto::secret_bytes secret_of(sgcl::span<const sgcl::byte> b) noexcept {
    sgcl::crypto::secret_bytes s(b.size());
    sgcl::detail::copy_bytes(s.as_span().data(), b.data(), b.size());
    return s;
}

// The same of a text's bytes (an id: hpke::options::psk_id in hpke_fuzz)
inline sgcl::crypto::secret_bytes secret_of(std::string_view text) noexcept {
    return secret_of(std::as_bytes(std::span<const char>(text.data(), text.size())));
}
