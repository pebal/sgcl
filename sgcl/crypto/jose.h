//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/req.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/crypto/p521.h>
#include <sgcl/crypto/ed25519.h>
#include <sgcl/crypto/ed448.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/hash_id.h>
#include <sgcl/crypto/p256.h>
#include <sgcl/crypto/p384.h>
#include <sgcl/crypto/rsa.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/x25519.h>
#include <sgcl/crypto/x448.h>
#include <sgcl/crypto/detail/jose_text.h>
#include <sgcl/crypto/detail/key_pem.h>
#include <sgcl/encoding/json.h>

#include <cstdint>
#include <array>
#include <utility>
#include <variant>

namespace sgcl::inline v1::crypto::jose {
    // "alg" (RFC 7518 §3.1 and §4.1, RFC 8037 §3.1): the algorithm of a
    // JWS's signature or of a JWE's key management; one list, as the
    // registry has it
    enum class algorithm : uint8_t {
        hs256 = 1,
        hs384,
        hs512,
        rs256,
        rs384,
        rs512,
        ps256,
        ps384,
        ps512,
        es256,
        es384,
        es512,
        eddsa,
        rsa_oaep,
        rsa_oaep_256,
        a128kw,
        a192kw,
        a256kw,
        a128gcmkw,
        a192gcmkw,
        a256gcmkw,
        dir,
        ecdh_es,
        ecdh_es_a128kw,
        ecdh_es_a192kw,
        ecdh_es_a256kw
    };

    // "enc" (RFC 7518 §5.1): the content encryption of a JWE
    enum class encryption : uint8_t {
        a128cbc_hs256 = 1,
        a192cbc_hs384,
        a256cbc_hs512,
        a128gcm,
        a192gcm,
        a256gcm
    };

    // "kty" (RFC 7518 §6.1, RFC 8037 §2)
    enum class key_type : uint8_t {
        ec = 1,
        rsa,
        oct,
        okp
    };

    class jwk;
    class jwk_set;
}

namespace sgcl::inline v1::crypto::detail {
    using jose::algorithm;
    using jose::encryption;
    using jose::key_type;

    // --- the names of the registries -------------------------------------

    struct AlgName {
        algorithm alg;
        std::string_view name;
    };

    inline constexpr AlgName AlgNames[] = {
        {algorithm::hs256, "HS256"}, {algorithm::hs384, "HS384"}, {algorithm::hs512, "HS512"},
        {algorithm::rs256, "RS256"}, {algorithm::rs384, "RS384"}, {algorithm::rs512, "RS512"},
        {algorithm::ps256, "PS256"}, {algorithm::ps384, "PS384"}, {algorithm::ps512, "PS512"},
        {algorithm::es256, "ES256"}, {algorithm::es384, "ES384"}, {algorithm::es512, "ES512"}, {algorithm::eddsa, "EdDSA"},
        {algorithm::rsa_oaep, "RSA-OAEP"}, {algorithm::rsa_oaep_256, "RSA-OAEP-256"},
        {algorithm::a128kw, "A128KW"}, {algorithm::a192kw, "A192KW"}, {algorithm::a256kw, "A256KW"},
        {algorithm::a128gcmkw, "A128GCMKW"}, {algorithm::a192gcmkw, "A192GCMKW"}, {algorithm::a256gcmkw, "A256GCMKW"},
        {algorithm::dir, "dir"}, {algorithm::ecdh_es, "ECDH-ES"}, {algorithm::ecdh_es_a128kw, "ECDH-ES+A128KW"},
        {algorithm::ecdh_es_a192kw, "ECDH-ES+A192KW"}, {algorithm::ecdh_es_a256kw, "ECDH-ES+A256KW"}};

    struct EncName {
        encryption enc;
        std::string_view name;
    };

    inline constexpr EncName EncNames[] = {
        {encryption::a128cbc_hs256, "A128CBC-HS256"}, {encryption::a192cbc_hs384, "A192CBC-HS384"},
        {encryption::a256cbc_hs512, "A256CBC-HS512"}, {encryption::a128gcm, "A128GCM"},
        {encryption::a192gcm, "A192GCM"}, {encryption::a256gcm, "A256GCM"}};

    // The name of a value of the enumeration; a value cast from a number
    // that is none of the list is a broken contract
    SGCL_API std::string_view jose_name(algorithm a);

    SGCL_API std::string_view jose_name(encryption e);

    SGCL_API optional<algorithm> jose_alg(std::string_view s) noexcept;

    SGCL_API optional<encryption> jose_enc(std::string_view s) noexcept;

    SGCL_INLINE_HOT bool is_signature(algorithm a) noexcept {
        return a >= algorithm::hs256 && a <= algorithm::eddsa;
    }

    SGCL_INLINE_HOT bool is_hmac(algorithm a) noexcept {
        return a >= algorithm::hs256 && a <= algorithm::hs512;
    }

    // The digest of a signature algorithm (EdDSA's is its own)
    SGCL_INLINE_HOT hash_id jose_hash(algorithm a) noexcept {
        switch (a) {
            case algorithm::hs384:
            case algorithm::rs384:
            case algorithm::ps384:
            case algorithm::es384: return hash_id::sha384;
            case algorithm::hs512:
            case algorithm::rs512:
            case algorithm::ps512:
            case algorithm::es512: return hash_id::sha512;
            default: return hash_id::sha256;
        }
    }

