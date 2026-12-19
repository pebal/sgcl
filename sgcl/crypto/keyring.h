//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/secret.h>

#include <cstddef>

// The keyring of the system the user is logged into: a program's secrets —
// an OAuth refresh token, a password, an API key — kept by the system under
// a service and an account, where a file in plain text is what a program
// does otherwise. Python's keyring, QtKeychain, Go's go-keyring:
//
// - macOS: the Keychain's generic passwords (kSecAttrService and
//   kSecAttrAccount);
// - Windows: Credential Manager's generic credentials, the target
//   "account@service" (Python keyring's);
// - Linux and the BSDs: the Secret Service of the desktop (GNOME Keyring,
//   KWallet's bridge, KeePassXC) over the session D-Bus, the attributes
//   "service" and "username" (Python keyring's and secret-tool's).
//
// Three calls, no handle. They wait: the system may ask the user (a locked
// keyring, an item another program made). The secret goes in as bytes and
// comes out as a secret_bytes, never through managed memory.
namespace sgcl::inline v1::crypto::keyring {
    // The secret of (service, account), stored; one there was is replaced
    SGCL_API expected<void, error> set(string_view service, string_view account, span<const byte> secret);

    // The secret of (service, account): errc::not_found when there is none,
    // errc::unavailable when the system's keyring is not there or refused
    [[nodiscard]] SGCL_API expected<secret_bytes, error> get(string_view service, string_view account);

    // The item of (service, account) removed: errc::not_found when there was
    // none
    SGCL_API expected<void, error> remove(string_view service, string_view account);
}
