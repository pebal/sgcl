//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/cose.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/random.h>
#include <sgcl/crypto/x509.h>

#include <cstddef>
#include <cstdint>

// WebAuthn (Web Authentication Level 3, W3C) for the relying party: the
// passkeys of a web site's users. The site sends options that the browser
// passes to navigator.credentials.create() (a registration) or get() (a
// login); the browser's answer, PublicKeyCredential.toJSON(), comes back and
// is verified here (§7.1 and §7.2): the client data (the ceremony's type,
// the challenge the site gave, the origin), the authenticator data (the
// hash of the RP ID, the user's presence and verification, the backup flags,
// the signature counter), the signature by the credential's key (a COSE_Key,
// cose.h), and for a registration the attestation statement of the formats
// none, packed (self or with a certificate chain), fido-u2f and apple —
// whose chain is given to the program, which decides whether it trusts it.
namespace sgcl::inline v1::crypto::webauthn {
    // The site: its RP ID (a registrable domain, "example.com"), the name
    // the browser shows, the origins whose ceremonies it accepts
    struct relying_party {
        string id;
        string name;
        vector<string> origins;
    };

    // The account a credential is made for: its handle (random bytes, no
    // personal data, at most 64), its name and the name shown
    struct user {
        vector<byte> id;
        string name;
        string display_name;
    };

    // A challenge of 32 random bytes, kept by the site until the answer
    inline vector<byte> challenge() {
        return random::bytes(32);
    }

    // What creation_options asks of the browser beside the parties
    struct creation_settings {
        vector<cose::algorithm> algorithms = vector<cose::algorithm>{cose::algorithm::es256, cose::algorithm::eddsa, cose::algorithm::rs256};
        string user_verification = "preferred";   // "required", "preferred", "discouraged"
        string resident_key = "required";         // "required" (a passkey), "preferred", "discouraged"
        string attestation = "none";              // "none", "indirect", "direct", "enterprise"
        vector<vector<byte>> exclude;             // the ids of the user's credentials, not to be made again
        uint32_t timeout_ms = 300000;
    };

    // How the attestation of a registration vouches for the authenticator
    enum class attestation_type : uint8_t {
        none,    // "none": no statement
        self,    // packed without x5c: signed by the credential's own key
        basic    // a certificate chain (packed's x5c, fido-u2f, apple), for the program's trust policy
    };

    // A registered credential, what the site stores beside the account
    struct credential {
        vector<byte> id;
        cose::key public_key;
        uint32_t sign_count = 0;
        bool user_verified = false;
        bool backup_eligible = false;
        bool backed_up = false;
        array<byte, 16> aaguid{};
        string attestation_format;
        attestation_type attestation = attestation_type::none;
        vector<x509::certificate> certificates;   // the attestation's x5c, the leaf first
        vector<string> transports;
    };

    struct registration_options {
        bool require_user_verification = false;
        vector<cose::algorithm> algorithms = vector<cose::algorithm>{cose::algorithm::es256, cose::algorithm::eddsa, cose::algorithm::rs256};
        bool allow_cross_origin = false;   // clientData's crossOrigin true (an iframe of another origin) refused by default
    };

    // What a login establishes: the credential, its new counter (to store),
    // the flags, the user handle the authenticator gave (a discoverable
    // credential's)
    struct authentication {
        vector<byte> credential_id;
        uint32_t sign_count = 0;
        bool user_verified = false;
        bool backup_eligible = false;
        bool backed_up = false;
        vector<byte> user_handle;
    };

    struct authentication_options {
        bool require_user_verification = false;
        bool allow_counter_regression = false;   // a counter not above the stored one refused by default (a clone, §6.1.1)
        bool allow_cross_origin = false;
    };

    // PublicKeyCredentialCreationOptionsJSON (§5.4 and §5.1.7), what the
    // page gives PublicKeyCredential.parseCreationOptionsFromJSON() and then
    // navigator.credentials.create({publicKey: ...})
    SGCL_API string creation_options(const relying_party& rp, const user& u, span<const byte> challenge, const creation_settings& s = {});

    // PublicKeyCredentialRequestOptionsJSON, for navigator.credentials.get():
    // allow the ids of the account's credentials, or none for a passkey the
    // user picks
    SGCL_API string request_options(const relying_party& rp, span<const byte> challenge, const vector<vector<byte>>& allow = {},
                                  string_view user_verification = "preferred");

    // A registration (§7.1): the browser's PublicKeyCredential.toJSON() of
    // create(), against the challenge the site gave for it
    [[nodiscard]] SGCL_API expected<credential, error> verify_registration(const relying_party& rp, string_view response_json, span<const byte> challenge,
                                                                         const registration_options& o = {});

    // The id of the credential an authentication's answer is of: what the
    // site finds the stored credential by before verify_authentication
    SGCL_API expected<vector<byte>, error> credential_id(string_view response_json);

    // A login (§7.2): the browser's PublicKeyCredential.toJSON() of get(),
    // against the challenge given and the credential stored
    [[nodiscard]] SGCL_API expected<authentication, error> verify_authentication(const relying_party& rp, string_view response_json, span<const byte> challenge,
                                                                               const credential& stored, const authentication_options& o = {});
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::crypto::webauthn::relying_party) == 40);
    static_assert(alignof(sgcl::crypto::webauthn::relying_party) == 8);
    static_assert(sizeof(sgcl::crypto::webauthn::user) == 40);
    static_assert(alignof(sgcl::crypto::webauthn::user) == 8);
    static_assert(sizeof(sgcl::crypto::webauthn::creation_settings) == 80);
    static_assert(alignof(sgcl::crypto::webauthn::creation_settings) == 8);
    static_assert(sizeof(sgcl::crypto::webauthn::credential) == 320);
    static_assert(alignof(sgcl::crypto::webauthn::credential) == 8);
    static_assert(sizeof(sgcl::crypto::webauthn::registration_options) == 40);
    static_assert(alignof(sgcl::crypto::webauthn::registration_options) == 8);
    static_assert(sizeof(sgcl::crypto::webauthn::authentication) == 56);
    static_assert(alignof(sgcl::crypto::webauthn::authentication) == 8);
    static_assert(sizeof(sgcl::crypto::webauthn::authentication_options) == 3);
    static_assert(alignof(sgcl::crypto::webauthn::authentication_options) == 1);
}
#endif
// ABI layout end