    // The key of an AES key wrap or AES-GCM key wrap, in bytes; 0 for any
    // other algorithm
    SGCL_INLINE_HOT size_t jose_wrap_key_size(algorithm a) noexcept {
        switch (a) {
            case algorithm::a128kw:
            case algorithm::a128gcmkw:
            case algorithm::ecdh_es_a128kw: return 16;
            case algorithm::a192kw:
            case algorithm::a192gcmkw:
            case algorithm::ecdh_es_a192kw: return 24;
            case algorithm::a256kw:
            case algorithm::a256gcmkw:
            case algorithm::ecdh_es_a256kw: return 32;
            default: return 0;
        }
    }

    // The content key of an encryption, in bytes
    SGCL_INLINE_HOT size_t jose_cek_size(encryption e) noexcept {
        switch (e) {
            case encryption::a128cbc_hs256: return 32;
            case encryption::a192cbc_hs384: return 48;
            case encryption::a256cbc_hs512: return 64;
            case encryption::a128gcm: return 16;
            case encryption::a192gcm: return 24;
            case encryption::a256gcm: return 32;
        }
        return 0;
    }

    // --- the key ----------------------------------------------------------

    // The odd primes to 1427 under which 65537 does not generate the whole
    // multiplicative group, with its order there: only these can tell a
    // modulus of ROCA's form from another. Made when the program is
    // compiled, the most telling first (the smallest share of the group)
    struct RocaPrime {
        uint16_t p;
        uint16_t order;
    };

    inline constexpr auto RocaPrimes = [] {
        std::array<RocaPrime, 230> t{};
        size_t n = 0;
        for (uint32_t p = 3; p <= 1427; p += 2) {
            bool prime = true;
            for (uint32_t q = 3; q * q <= p; q += 2) {
                prime &= p % q != 0;
            }
            if (!prime) {
                continue;
            }
            const uint32_t g = 65537 % p;
            uint32_t x = g;
            uint32_t order = 1;
            while (x != 1) {
                x = x * g % p;
                ++order;
            }
            if (order < p - 1) {
                t[n++] = RocaPrime{uint16_t(p), uint16_t(order)};
            }
        }
        // by order / (p - 1), ascending
        for (size_t i = 0; i < n; ++i) {
            for (size_t j = i + 1; j < n; ++j) {
                if (uint32_t(t[j].order) * (t[i].p - 1u) < uint32_t(t[i].order) * (t[j].p - 1u)) {
                    RocaPrime x = t[i];
                    t[i] = t[j];
                    t[j] = x;
                }
            }
        }
        return std::pair<std::array<RocaPrime, 230>, size_t>(t, n);
    }();

    // Whether an RSA modulus has the fingerprint of the Infineon keys of
    // CVE-2017-15361 (ROCA, Nemec et al., CCS 2017): their primes are
    // k M + (65537^a mod M), M the product of the first 126 primes for keys
    // of 1984 to 3936 bits (225 for 3968 to 4096), so n mod p lies in the
    // subgroup 65537 generates mod every odd prime p of M: r^order is 1. A
    // modulus that passes for every one is refused; one at random does with
    // odds of 2^-167 (2^-281), and is told apart after a few primes. Sizes
    // the generator never made are not checked. The modulus is public
    SGCL_API bool rsa_roca(const vector<byte>& n, size_t bits) noexcept;

    // One key of the kinds a JWK has, in plain memory: never copied, each
    // alternative zeroing its own secret when it goes
    struct JoseKey {
        bool roca = false;   // an RSA modulus of CVE-2017-15361, found when the key is made or read

        std::variant<std::monostate, secret_bytes, p256::private_key, p256::public_key, p384::private_key, p384::public_key,
                     rsa::private_key, rsa::public_key, ed25519::private_key, ed25519::public_key, x25519::private_key,
                     x25519::public_key, p521::private_key, p521::public_key, ed448::private_key, ed448::public_key,
                     x448::private_key, x448::public_key>   // 14-17 appended (c1-g3b)
            k;

        template<class T>
        SGCL_INLINE_HOT const T* get() const noexcept {
            return std::get_if<T>(&k);
        }

        // The ROCA flag set from the key's modulus
        SGCL_API void check_rsa();

        SGCL_API key_type type() const noexcept;

        SGCL_API bool is_private() const noexcept;

        SGCL_API std::string_view crv() const noexcept;

        // The public key of an RSA key, private or public
        SGCL_API const rsa::public_key* rsa_public(optional<rsa::public_key>& tmp) const;

        SGCL_API size_t rsa_bits() const;

        // The key with its private half left behind
        SGCL_API std::unique_ptr<JoseKey> public_half() const;
    };

    // --- the members of a JWK --------------------------------------------

    // The public members of the key itself, in RFC 7517's order (kty, crv,
    // x, y; kty, n, e; kty, crv, x; kty), as text
    SGCL_API std::string jwk_key_members(const JoseKey& key);

    // The private members of a private key, ",\"d\":\"…\"" and the rest,
    // into a secret text: the scalar, the seed, RSA's numbers read back from
    // its PKCS #1 DER (a secret_bytes), the octets of a symmetric key
    SGCL_API void jwk_private_members(const JoseKey& key, SecretText& out);

    // RFC 7638 §3: the required members of the key in lexicographic order,
    // no white space; hashed. For an oct key the text holds the key, so it
    // is made in a secret text
    SGCL_API vector<byte> jwk_thumbprint(const JoseKey& key, hash_id h);

    // --- a JWK read --------------------------------------------------------

    SGCL_INLINE_HOT error jose_error(errc code, std::string_view what) noexcept {
        std::string m = "sgcl::crypto::jose: ";
        m += what;
        return error(code, string(m));
    }

