//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The signing keys of the module declared, not defined: for the
// requires-clause of a form in a higher module that names the kinds its
// protocol signs with, a key on a PKCS #11 token among them where the
// protocol takes one (tls::identity::from_key, dkim::signer::from_key,
// ssh::private_key::from_key, acme::account_key::from_key), so that its
// header need not bring every key's header (rsa.h and the curves' cost a
// tenth of a second a translation unit). A program that calls such a form
// has its key's header included already. The ECDSA and RSA keys
// are aliases of templates: their public names stand in their keys' headers
// alone (RULES 4: public types are declared in public headers, DESIGN
// 1036), and a header that cannot include those names the same types by
// the detail aliases here
namespace sgcl::inline v1::crypto {
    namespace detail {
        struct P256;
        struct P384;
        struct P521;

        template<class C>
        class EcdsaPrivateKey;

        namespace bn {
            struct OperatorDelete;
        }

        template<class Release>
        class RsaPrivateKey;

        // p256::private_key, p384::private_key, p521::private_key and
        // rsa::private_key, the same types
        using P256Private = EcdsaPrivateKey<P256>;
        using P384Private = EcdsaPrivateKey<P384>;
        using P521Private = EcdsaPrivateKey<P521>;
        using RsaPrivate = RsaPrivateKey<bn::OperatorDelete>;
    }

    namespace ed25519 {
        class private_key;
    }

    namespace ed448 {
        class private_key;
    }

    namespace pkcs11 {
        class private_key;
    }
}
