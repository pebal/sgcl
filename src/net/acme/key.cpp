//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/acme/key.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/crypto/detail/key_pem.h>
#include <sgcl/crypto/ed25519.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/hmac.h>
#include <sgcl/crypto/jose.h>
#include <sgcl/crypto/p256.h>
#include <sgcl/crypto/p384.h>
#include <sgcl/crypto/rsa.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/sha256.h>
#include <sgcl/encoding/base64.h>
#include <sgcl/encoding/json.h>
#include <sgcl/io/error.h>
#include <src/net/tls_state.h>   // IWYU pragma: keep (tls::detail::IdentityKey, whose members the unit reads; the tool does not attribute the use)

#include <sgcl/net/acme/key.h>
#include <src/encoding/detail/kind_values.h>
#include <src/net/acme/key_state.h>
#include <memory>
#include <stdexcept>

#include <cstddef>
#include <string_view>

namespace sgcl::inline v1::net::acme {
    namespace detail {
        string jwk_of(const crypto::jose::jwk& k) {
            auto p = k.parameters();
            auto m = [&](const char* name) {
                return encoding::detail::string_or(p[name]);
            };
            if (k.type() == crypto::jose::key_type::rsa) {
                return string::concat("{\"e\":\"", m("e"), "\",\"kty\":\"RSA\",\"n\":\"", m("n"), "\"}");
            }
            if (k.type() == crypto::jose::key_type::okp) {
                return string::concat("{\"crv\":\"", m("crv"), "\",\"kty\":\"OKP\",\"x\":\"", m("x"), "\"}");
            }
            return string::concat("{\"crv\":\"", m("crv"), "\",\"kty\":\"EC\",\"x\":\"", m("x"), "\",\"y\":\"", m("y"), "\"}");
        }

        string jws(const KeyState& k, const encoding::json& header, const string& payload) {
            return crypto::jose::jws::sign_json(payload.as_span(), k.key, {.header = header});
        }

        expected<string, io::error> request_jws(const KeyState& k, const encoding::json& header, const string& payload, const char* op) noexcept {
            // the jwk's own gate orders the signature against close(): a
            // closed key's signature is its std::logic_error (crypto's
            // contract for an operation without an error channel), and a
            // closed key is no longer private (jwk::close())
            // An RSA signature that does not verify under the key's public
            // key (a fault in the computation, crypto's check in
            // sgcl/crypto/rsa.h) is crypto's std::runtime_error: no
            // signature leaves, the request fails with an error of its own
            // (as ssh's try_sign does), the message naming the fault and
            // nothing of the key
            try {
                return jws(k, header, payload);
            } catch (const std::logic_error& e) {
                if (!k.key.is_private()) {
                    return unexpected(io::error(io::errc::closed, op, string("the account key is closed")));
                }
                return unexpected(io::error(crypto::errc::invalid_key, op, string(std::string_view(e.what()))));
            } catch (const std::runtime_error&) {
                return unexpected(io::error(crypto::errc::invalid_key, op,
                                            string("the signature did not verify with the public key (a fault in the computation): nothing sent")));
            }
        }

        encoding::json header(const KeyState& k, const string& kid, const string& nonce, const string& url) {
            using encoding::json;
            if (kid.empty()) {
                return json::object({{"jwk", k.jwk_value}, {"nonce", nonce}, {"url", url}});
            }
            return json::object({{"kid", kid}, {"nonce", nonce}, {"url", url}});
        }

        string eab(const KeyState& k, const string& key_id, span<const byte> mac_key, const string& url) {
            using encoding::json;
            string h = b64(json::object({{"alg", "HS256"}, {"kid", key_id}, {"url", url}}).to_string().as_string_view());
            string p = b64(k.jwk.as_string_view());
            string input = string::concat(h, ".", p);
            auto tag = crypto::hmac<crypto::sha256>::of(bytes_of(input.as_string_view()), mac_key);
            return string::concat("{\"protected\":\"", h, "\",\"payload\":\"", p, "\",\"signature\":\"", b64(bytes_of(tag)), "\"}");
        }

        tracked_ptr<KeyState> make_key_state(const crypto::jose::jwk& key) {
            auto s = make_tracked<KeyState>(key);
            s->jwk = jwk_of(key);
            s->jwk_value = *encoding::json::parse(s->jwk);
            s->thumbprint = key.thumbprint();
            s->alg = alg_of(key);
            return s;
        }