    // The private members every kind may carry, never handed to encoding::json
    SGCL_INLINE_HOT bool jwk_private_member(std::string_view k) noexcept {
        // by length first: one comparison of a character or two for most names
        switch (k.size()) {
            case 1: return k[0] == 'd' || k[0] == 'p' || k[0] == 'q' || k[0] == 'k' || k[0] == 'r' || k[0] == 't';
            case 2: return k == "dp" || k == "dq" || k == "qi";
            case 3: return k == "oth";
            default: return false;
        }
    }

    // What a JWK's text gives: the key in plain memory and the public
    // members as one JSON object
    struct JwkRead {
        std::unique_ptr<JoseKey> key;
        encoding::json params;
    };

    // An EC key of a curve: the point checked on the curve, d checked to
    // be its scalar
    template<class Pub, class Priv>
    expected<void, error> jwk_ec(JoseKey& key, span<const byte> point, const optional<secret_bytes>& d, size_t n) noexcept {
        auto p = Pub::from_bytes(point);
        if (!p) {
            return unexpected(jose_error(errc::invalid_key, "JWK: x and y are not a point of the curve"));
        }
        if (!d) {
            key.k.template emplace<Pub>(*p);
            return {};
        }
        if (d->size() != n) {
            return unexpected(jose_error(errc::invalid_key, "JWK: d is not of the curve's size"));
        }
        auto s = Priv::from_bytes(d->as_span());
        if (!s) {
            return unexpected(jose_error(errc::invalid_key, "JWK: d is not a scalar of the curve"));
        }
        if (!(s->public_key() == *p)) {
            return unexpected(jose_error(errc::invalid_key, "JWK: d is not the private key of x and y"));
        }
        key.k.template emplace<Priv>(std::move(*s));
        return {};
    }

    // An OKP key (RFC 8037): Ed25519's and Ed448's d is the seed, X25519's and X448's the scalar
    template<class Pub, class Priv>
    expected<void, error> jwk_okp(JoseKey& key, span<const byte> x, const optional<secret_bytes>& d) noexcept {
        auto p = Pub::from_bytes(x);
        if (!p) {
            return unexpected(jose_error(errc::invalid_key, "JWK: x is not a public key of the curve"));
        }
        if (!d) {
            key.k.template emplace<Pub>(*p);
            return {};
        }
        expected<Priv, error> s = [&] {
            if constexpr (std::is_same_v<Priv, ed25519::private_key> || std::is_same_v<Priv, ed448::private_key>) {
                return Priv::from_seed(d->as_span());
            } else {
                return Priv::from_bytes(d->as_span());
            }
        }();
        if (!s) {
            return unexpected(jose_error(errc::invalid_key, "JWK: d is not a private key of the curve"));
        }
        if (!(s->public_key() == *p)) {
            return unexpected(jose_error(errc::invalid_key, "JWK: d is not the private key of x"));
        }
        key.k.template emplace<Priv>(std::move(*s));
        return {};
    }

    // An RSA private key of its numbers: written as PKCS #1 DER in a writer
    // on the stack (zeroed when it goes) and read by rsa's own reader, which
    // checks that the numbers agree
    SGCL_API expected<void, error> jwk_rsa_private(JoseKey& key, span<const byte> n, span<const byte> e, span<const byte> d,
                                                 const optional<secret_bytes> (&parts)[5]) noexcept;

    SGCL_API expected<JwkRead, error> read_jwk(std::string_view text) noexcept;

    // --- what a key may do -------------------------------------------------

    enum class JosePurpose : uint8_t {
        sign,
        verify,
        encrypt,
        decrypt
    };

    // Whether the key's kind and size fit the algorithm (RFC 7518: an HMAC
    // key at least as long as the digest, RSA of 2048 bits or more, the
    // curve of ES256 P-256, of ES384 P-384, of ES512 P-521), the private half asked for
    // where the purpose needs it. The reason when not
    SGCL_API const char* jose_misfit(const JoseKey& key, algorithm a, JosePurpose p);

    // The algorithm a key signs or encrypts with when none is named: its
    // own alg, else its kind's
    SGCL_API optional<algorithm> jose_default(const JoseKey& key, bool sign) noexcept;

    // --- signatures ---------------------------------------------------------

    // The signature of the signing input; the key fits (jose_misfit)
    SGCL_API vector<byte> jose_sign(const JoseKey& key, algorithm a, span<const byte> input);

    // Whether sig is the signature of input under the key (which fits a)
    SGCL_API bool jose_verify(const JoseKey& key, algorithm a, span<const byte> input, span<const byte> sig) noexcept;
}
#include <sgcl/crypto/family.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/mixin/text.h>   // detail::array_text
#include <sgcl/core/vector.h>
#include <sgcl/time/datetime.h>

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <memory>
#include <string>
#include <string_view>
#include <type_traits>

// JOSE (RFC 7515-7519, 7638, 8037): JSON Web Signatures, JSON Web
// Encryption, JSON Web Keys and key sets, JSON Web Tokens — what OAuth 2.0,
// OpenID Connect, ACME and the APIs that sign their requests speak. Every
// algorithm is the module's own (HMAC, RSA, ECDSA, Ed25519, Ed448, X25519, X448, AES);
// the JSON is encoding::json. A key is verified with an algorithm the key
// allows, never with the one a token names: the key's alg, else its kind's
// family, and "none" does not exist. The private members of a JWK are read
// from the text straight into plain memory and written out only into a
// secret_bytes, never managed memory. README: docs/sgcl/crypto/jose.md
namespace sgcl::inline v1::crypto::jose {
    class jws;
    class jwe;
    class jwt;
}

