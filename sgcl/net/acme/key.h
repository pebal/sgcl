//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/api.h>   // SGCL_API
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/req.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/crypto/ed25519.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/p256.h>
#include <sgcl/crypto/p384.h>
#include <sgcl/crypto/rsa.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/io/error.h>
#include <sgcl/net/tls.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/crypto/family.h>
#include <sgcl/crypto/jose.h>
#include <sgcl/encoding/base64.h>
#include <sgcl/encoding/json.h>

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>

// The key of an ACME account and the JSON Web Signatures made with it
// (RFC 7515, in the flattened JSON form RFC 8555 §6.2 asks for), through
// crypto::jose: ES256 over P-256 (the default, what Let's Encrypt and Go's
// autocert use), ES384 over P-384, EdDSA over Ed25519 (RFC 8037) where the
// CA takes it, RS256 for an existing RSA key. The public key as a JWK (RFC
// 7517) in RFC 7638's canonical text and its thumbprint, which every key
// authorization of a challenge is made of.
namespace sgcl::inline v1::net::acme {
    // The JWS algorithm of a key (RFC 7518 §3.1, RFC 8037 §3.1)
    enum class key_algorithm : uint8_t {
        es256,   // ECDSA P-256 with SHA-256
        es384,   // ECDSA P-384 with SHA-384
        eddsa,   // Ed25519
        rs256,   // RSA PKCS #1 v1.5 with SHA-256
    };

    class account_key;

    namespace detail {
        using tls::detail::IdentityKey;

        // The key (a jose::jwk: its private half in plain memory, zeroed by
        // its own destructor when the last handle's state is collected) and
        // what is made of its public half once: the JWK in RFC 7638's
        // canonical text, the JWK as a JSON value for the headers, the
        // thumbprint, the algorithm's name
        struct KeyState;   // src/net/acme/key_state.h (the library's alone)

        struct KeyAccess {
            static const KeyState& state(const account_key& k) noexcept;
        };

        SGCL_INLINE_HOT string b64(span<const byte> data) {
            return encoding::base64::raw_url.encode(data);
        }

        SGCL_INLINE_HOT string b64(std::string_view text) {
            return encoding::base64::raw_url.encode(span<const byte>(reinterpret_cast<const byte*>(text.data()), text.size()));
        }

        template<class A>
        SGCL_INLINE_HOT span<const byte> bytes_of(const A& a) noexcept {
            return span<const byte>(reinterpret_cast<const byte*>(a.data()), a.size());
        }

        // The public JWK of a key, its required members in lexicographic
        // order with no white space: the text RFC 7638 §3 hashes for the
        // thumbprint, the members as crypto::jose writes them
        SGCL_API string jwk_of(const crypto::jose::jwk& k);

        SGCL_INLINE_HOT const char* alg_of(const crypto::jose::jwk& k) noexcept {
            if (k.type() == crypto::jose::key_type::rsa) {
                return "RS256";
            }
            if (k.type() == crypto::jose::key_type::okp) {
                return "EdDSA";
            }
            return k.crv().as_string_view() == "P-384" ? "ES384" : "ES256";
        }

        // A JWS in the flattened JSON serialization (RFC 7515 §7.2.2) of a
        // payload (the empty payload of a POST-as-GET, RFC 8555 §6.3, is
        // ""), signed by crypto::jose: the protected header is alg, then the
        // header's members (ECDSA as R || S of fixed size, RFC 7518 §3.4)
        SGCL_API string jws(const KeyState& k, const encoding::json& header, const string& payload);

        // The same for a request: a key closed (account_key::close(), its
        // jwk's std::logic_error) is io::errc::closed of op; an RSA
        // signature that fails its fault check (crypto's std::runtime_error)
        // is crypto::errc::invalid_key of op, no signature sent
        SGCL_API expected<string, io::error> request_jws(const KeyState& k, const encoding::json& header, const string& payload, const char* op) noexcept;

        // The protected header of a request (RFC 8555 §6.2) less its alg,
        // which the signer writes: the account's URL as kid, or the JWK
        // where there is no account yet (newAccount, a revocation by the
        // certificate's key); the nonce; the URL
        SGCL_API encoding::json header(const KeyState& k, const string& kid, const string& nonce, const string& url);

        // The external account binding of a newAccount (RFC 8555 §7.3.4):
        // a JWS of the account's JWK under the CA's MAC key, HS256, the
        // key's id as kid, the newAccount URL. Made here rather than by
        // crypto::jose, which refuses an HMAC key shorter than its digest
        // (RFC 7518 §3.2): RFC 8555 sets no length, and a CA's key may be
        // shorter
        SGCL_API string eab(const KeyState& k, const string& key_id, span<const byte> mac_key, const string& url);

        SGCL_API tracked_ptr<KeyState> make_key_state(const crypto::jose::jwk& key);