        optional<crypto::jose::jwk> jwk_of_identity(const IdentityKey& k) {
            if (k.p256) {
                return crypto::jose::jwk(k.p256->clone());
            }
            if (k.p384) {
                return crypto::jose::jwk(k.p384->clone());
            }
            if (k.ed25519) {
                return crypto::jose::jwk(k.ed25519->clone());
            }
            if (k.rsa) {
                return crypto::jose::jwk(k.rsa->clone());
            }
            return nullopt;   // P-521, Ed448 (the identity's other kinds), a token's key: no slot
        }

        size_t rsa_bits(const crypto::jose::jwk& k) noexcept {
            auto n = encoding::base64::raw_url.decode(encoding::detail::string_or(k.parameters()["n"]));
            if (!n || n->empty()) {
                return 0;
            }
            size_t bits = n->size() * 8;
            for (unsigned b = unsigned((*n)[0]); b < 0x80 && bits > 0; b <<= 1) {
                --bits;
            }
            return bits;
        }
    }

    namespace {
        // A well-formed key the account does not take, for its kind or its
        // size: crypto::errc::unsupported, as acme's revoke and crypto answer
        // such keys; malformed stays for what does not read as a key
        io::error refused_key(const char* what) noexcept {
            return io::error(crypto::errc::unsupported, "acme key", string(what));
        }
    }

    expected<account_key, io::error> account_key::from_pem(span<const byte> pem) noexcept {
        auto block = crypto::detail::read_key_pem(pem);
        if (!block) {
            return unexpected(io::error(block.error().code(), "acme key", block.error().message()));
        }
        auto k = crypto::detail::JwkAccess::from_pem(pem);
        if (!k) {
            return unexpected(detail::key_error("no private key of a kind ACME signs with (P-256, P-384, Ed25519, RSA)"));
        }
        // the kinds from_key takes, and no other (P-521, Ed448, X25519,
        // X448 refused before alg_of could name them): the key read is
        // closed at once (RULES 3.17)
        const string curve = k->crv();
        const std::string_view crv = curve.as_string_view();
        const auto type = k->type();
        const bool kind = type == crypto::jose::key_type::rsa || (type == crypto::jose::key_type::ec && (crv == "P-256" || crv == "P-384"))
                          || (type == crypto::jose::key_type::okp && crv == "Ed25519");
        if (!kind) {
            k->close();
            return unexpected(refused_key("no private key of a kind ACME signs with (P-256, P-384, Ed25519, RSA)"));
        }
        if (type == crypto::jose::key_type::rsa && detail::rsa_bits(*k) < 2048) {
            k->close();
            return unexpected(refused_key("an RSA key under 2048 bits"));
        }
        return account_key(detail::make_key_state(*k));
    }

    expected<account_key, io::error> account_key::_from_key(const crypto::jose::jwk& key) {
        if (key.type() == crypto::jose::key_type::rsa && detail::rsa_bits(key) < 2048) {
            // the program's key cloned for the handle, refused: the clone
            // closed now, not left to the sweep (RULES 3.17); a copy of the
            // jwk's handle closes the state it shares
            crypto::jose::jwk clone = key;
            clone.close();
            return unexpected(refused_key("an RSA key under 2048 bits"));
        }
        return account_key(detail::make_key_state(key));
    }

    auto account_key::to_pem() const -> crypto::secret_text {
        return _s->key.to_pem();
    }

    void account_key::close() noexcept {
        _s->key.close();   // the jwk's close(): its key zeroed for every copy of this handle, which shares the state
    }

    auto account_key::algorithm() const noexcept -> key_algorithm {
        const std::string_view a = _s->alg;
        return a == "ES256" ? key_algorithm::es256 : a == "ES384" ? key_algorithm::es384 : a == "EdDSA" ? key_algorithm::eddsa : key_algorithm::rs256;
    }

    auto account_key::jwk() const noexcept -> const string& {
        return _s->jwk;
    }

    auto account_key::thumbprint() const noexcept -> const string& {
        return _s->thumbprint;
    }

    auto account_key::key_authorization(string_view token) const -> string {
        return string::concat(token, ".", _s->thumbprint);
    }

    bool operator==(const account_key& a, const account_key& b) noexcept {
        return a._s == b._s || a._s->jwk == b._s->jwk;
    }

    auto account_key::_generate(key_algorithm a) -> crypto::jose::jwk {
        switch (a) {
            case key_algorithm::es256: return crypto::jose::jwk(crypto::p256::private_key::generate());
            case key_algorithm::es384: return crypto::jose::jwk(crypto::p384::private_key::generate());
            case key_algorithm::eddsa: return crypto::jose::jwk(crypto::ed25519::private_key::generate());
            case key_algorithm::rs256: return crypto::jose::jwk(crypto::rsa::private_key::generate(2048));
        }
        throw std::invalid_argument("sgcl::net::acme::account_key: an algorithm of no value of its enumeration");
    }
}