namespace sgcl::inline v1::crypto::detail {
    // The state of a jwk: the key in plain memory (zeroed by the keys' own
    // destructors when the state is collected), its public members as one
    // JSON object, and what is read of them once
    struct JwkState;   // src/crypto/jose_state.h (the library's alone)

    // The public members of a key made in the program, with the options'
    SGCL_API tracked_ptr<JwkState> jwk_made(std::unique_ptr<JoseKey> key, const string& kid, optional<algorithm> alg, const string& use);

    SGCL_API tracked_ptr<JwkState> jwk_read(JwkRead&& r);

    // Why the key's own members forbid the purpose (use, key_ops, alg), or
    // nullptr
    SGCL_API const char* jose_forbidden(const JwkState& s, JosePurpose p, algorithm a) noexcept;

    // Why the key cannot do the purpose with the algorithm, or nullptr
    SGCL_API const char* jose_refusal(const JwkState& s, JosePurpose p, algorithm a);

    // The text readers over a view of bytes where they lie: the public
    // functions' bodies, and the fuzzers' way to parse straight from their
    // input buffer (ASan sees no read past a managed copy)
    struct JoseTextAccess {
        SGCL_API static expected<jose::jwk, error> jwk_of(std::string_view text) noexcept;
        SGCL_API static expected<jose::jwk_set, error> jwk_set_of(std::string_view text) noexcept;
        SGCL_API static expected<jose::jws, error> jws_of(std::string_view text, bool compact_only = false) noexcept;
        SGCL_API static expected<jose::jwe, error> jwe_of(std::string_view text) noexcept;
        SGCL_API static expected<jose::jwt, error> jwt_unverified(std::string_view token) noexcept;
        template<class K, class O>
        static expected<jose::jwt, error> jwt_verify(std::string_view token, const K& key, const O& o) noexcept;
    };

    struct JwkAccess {
        static const JwkState& state(const jose::jwk& k) noexcept;
        // jwk::from_pem of bytes where they lie (net::acme's account_key)
        SGCL_API static expected<jose::jwk, error> from_pem(span<const byte> pem) noexcept;
    };

    // A header given by the program: null is none, anything but an object a
    // broken contract
    SGCL_API void jose_header_check(const encoding::json& h, const char* who);

    SGCL_INLINE_HOT string jose_text(span<const byte> b) noexcept {
        return string(std::string_view(reinterpret_cast<const char*>(b.data()), b.size()));
    }

    SGCL_INLINE_HOT span<const byte> jose_bytes(const string& s) noexcept {
        return span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size());
    }

    // --- JWS ---------------------------------------------------------------

    struct JwsSignature {
        string protected_b64;
        encoding::json header;       // the protected and the unprotected members together
        vector<byte> signature;
    };

    struct JwsData;   // src/crypto/jose_state.h (the library's alone)

    // A header read: a JSON object whose alg is a string; crit names
    // extensions, none of which the module understands (RFC 7515 4.1.11);
    // b64 other than true is RFC 7797's unencoded payload, not done
    SGCL_API expected<void, error> jose_header_ok(const encoding::json& h, const char* what) noexcept;

    SGCL_API expected<encoding::json, error> jose_protected(std::string_view b64, const char* what) noexcept;

    // A JWS's text where it lies (the fuzzers' buffer, a string's view):
    // the JSON serialization or the compact one; with compact_only (a JWT,
    // RFC 7519 §7.2) the compact one alone, whatever the text begins with,
    // so that no unprotected header reaches a token's header
    SGCL_API expected<tracked_ptr<JwsData>, error> jws_parse(std::string_view v, bool compact_only = false) noexcept;

    // The payload when one signature verifies under the key: the first
    // reason it does not, else
    SGCL_API expected<vector<byte>, error> jws_verify(const JwsData& d, const JwkState& key) noexcept;

    // The protected header of a signer: alg, then the key's kid unless the
    // program's header names one, then the program's members (an alg of
    // theirs is replaced), then what the caller adds
    SGCL_API string jose_header_text(algorithm a, const JwkState& key, const encoding::json& extra, std::initializer_list<encoding::json::member> more);

    // The algorithm a signer uses: the options', else the key's, else the
    // kind's; std::invalid_argument when the key cannot sign with it
    SGCL_API algorithm jws_algorithm(const JwkState& key, const optional<algorithm>& asked, const char* who);

    struct JwsPart {
        string protected_b64;
        string signature_b64;
    };

    SGCL_API JwsPart jws_sign_part(const JwkState& key, const string& payload_b64, const optional<algorithm>& asked, const encoding::json& header,
                                 std::initializer_list<encoding::json::member> more, const char* who);

    // --- JWE ---------------------------------------------------------------

    struct JwtData;   // src/crypto/jose_state.h (the library's alone)

    struct JweData;   // src/crypto/jose_state.h (the library's alone)

}

namespace sgcl::inline v1::crypto::jose {
    // A JSON Web Key (RFC 7517): one key of any kind the module has, public
    // or private, and its JWK members. A handle of one word: copies share
    // the key, safe from many threads; a move is a copy. The key lives in
    // plain memory and is zeroed by its own destructor when the last
    // handle's state is collected
    class jwk {
    public:
        // kid, alg and use of a key made by the program
        struct options {
            string kid;                  // "kid"; empty: none
            optional<algorithm> alg;     // "alg": the one algorithm the key is for; nullopt: any of its kind
            string use;                  // "use": "sig" or "enc"; empty: none
        };