        // The jose::jwk of an identity's key, a clone of it, for the four
        // kinds ACME signs with (P-256, P-384, Ed25519, RSA); none for
        // another kind (P-521, Ed448) or a key on a token (an empty
        // IdentityKey), which revoke_by_key refuses as unsupported
        SGCL_API optional<crypto::jose::jwk> jwk_of_identity(const IdentityKey& k);

        inline io::error key_error(const char* what) noexcept {
            return io::error(crypto::errc::malformed, "acme key", string(what));
        }

        // The bits of an RSA JWK's modulus (written without leading zeros)
        SGCL_API size_t rsa_bits(const crypto::jose::jwk& k) noexcept;
    }

    // The key of an ACME account: a handle of one word, its copies the same
    // key, safe from many threads; the private key lives in unmanaged
    // memory and is never copied, zeroed by close() for every copy. A new
    // one is P-256 (ES256) unless asked otherwise; one read from PEM keeps
    // its kind
    class account_key {
    public:
        // A new P-256 key
        SGCL_INLINE_HOT account_key()
        : account_key(key_algorithm::es256) {
        }

        // A new key of the algorithm (RS256: 2048 bits)
        explicit account_key(key_algorithm a)
        : _s(detail::make_key_state(_generate(a))) {
        }

        // A key in PEM (PKCS #8 "PRIVATE KEY" of the four kinds, SEC 1 "EC
        // PRIVATE KEY", PKCS #1 "RSA PRIVATE KEY"), the first key block of
        // the text; its bytes read where they lie (a secret_bytes of
        // crypto::read_secret). crypto::errc::unsupported for a well-formed
        // key of another kind or an RSA key under 2048 bits,
        // crypto::errc::malformed for text that is no key
        SGCL_API static expected<account_key, io::error> from_pem(span<const byte> pem) noexcept;

        // A key the program holds, of a kind ACME signs with: ECDSA on P-256
        // (ES256) or P-384 (ES384), Ed25519 (EdDSA), RSA (RS256; a key of
        // another kind does not compile). The key is cloned into the
        // handle's own unmanaged block; the program's stays the program's.
        // crypto::errc::unsupported as an io::error of op "acme key" for an
        // RSA key under 2048 bits, as from_pem; a key moved from is
        // std::logic_error
        static expected<account_key, io::error> from_key(const req::declares<crypto::family::signer> auto& key)
        requires sgcl::detail::OneOf<decltype(key), crypto::p256::private_key, crypto::p384::private_key, crypto::ed25519::private_key,
                                     crypto::rsa::private_key> {
            return _from_key(crypto::jose::jwk(key.clone()));
        }

        // The key in PEM, "PRIVATE KEY" over its PKCS #8: a secret_text,
        // never managed memory, zeroed when it goes (its bytes through
        // as_span(), for io::write_file with permissions 0600);
        // std::logic_error after close()
        SGCL_API crypto::secret_text to_pem() const;

        // The end of the key's work (RULES 3.17): its private key zeroed and
        // freed at once, or by the last signature running on another thread
        // when it ends, for this handle and every copy (a client's and a
        // manager's options among them); a second call does nothing. Then a
        // client's next request signed by it answers io::errc::closed and
        // to_pem() throws std::logic_error; algorithm(), jwk(),
        // thumbprint(), key_authorization() and == answer as before
        SGCL_API void close() noexcept;

        SGCL_API key_algorithm algorithm() const noexcept;

        // The public key as a JWK (RFC 7517), its members in the order of
        // RFC 7638: {"crv":"P-256","kty":"EC","x":"…","y":"…"}
        SGCL_API const string& jwk() const noexcept;

        // The JWK thumbprint (RFC 7638): SHA-256 of jwk(), base64url
        SGCL_API const string& thumbprint() const noexcept;

        // The key authorization of a challenge's token (RFC 8555 §8.1):
        // token "." thumbprint
        SGCL_API string key_authorization(string_view token) const;

        // The same key
        SGCL_API friend bool operator==(const account_key& a, const account_key& b) noexcept;

    private:
        friend struct detail::KeyAccess;
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT explicit account_key(tracked_ptr<detail::KeyState> s) noexcept
        : _s(std::move(s)) {
        }

        SGCL_API static crypto::jose::jwk _generate(key_algorithm a);

        // from_key's JWK checked (RSA of 2048 bits and more) and held
        SGCL_API static expected<account_key, io::error> _from_key(const crypto::jose::jwk& key);

        SGCL_INLINE_HOT account_key(sgcl::detail::FromWord, const tracked_ptr<detail::KeyState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::KeyState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::KeyState>& _handle_word() const noexcept {
            return _s;
        }

        tracked_ptr<detail::KeyState> _s;
    };

    namespace detail {
        SGCL_INLINE_HOT const KeyState& KeyAccess::state(const account_key& k) noexcept {
            return *k._s;
        }
    }
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::acme::account_key) == 8);
    static_assert(alignof(sgcl::net::acme::account_key) == 8);
}
#endif
// ABI layout end