        // A key of the module of a kind JOSE has (RFC 7518 §6, RFC 8037 §2):
        // a private key moved in, or a public key copied, of P-256, P-384,
        // P-521, RSA, Ed25519, Ed448, X25519 or X448; a key of another kind
        // does not compile. The closed list is asked before the family: a
        // converting constructor's constraint is probed by std's traits with
        // any type, jwk itself among them while the class is not complete
        // (expected<jwk, error> below), where req::declares would derive a
        // class from it (DESIGN 744 point 1, 788)
        template<class K>
        requires sgcl::detail::OneOf<K, p256::private_key, p384::private_key, p521::private_key, rsa::private_key, ed25519::private_key,
                                     ed448::private_key, x25519::private_key, x448::private_key>
              && req::declares<K, family::private_key>
        explicit jwk(K key)
        : jwk(std::move(key), options()) {
        }

        template<class K>
        requires sgcl::detail::OneOf<K, p256::private_key, p384::private_key, p521::private_key, rsa::private_key, ed25519::private_key,
                                     ed448::private_key, x25519::private_key, x448::private_key>
              && req::declares<K, family::private_key>
        explicit jwk(K key, const options& o)
        : jwk(_of(std::move(key)), o) {
        }

        template<class K>
        requires sgcl::detail::OneOf<K, p256::public_key, p384::public_key, p521::public_key, rsa::public_key, ed25519::public_key,
                                     ed448::public_key, x25519::public_key, x448::public_key>
              && req::declares<K, family::public_key>
        explicit jwk(const K& key)
        : jwk(key, options()) {
        }

        template<class K>
        requires sgcl::detail::OneOf<K, p256::public_key, p384::public_key, p521::public_key, rsa::public_key, ed25519::public_key,
                                     ed448::public_key, x25519::public_key, x448::public_key>
              && req::declares<K, family::public_key>
        explicit jwk(const K& key, const options& o)
        : jwk(_of(key), o) {
        }

        jwk(const jwk&) noexcept = default;
        jwk& operator=(const jwk&) noexcept = default;

        // A symmetric key ("oct"), its bytes copied into plain memory; an
        // empty key is std::invalid_argument
        static jwk symmetric(span<const byte> key) {
            return symmetric(key, options());
        }

        SGCL_API static jwk symmetric(span<const byte> key, const options& o);

        // A new key fit for a, which becomes its alg unless o names one
        static jwk generate(algorithm a) {
            return generate(a, options());
        }

        SGCL_API static jwk generate(algorithm a, const options& o);

        // A JWK's text, public or private: the private members decoded
        // straight into plain memory, unknown members kept in parameters().
        // A private key's text read by read_secret is taken where it lies
        static expected<jwk, error> parse(string_view text) noexcept {
            return _parse(text);
        }

        static expected<jwk, error> parse(const secret_bytes& text) noexcept {
            return _parse(std::string_view(reinterpret_cast<const char*>(text.as_span().data()), text.size()));
        }

        // The key a literal of the program spells: parse's value, or
        // bad_expected_access<crypto::error> with parse's message (DESIGN 234)
        explicit jwk(string_view text)
        : jwk(parse(text).value()) {
        }

        // A char array is read up to its first NUL or its end, never past
        // (RULES 4, DESIGN 980): the better match for an array, which never
        // decays into the view's strlen
        template<size_t N>
        explicit jwk(const char (&text)[N])
        : jwk(sgcl::detail::array_text<char, std::char_traits<char>>(text)) {
        }

        jwk(std::nullptr_t) = delete;

        // A private key in PEM, as the keys' from_pem read it (PKCS #8 of
        // each kind, SEC 1, PKCS #1); one read by read_secret where it lies
        static expected<jwk, error> from_pem(string_view pem) noexcept {
            return _from_pem(span<const byte>(reinterpret_cast<const byte*>(pem.data()), pem.size()));
        }

        static expected<jwk, error> from_pem(const secret_bytes& pem) noexcept {
            return _from_pem(pem.as_span());
        }

        // The same, an encrypted key decrypted with the password (an
        // ENCRYPTED PRIVATE KEY, or OpenSSL's traditional DEK-Info form);
        // errc::authentication "the key does not decrypt (a wrong
        // password?)" for a wrong password and for every failure of a
        // decrypted block (no key of a kind the module has included)
        static expected<jwk, error> from_pem(string_view pem, span<const byte> password) noexcept {
            return _from_pem(span<const byte>(reinterpret_cast<const byte*>(pem.data()), pem.size()), password);
        }

        static expected<jwk, error> from_pem(const secret_bytes& pem, span<const byte> password) noexcept {
            return _from_pem(pem.as_span(), password);
        }

        SGCL_API key_type type() const noexcept;

        // A private key, or an oct key
        SGCL_API bool is_private() const noexcept;

        SGCL_API string kid() const noexcept;

        // The alg the key is for; nullopt when it has none, or one the
        // module does not have (parameters() holds it, and the key does
        // nothing)
        SGCL_API optional<algorithm> alg() const noexcept;

        SGCL_API string use() const noexcept;

        // "P-256", "P-384", "P-521", "Ed25519", "X25519", "Ed448", "X448"; "" for RSA and oct
        SGCL_API string crv() const noexcept;

        // Every public member, as read or made: kty, crv, x, y, n, e, kid,
        // use, alg, key_ops, x5c and any other
        SGCL_API encoding::json parameters() const noexcept;

        // The public half, with the same members; an oct key has none:
        // std::logic_error
        SGCL_API jwk public_key() const;

        // The public JWK, compact; an oct key has none: std::logic_error
        // rules-lint: ok no secret: parameters(), the public members alone (read_jwk keeps the private ones out of them, in
        // secret_bytes); the private members go out only through to_private_json and to_pem, secret_text (Jose.PublicFormsHoldNoPrivateMember)
        SGCL_API string to_json() const;

        // The JWK with its private members, compact: a secret_text (in
        // plain memory zeroed when it goes, read through as_string_view())
        SGCL_API secret_text to_private_json() const;

        // A private key's PKCS #8 in PEM ("PRIVATE KEY"), a secret_text; a
        // public key or an oct key: std::logic_error
        SGCL_API secret_text to_pem() const;

        // RFC 7638: the required members in order, hashed, base64url
        string thumbprint() const {
            return thumbprint(hash_id::sha256);
        }

        SGCL_API string thumbprint(hash_id h) const;

        // The same key: the same members of the key (the private ones
        // compared in constant time) and the same public members; a closed
        // key is the same as itself (a copy of its handle) alone
        SGCL_API friend bool operator==(const jwk& a, const jwk& b) noexcept;

        // The end of the key's work: its key zeroed and freed at once, or by
        // the last use running on another thread when it ends, for this
        // handle and every copy (a set holding it among them); a second
        // call does nothing (RULES 3.17). Then an operation with an
        // expected answers errc::closed, one without throws
        // std::logic_error; kid(), alg(), use() and parameters() answer as
        // before, type() from the kind kept in the state, crv() from the
        // public members, is_private() false
        SGCL_API void close() noexcept;

    private:
        friend struct detail::JwkAccess;
        friend struct detail::JoseTextAccess;
        friend class jwk_set;
        tracked_ptr<detail::JwkState> _s;

        SGCL_API static expected<jwk, error> _parse(std::string_view text) noexcept;

        SGCL_API static expected<jwk, error> _from_pem(span<const byte> pem) noexcept;

        SGCL_API static expected<jwk, error> _from_pem(span<const byte> pem, span<const byte> password) noexcept;

        SGCL_API static expected<jwk, error> _from_key_pem(const expected<detail::KeyPem, error>& block) noexcept;

        explicit jwk(tracked_ptr<detail::JwkState> s) noexcept
        : _s(std::move(s)) {
        }

        jwk(std::unique_ptr<detail::JoseKey> k, const options& o)
        : _s(detail::jwk_made(std::move(k), o.kid, o.alg, o.use)) {
        }

        template<class K>
        static std::unique_ptr<detail::JoseKey> _of(K&& key) {
            auto k = std::make_unique<detail::JoseKey>();
            k->k.emplace<std::remove_cvref_t<K>>(std::forward<K>(key));
            return k;
        }
    };

    // A JWK Set (RFC 7517 5): the keys of an issuer, an OpenID provider's
    // jwks_uri. A value: a copy holds the same keys
    class jwk_set {
    public:
        jwk_set() noexcept = default;

        SGCL_API jwk_set(std::initializer_list<jwk> keys);

        // {"keys":[…]}; a key of a kty or a curve the module does not have is
        // skipped, as RFC 7517 5 asks; a key that is malformed fails the set
        static expected<jwk_set, error> parse(string_view text) noexcept {
            return _parse(text);
        }

        static expected<jwk_set, error> parse(const secret_bytes& text) noexcept {
            return _parse(std::string_view(reinterpret_cast<const char*>(text.as_span().data()), text.size()));
        }

        // The set a literal of the program spells: parse's value, or
        // bad_expected_access<crypto::error> with parse's message
        SGCL_API explicit jwk_set(string_view text);

        // A char array is read up to its first NUL or its end, never past
        // (RULES 4, DESIGN 980): the better match for an array, which never
        // decays into the view's strlen
        template<size_t N>
        explicit jwk_set(const char (&text)[N])
        : jwk_set(sgcl::detail::array_text<char, std::char_traits<char>>(text)) {
        }

        jwk_set(std::nullptr_t) = delete;

        size_t size() const noexcept {
            return _keys.size();
        }

        bool empty() const noexcept {
            return _keys.empty();
        }

        // The key at i; i past the end is a broken contract (an assertion)
        const jwk& operator[](size_t i) const noexcept {
            return _keys[i];
        }

        // A copy of the keys at the call, in a buffer of their own that
        // dies with the last slice of it: the set may grow or go meanwhile
        // (DESIGN 1069)
        SGCL_API slice<const jwk> keys() const noexcept;

        // The first key of the kid
        SGCL_API optional<jwk> find(string_view kid) const noexcept;

        void push_back(const jwk& key) {
            _keys.push_back(key);
        }

        // {"keys":[…]} of the public keys; oct keys left out
        // rules-lint: ok no secret: the public members of each key but oct (jwk::to_json); the private members go out only
        // through to_private_json, a secret_text (Jose.PublicFormsHoldNoPrivateMember)
        SGCL_API string to_json() const;

        // {"keys":[…]} with the private members: a secret_text (in plain
        // memory zeroed when it goes)
        SGCL_API secret_text to_private_json() const;

        // close() of every key of the set: their keys zeroed (a copy of a
        // key taken out of the set shares its state and is closed too)
        SGCL_API void close() noexcept;

    private:
        friend struct detail::JoseTextAccess;
        vector<jwk> _keys;

        SGCL_API static expected<jwk_set, error> _parse(std::string_view v) noexcept;
    };

    // What a signer may set: the algorithm, and more members of the
    // protected header
    struct sign_options {
        optional<algorithm> alg;     // nullopt: the key's alg, else its kind's
        encoding::json header;       // an object of more members (typ, cty, kid, nonce, url…); alg is the library's
    };

    // A JSON Web Signature (RFC 7515), read: compact, flattened or general
    // JSON. A handle of one word; nothing in it is trusted until verify
    class jws {
    public:
        // The compact serialization of the payload signed by the key
        SGCL_API static string sign(span<const byte> payload, const jwk& key);

        SGCL_API static string sign(span<const byte> payload, const jwk& key, const sign_options& o);

        // The flattened JSON serialization (one key)
        SGCL_API static string sign_json(span<const byte> payload, const jwk& key);

        SGCL_API static string sign_json(span<const byte> payload, const jwk& key, const sign_options& o);

        // The general JSON serialization, a signature by every key of the
        // set (o.alg, when given, for every key); an empty set, or one of
        // more than 64 keys (what parse reads), is std::invalid_argument
        SGCL_API static string sign_json(span<const byte> payload, const jwk_set& keys);

        SGCL_API static string sign_json(span<const byte> payload, const jwk_set& keys, const sign_options& o);

        // Read, nothing verified: compact, flattened or general JSON. A
        // general serialization of more than 64 signatures is
        // errc::unsupported, before any signature is read
        SGCL_API static expected<jws, error> parse(string_view text) noexcept;

        // The signature a literal of the program spells: parse's value, or
        // bad_expected_access<crypto::error> with parse's message
        explicit jws(string_view text)
        : jws(parse(text).value()) {
        }

        // A char array is read up to its first NUL or its end, never past
        // (RULES 4, DESIGN 980): the better match for an array, which never
        // decays into the view's strlen
        template<size_t N>
        explicit jws(const char (&text)[N])
        : jws(sgcl::detail::array_text<char, std::char_traits<char>>(text)) {
        }

        jws(std::nullptr_t) = delete;

        // The payload of text when a signature of it verifies under the key
        [[nodiscard]] SGCL_API static expected<vector<byte>, error> verify(string_view text, const jwk& key) noexcept;

        [[nodiscard]] SGCL_API static expected<vector<byte>, error> verify(string_view text, const jwk_set& keys) noexcept;

        // The payload when a signature verifies under the key
        [[nodiscard]] SGCL_API expected<vector<byte>, error> verify(const jwk& key) const noexcept;

        // The payload when a signature verifies under a key of the set: the
        // keys of its kid when it names one (two of one kid refused), else
        // every key. A set that mixes oct keys with public keys is refused
        [[nodiscard]] SGCL_API expected<vector<byte>, error> verify(const jwk_set& keys) const noexcept;

        SGCL_API size_t signature_count() const noexcept;

        // The protected and the unprotected header of signature i together;
        // null past the last
        SGCL_API encoding::json header(size_t i = 0) const noexcept;

        // The header's alg and kid of signature i; nullopt and an empty
        // string where the member is absent or no string
        SGCL_API optional<algorithm> alg(size_t i = 0) const noexcept;
        SGCL_API string kid(size_t i = 0) const noexcept;

        // The payload as it stands, before any verification
        SGCL_API vector<byte> unverified_payload() const;

    private:
        friend struct detail::JoseTextAccess;
        tracked_ptr<detail::JwsData> _d;

        explicit jws(tracked_ptr<detail::JwsData> d) noexcept
        : _d(std::move(d)) {
        }
    };

    // What an encrypter may set
    struct encrypt_options {
        optional<algorithm> alg;                  // nullopt: the key's alg, else its kind's
        encryption enc = encryption::a256gcm;
        encoding::json header;                    // an object of more members (typ, cty…)
    };

    // A JSON Web Encryption (RFC 7516), compact serialization
    class jwe {
    public:
        static string encrypt(span<const byte> plaintext, const jwk& key) {
            return encrypt(plaintext, key, encrypt_options());
        }

        SGCL_API static string encrypt(span<const byte> plaintext, const jwk& key, const encrypt_options& o);

        // The plaintext of a compact JWE, decrypted under the key
        SGCL_API static expected<vector<byte>, error> decrypt(string_view compact, const jwk& key) noexcept;

        // Under the key of its kid, or every key that can when it names none
        SGCL_API static expected<vector<byte>, error> decrypt(string_view compact, const jwk_set& keys) noexcept;

        SGCL_API static expected<jwe, error> parse(string_view compact) noexcept;

        // The encryption a literal of the program spells: parse's value, or
        // bad_expected_access<crypto::error> with parse's message
        explicit jwe(string_view compact)
        : jwe(parse(compact).value()) {
        }

        // A char array is read up to its first NUL or its end, never past
        // (RULES 4, DESIGN 980): the better match for an array, which never
        // decays into the view's strlen
        template<size_t N>
        explicit jwe(const char (&text)[N])
        : jwe(sgcl::detail::array_text<char, std::char_traits<char>>(text)) {
        }

        jwe(std::nullptr_t) = delete;

        SGCL_API expected<vector<byte>, error> decrypt(const jwk& key) const noexcept;

        // The protected header
        SGCL_API encoding::json header() const noexcept;

        SGCL_API optional<algorithm> alg() const noexcept;

        SGCL_API optional<encryption> enc() const noexcept;

        SGCL_API string kid() const noexcept;

    private:
        friend struct detail::JoseTextAccess;
        tracked_ptr<detail::JweData> _d;

        explicit jwe(tracked_ptr<detail::JweData> d) noexcept
        : _d(std::move(d)) {
        }
    };

    // A JSON Web Token (RFC 7519): a compact JWS whose payload is a JSON
    // object of claims. A handle of one word
    class jwt {
    public:
        // How the claims of a JWT are checked
        struct verify_options {
            string issuer;                  // iss must be this; empty: not checked
            string audience;                // aud must hold this; empty: a token with an aud is refused (RFC 7519 4.1.3)
            duration leeway = minute;       // the clocks' skew allowed for exp, nbf and iat
            optional<time::datetime> at;    // the instant checked against; nullopt: time::now()
            bool require_expiration = true; // a token without exp is refused
        };

        // The claims signed by the key, compact; typ "JWT" unless the
        // header names one. Claims that are not an object:
        // std::invalid_argument
        SGCL_API static string sign(const encoding::json& claims, const jwk& key);

        SGCL_API static string sign(const encoding::json& claims, const jwk& key, const sign_options& o);

        // The token verified under the key and its claims checked
        [[nodiscard]] SGCL_API static expected<jwt, error> verify(string_view token, const jwk& key) noexcept;

        [[nodiscard]] SGCL_API static expected<jwt, error> verify(string_view token, const jwk& key, const verify_options& o) noexcept;

    private:
        friend struct detail::JoseTextAccess;

        template<class K>
        static expected<jwt, error> _verify(std::string_view token, const K& key, const verify_options& o) noexcept {
            auto j = _compact(token);
            if (!j) {
                return unexpected(j.error());
            }
            auto payload = j->verify(key);
            if (!payload) {
                return unexpected(payload.error());
            }
            return _checked(*j, *payload, o);
        }

        SGCL_API static expected<jwt, error> _parse_unverified(std::string_view token) noexcept;

    public:
        [[nodiscard]] SGCL_API static expected<jwt, error> verify(string_view token, const jwk_set& keys) noexcept;

        [[nodiscard]] SGCL_API static expected<jwt, error> verify(string_view token, const jwk_set& keys, const verify_options& o) noexcept;

        // Read without verifying the signature or a claim: to look at the
        // issuer before the key is chosen. Nothing in it is to be trusted
        static expected<jwt, error> parse_unverified(string_view token) noexcept {
            return _parse_unverified(token);
        }

        SGCL_API encoding::json claims() const noexcept;

        SGCL_API encoding::json header() const noexcept;

        SGCL_API string issuer() const noexcept;

        SGCL_API string subject() const noexcept;

        SGCL_API string id() const noexcept;

        // aud: one string or a list of them
        SGCL_API vector<string> audience() const;

        optional<time::datetime> expires_at() const noexcept {
            return _time("exp");
        }

        optional<time::datetime> not_before() const noexcept {
            return _time("nbf");
        }

        optional<time::datetime> issued_at() const noexcept {
            return _time("iat");
        }

    private:
        tracked_ptr<detail::JwtData> _d;

        SGCL_API jwt(const encoding::json& header, const encoding::json& claims);

        // The token as a compact JWS, the only form of a JWT: text of
        // another form (JSON, white space before it) is errc::malformed
        SGCL_API static expected<jws, error> _compact(std::string_view v) noexcept;

        SGCL_API static expected<encoding::json, error> _claims(const vector<byte>& payload) noexcept;

        // A NumericDate (RFC 7519 2): seconds, a fraction allowed
        SGCL_API static optional<double> _numeric(const encoding::json& v) noexcept;

        SGCL_API optional<time::datetime> _time(const char* name) const noexcept;

        SGCL_API static expected<jwt, error> _checked(const jws& j, const vector<byte>& payload, const verify_options& o) noexcept;
    };
}

namespace sgcl::inline v1::crypto::detail {

    template<class K, class O>
    inline expected<jose::jwt, error> JoseTextAccess::jwt_verify(std::string_view token, const K& key, const O& o) noexcept {
        return jose::jwt::_verify(token, key, o);
    }

    // the state for an operation whose gate answers the dying test itself
    // (RULES 3.8: a use from a destructor the sweep runs, on a key dying in
    // the same sweep, answers closed; DESIGN 1035)
    SGCL_INLINE_HOT const JwkState& JwkAccess::state(const jose::jwk& k) noexcept {
        return *sgcl::detail::nonnull(k._s);
    }
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::crypto::jose::jwk) == 8);
    static_assert(alignof(sgcl::crypto::jose::jwk) == 8);
    static_assert(sizeof(sgcl::crypto::jose::jwk_set) == 24);
    static_assert(alignof(sgcl::crypto::jose::jwk_set) == 8);
    static_assert(sizeof(sgcl::crypto::jose::sign_options) == 32);
    static_assert(alignof(sgcl::crypto::jose::sign_options) == 8);
    static_assert(sizeof(sgcl::crypto::jose::jws) == 8);
    static_assert(alignof(sgcl::crypto::jose::jws) == 8);
    static_assert(sizeof(sgcl::crypto::jose::encrypt_options) == 32);
    static_assert(alignof(sgcl::crypto::jose::encrypt_options) == 8);
    static_assert(sizeof(sgcl::crypto::jose::jwe) == 8);
    static_assert(alignof(sgcl::crypto::jose::jwe) == 8);
    static_assert(sizeof(sgcl::crypto::jose::jwt) == 8);
    static_assert(alignof(sgcl::crypto::jose::jwt) == 8);
}
#endif
// ABI layout end
