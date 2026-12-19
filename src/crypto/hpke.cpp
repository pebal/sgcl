//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/crypto/hpke.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/chacha20_poly1305.h>
#include <sgcl/crypto/detail/keys.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/gcm.h>
#include <sgcl/crypto/hpke.h>
#include <sgcl/crypto/p256.h>
#include <sgcl/crypto/p384.h>
#include <sgcl/crypto/p521.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/crypto/x25519.h>
#include <sgcl/crypto/x448.h>

#include <cstdint>
#include <cstring>
#include <string_view>
#include <utility>
#include <variant>

namespace sgcl::inline v1::crypto::detail {
    HpkeKemInfo hpke_kem_info(HpkeKemId k) {
        switch (k) {
            case HpkeKemId::dhkem_x25519: return {32, 32, 32, HpkeKdfId::hkdf_sha256};
            case HpkeKemId::dhkem_p256: return {32, 65, 32, HpkeKdfId::hkdf_sha256};
            case HpkeKemId::dhkem_p384: return {48, 97, 48, HpkeKdfId::hkdf_sha384};
            case HpkeKemId::dhkem_p521: return {64, 133, 66, HpkeKdfId::hkdf_sha512};
            case HpkeKemId::dhkem_x448: return {64, 56, 56, HpkeKdfId::hkdf_sha512};
        }
        throw invalid_argument("sgcl::crypto::hpke: a KEM of no value of its enumeration");
    }

    size_t hpke_nh(HpkeKdfId k) {
        switch (k) {
            case HpkeKdfId::hkdf_sha256: return 32;
            case HpkeKdfId::hkdf_sha384: return 48;
            case HpkeKdfId::hkdf_sha512: return 64;
        }
        throw invalid_argument("sgcl::crypto::hpke: a KDF of no value of its enumeration");
    }

    size_t hpke_nk(HpkeAeadId a) {
        switch (a) {
            case HpkeAeadId::aes128_gcm: return 16;
            case HpkeAeadId::aes256_gcm: return 32;
            case HpkeAeadId::chacha20_poly1305: return 32;
            case HpkeAeadId::export_only: return 0;
        }
        throw invalid_argument("sgcl::crypto::hpke: an AEAD of no value of its enumeration");
    }

    auto HpkeSuiteId::of(HpkeKemId k, const hpke::suite& u) noexcept -> HpkeSuiteId {
        HpkeSuiteId s{{'H', 'P', 'K', 'E', uint8_t(uint16_t(k) >> 8), uint8_t(k), uint8_t(uint16_t(u.kdf) >> 8), uint8_t(u.kdf),
                       uint8_t(uint16_t(u.aead) >> 8), uint8_t(u.aead)},
                      10};
        return s;
    }
}

namespace sgcl::inline v1::crypto::hpke {
    expected<public_key, error> public_key::from_bytes(hpke::kem k, span<const byte> bytes) noexcept {
        auto bad = [] {
            return unexpected(error(errc::invalid_key, string("sgcl::crypto::hpke: not a public key of the KEM")));
        };
        switch (k) {
            case kem::dhkem_x25519: {
                if (bytes.size() != 32) {
                    return bad();
                }
                auto p = x25519::public_key::from_bytes(bytes);
                if (!p) {
                    return bad();
                }
                return public_key(k, *p);
            }
            case kem::dhkem_x448: {
                auto p = x448::public_key::from_bytes(bytes);
                if (!p) {
                    return bad();
                }
                return public_key(k, *p);
            }
            case kem::dhkem_p256: {
                if (bytes.size() != 65) {
                    return bad();
                }
                auto p = p256::public_key::from_bytes(bytes);
                if (!p) {
                    return bad();
                }
                return public_key(k, *p);
            }
            case kem::dhkem_p384: {
                if (bytes.size() != 97) {
                    return bad();
                }
                auto p = p384::public_key::from_bytes(bytes);
                if (!p) {
                    return bad();
                }
                return public_key(k, *p);
            }
            case kem::dhkem_p521: {
                if (bytes.size() != 133) {
                    return bad();
                }
                auto p = p521::public_key::from_bytes(bytes);
                if (!p) {
                    return bad();
                }
                return public_key(k, *p);
            }
        }
        return bad();
    }

    auto public_key::bytes() const -> vector<byte> {
        return std::visit([](const auto& p) {
            auto b = p.bytes();
            return vector<byte>(b.data(), b.data() + b.size());
        }, _key);
    }

    private_key private_key::generate(hpke::kem k) {
        switch (k) {
            case kem::dhkem_x25519: return private_key(k, x25519::private_key::generate());
            case kem::dhkem_p256: return private_key(k, p256::ecdh_key::generate());
            case kem::dhkem_p384: return private_key(k, p384::ecdh_key::generate());
            case kem::dhkem_p521: return private_key(k, p521::ecdh_key::generate());
            case kem::dhkem_x448: return private_key(k, x448::private_key::generate());
        }
        throw invalid_argument("sgcl::crypto::hpke: a KEM of no value of its enumeration");
    }

    private_key private_key::derive(hpke::kem k, span<const byte> ikm) {
        const auto info = detail::hpke_kem_info(k);
        const auto sid = detail::HpkeSuiteId::of_kem(k);
        detail::HpkeSecret<64> prk;
        detail::hpke_extract(info.kdf, prk.b, slice<const byte>(), sid.bytes(), "dkp_prk", ikm);
        detail::HpkeSecret<66> sk;
        if (k == kem::dhkem_x25519) {
            detail::hpke_expand(info.kdf, sk.b, 32, prk.b, sid.bytes(), "sk", slice<const byte>());
            return private_key(k, *x25519::private_key::from_bytes(sk.bytes(32)));
        }
        if (k == kem::dhkem_x448) {
            detail::hpke_expand(info.kdf, sk.b, 56, prk.b, sid.bytes(), "sk", slice<const byte>());
            return private_key(k, *x448::private_key::from_bytes(sk.bytes(56)));
        }
        for (unsigned counter = 0; counter < 256; ++counter) {
            const unsigned char c = static_cast<unsigned char>(counter);
            detail::hpke_expand(info.kdf, sk.b, info.sk, prk.b, sid.bytes(), "candidate", span<const byte>(reinterpret_cast<const byte*>(&c), 1));
            // the bitmask of P-256 and P-384 is 0xff, every bit kept;
            // P-521's 0x01, the first byte's top seven bits cleared
            if (k == kem::dhkem_p256) {
                if (auto key = p256::ecdh_key::from_bytes(sk.bytes(32))) {
                    return private_key(k, std::move(*key));
                }
            } else if (k == kem::dhkem_p384) {
                if (auto key = p384::ecdh_key::from_bytes(sk.bytes(48))) {
                    return private_key(k, std::move(*key));
                }
            } else {
                sk.b[0] &= 0x01;
                if (auto key = p521::ecdh_key::from_bytes(sk.bytes(66))) {
                    return private_key(k, std::move(*key));
                }
            }
        }
        throw invalid_argument("sgcl::crypto::hpke::private_key::derive: no candidate in 256 (DeriveKeyPairError)");
    }

    expected<private_key, error> private_key::from_bytes(hpke::kem k, span<const byte> bytes) noexcept {
        auto bad = [] {
            return unexpected(error(errc::invalid_key, string("sgcl::crypto::hpke: not a private key of the KEM")));
        };
        switch (k) {
            case kem::dhkem_x25519: {
                auto s = x25519::private_key::from_bytes(bytes);
                if (!s) {
                    return bad();
                }
                return private_key(k, std::move(*s));
            }
            case kem::dhkem_x448: {
                auto s = x448::private_key::from_bytes(bytes);
                if (!s) {
                    return bad();
                }
                return private_key(k, std::move(*s));
            }
            case kem::dhkem_p256: {
                auto s = p256::ecdh_key::from_bytes(bytes);
                if (!s) {
                    return bad();
                }
                return private_key(k, std::move(*s));
            }
            case kem::dhkem_p384: {
                auto s = p384::ecdh_key::from_bytes(bytes);
                if (!s) {
                    return bad();
                }
                return private_key(k, std::move(*s));
            }
            case kem::dhkem_p521: {
                auto s = p521::ecdh_key::from_bytes(bytes);
                if (!s) {
                    return bad();
                }
                return private_key(k, std::move(*s));
            }
        }
        return bad();
    }

    auto private_key::bytes() const -> secret_bytes {
        return std::visit([&](const auto& s) {
            auto b = s.bytes();
            secret_bytes out(b.size);
            auto* o = reinterpret_cast<unsigned char*>(out.as_span().data());
            sgcl::detail::copy_bytes(o, b.bytes().data(), b.size);
            if (_kem == kem::dhkem_x25519) {
                o[0] &= 248;
                o[31] &= 127;
                o[31] |= 64;
            } else if (_kem == kem::dhkem_x448) {
                o[0] &= 252;
                o[55] |= 128;
            }
            return out;
        }, _key);
    }
}

namespace sgcl::inline v1::crypto::detail {
    void HpkeContext::nonce(unsigned char* out) const noexcept {
        std::memcpy(out, base_nonce, 12);
        for (int i = 0; i < 8; ++i) {
            out[11 - i] ^= static_cast<unsigned char>(seq >> (8 * i));
        }
    }

    HpkeContext hpke_schedule(HpkeKemId k, const hpke::suite& s, uint8_t mode, span<const byte> shared, span<const byte> info,
                                     span<const byte> psk, span<const byte> psk_id) {
        const auto sid = HpkeSuiteId::of(k, s);
        const size_t nh = hpke_nh(s.kdf);
        const size_t nk = hpke_nk(s.aead);
        unsigned char ksc[1 + 64 + 64];
        ksc[0] = mode;
        hpke_extract(s.kdf, ksc + 1, slice<const byte>(), sid.bytes(), "psk_id_hash", psk_id);
        hpke_extract(s.kdf, ksc + 1 + nh, slice<const byte>(), sid.bytes(), "info_hash", info);
        const span<const byte> context(reinterpret_cast<const byte*>(ksc), 1 + 2 * nh);
        HpkeSecret<64> secret;
        hpke_extract(s.kdf, secret.b, shared, sid.bytes(), "secret", psk);
        HpkeContext c;
        c.kem = k;
        c.suite = s;
        c.nh = nh;
        if (nk) {
            HpkeSecret<32> key;
            hpke_expand(s.kdf, key.b, nk, secret.b, sid.bytes(), "key", context);
            if (s.aead == hpke::aead::chacha20_poly1305) {
                c.aead.emplace<chacha20_poly1305>(key.bytes(nk));
            } else {
                c.aead.emplace<aes_gcm>(key.bytes(nk));
            }
        }
        hpke_expand(s.kdf, c.base_nonce, 12, secret.b, sid.bytes(), "base_nonce", context);
        hpke_expand(s.kdf, c.exporter, nh, secret.b, sid.bytes(), "exp", context);
        return c;
    }

    auto HpkeAccess::dh(const hpke::private_key& sk, const hpke::public_key& pk, unsigned char* out) noexcept -> expected<size_t, error> {
        auto put = [&](auto&& r) -> expected<size_t, error> {
            if (!r) {
                return unexpected(error(errc::invalid_key, string("sgcl::crypto::hpke: the shared secret is zero (a point of small order)")));
            }
            sgcl::detail::copy_bytes(out, r->bytes().data(), r->size);
            return size_t(r->size);
        };
        switch (sk._key.index()) {
            case 0: return put(std::get<0>(sk._key).shared_secret(std::get<0>(pk._key)));
            case 1: return put(std::get<1>(sk._key).shared_secret(std::get<1>(pk._key)));
            case 2: return put(std::get<2>(sk._key).shared_secret(std::get<2>(pk._key)));
            case 3: return put(std::get<3>(sk._key).shared_secret(std::get<3>(pk._key)));
            default: return put(std::get<4>(sk._key).shared_secret(std::get<4>(pk._key)));
        }
    }

    secret_bytes hpke_kem_secret(HpkeKemId k, span<const byte> dh, span<const byte> kem_context) {
        const auto info = hpke_kem_info(k);
        const auto sid = HpkeSuiteId::of_kem(k);
        HpkeSecret<64> prk;
        hpke_extract(info.kdf, prk.b, slice<const byte>(), sid.bytes(), "eae_prk", dh);
        secret_bytes out(info.secret);
        hpke_expand(info.kdf, reinterpret_cast<unsigned char*>(out.as_span().data()), info.secret, prk.b, sid.bytes(), "shared_secret", kem_context);
        return out;
    }

    expected<pair<secret_bytes, vector<byte>>, error> hpke_encap(const hpke::public_key& to, const hpke::private_key& eph, const hpke::private_key* sender) {
        HpkeSecret<132> dh;   // two DH outputs of the longest curve, P-521's
        auto n = HpkeAccess::dh(eph, to, dh.b);
        if (!n) {
            return unexpected(n.error());
        }
        size_t len = *n;
        if (sender) {
            auto m = HpkeAccess::dh(*sender, to, dh.b + len);
            if (!m) {
                return unexpected(m.error());
            }
            len += *m;
        }
        vector<byte> enc = eph.public_key().bytes();
        vector<byte> ctx = enc;
        for (auto b : to.bytes()) {
            // rules-lint: ok no secret: ctx is the KEM context, public keys alone (enc, pkR, pkS); the DH outputs stay in dh (HpkeSecret,
            // zeroed) and the shared secret comes back from hpke_kem_secret as a secret_bytes
            ctx.push_back(b);
        }
        if (sender) {
            for (auto b : sender->public_key().bytes()) {
                ctx.push_back(b);
            }
        }
        auto shared = hpke_kem_secret(to.kem(), dh.bytes(len), ctx.as_slice());
        return pair<secret_bytes, vector<byte>>(std::move(shared), std::move(enc));
    }

    expected<secret_bytes, error> hpke_decap(span<const byte> enc, const hpke::private_key& key, const hpke::public_key* sender) noexcept {
        auto pe = hpke::public_key::from_bytes(key.kem(), enc);
        if (!pe) {
            return unexpected(error(errc::invalid_key, string("sgcl::crypto::hpke: enc is not a public key of the KEM")));
        }
        HpkeSecret<132> dh;   // two DH outputs of the longest curve, P-521's
        auto n = HpkeAccess::dh(key, *pe, dh.b);
        if (!n) {
            return unexpected(n.error());
        }
        size_t len = *n;
        if (sender) {
            auto m = HpkeAccess::dh(key, *sender, dh.b + len);
            if (!m) {
                return unexpected(m.error());
            }
            len += *m;
        }
        vector<byte> ctx(enc.data(), enc.data() + enc.size());
        for (auto b : key.public_key().bytes()) {
            // rules-lint: ok no secret: ctx is the KEM context, public keys alone (enc, pkR, pkS); the DH outputs stay in dh (HpkeSecret,
            // zeroed) and the shared secret comes back from hpke_kem_secret as a secret_bytes
            ctx.push_back(b);
        }
        if (sender) {
            for (auto b : sender->bytes()) {
                ctx.push_back(b);
            }
        }
        return hpke_kem_secret(key.kem(), dh.bytes(len), ctx.as_slice());
    }

    secret_bytes hpke_export(const HpkeContext& c, span<const byte> context, size_t length) {
        if (c.nh == 0) {
            detail::moved_from("sgcl::crypto::hpke context");
        }
        if (length > 255 * c.nh) {
            throw invalid_argument("sgcl::crypto::hpke: an export longer than 255 Nh bytes");
        }
        secret_bytes out(length);
        hpke_expand(c.suite.kdf, reinterpret_cast<unsigned char*>(out.as_span().data()), length, c.exporter, HpkeSuiteId::of(c.kem, c.suite).bytes(), "sec", context);
        return out;
    }
}

namespace sgcl::inline v1::crypto::hpke {
    auto sender::seal(span<const byte> plaintext) -> vector<byte> {
        return seal(plaintext, slice<const byte>());
    }

    auto sender::seal(span<const byte> plaintext, span<const byte> aad) -> vector<byte> {
        if (_c.nh == 0) {
            detail::moved_from("sgcl::crypto::hpke::sender");
        }
        if (_c.aead.index() == 0) {
            throw logic_error("sgcl::crypto::hpke::sender::seal: an export_only suite seals nothing");
        }
        if (_c.seq == UINT64_MAX) {
            throw length_error("sgcl::crypto::hpke::sender::seal: the context's messages are spent (MessageLimitReachedError)");
        }
        unsigned char nonce[12];
        _c.nonce(nonce);
        const span<const byte> n(reinterpret_cast<const byte*>(nonce), 12);
        vector<byte> out = _c.aead.index() == 1 ? std::get<1>(_c.aead).seal(n, plaintext, aad) : std::get<2>(_c.aead).seal(n, plaintext, aad);
        ++_c.seq;
        return out;
    }

    expected<sender, error> sender::_setup(const public_key& to, const hpke::suite& s, span<const byte> info, const options& o,
                                                  const private_key* sender_key, const private_key& eph) {
        if (sender_key && sender_key->kem() != to.kem()) {
            throw invalid_argument("sgcl::crypto::hpke::sender: the sender's key is of another KEM");
        }
        if ((o.psk.size() == 0) != (o.psk_id.size() == 0)) {
            throw invalid_argument("sgcl::crypto::hpke::sender: a PSK without its id, or an id without a PSK");
        }
        if (o.psk.size() != 0 && o.psk.size() < 32) {
            throw invalid_argument("sgcl::crypto::hpke::sender: a PSK shorter than 32 bytes (RFC 9180 §5.1.2)");
        }
        (void)detail::hpke_nh(s.kdf);
        (void)detail::hpke_nk(s.aead);
        auto e = detail::hpke_encap(to, eph, sender_key);
        if (!e) {
            return unexpected(e.error());
        }
        sender out;
        out._c = detail::hpke_schedule(to.kem(), s, detail::hpke_mode(o, sender_key != nullptr), e->first, info, o.psk, o.psk_id);
        out._enc_size = e->second.size();
        sgcl::detail::copy_bytes(out._enc, e->second.data(), out._enc_size);
        return out;
    }

    auto recipient::open(span<const byte> ciphertext) -> expected<vector<byte>, error> {
        return open(ciphertext, slice<const byte>());
    }

    auto recipient::open(span<const byte> ciphertext, span<const byte> aad) -> expected<vector<byte>, error> {
        if (_c.nh == 0) {
            detail::moved_from("sgcl::crypto::hpke::recipient");
        }
        if (_c.aead.index() == 0) {
            throw logic_error("sgcl::crypto::hpke::recipient::open: an export_only suite opens nothing");
        }
        if (_c.seq == UINT64_MAX) {
            return unexpected(error(errc::authentication, string("sgcl::crypto::hpke: the context's messages are spent")));
        }
        unsigned char nonce[12];
        _c.nonce(nonce);
        const span<const byte> n(reinterpret_cast<const byte*>(nonce), 12);
        auto r = _c.aead.index() == 1 ? std::get<1>(_c.aead).open(n, ciphertext, aad) : std::get<2>(_c.aead).open(n, ciphertext, aad);
        if (r) {
            ++_c.seq;
        }
        return r;
    }

    expected<recipient, error> recipient::_setup(span<const byte> enc, const private_key& key, const hpke::suite& s, span<const byte> info,
                                             const options& o, const public_key* sender_public) noexcept {
        if (sender_public && sender_public->kem() != key.kem()) {
            return unexpected(error(errc::invalid_key, string("sgcl::crypto::hpke::recipient: the sender's key is of another KEM than the recipient's")));
        }
        if ((o.psk.size() == 0) != (o.psk_id.size() == 0)) {
            return unexpected(error(errc::malformed, string("sgcl::crypto::hpke::recipient: a PSK without its id, or an id without a PSK")));
        }
        if (o.psk.size() != 0 && o.psk.size() < 32) {
            return unexpected(error(errc::malformed, string("sgcl::crypto::hpke::recipient: a PSK shorter than 32 bytes (RFC 9180 §5.1.2)")));
        }
        if (!_known(s)) {
            return unexpected(error(errc::unsupported, string("sgcl::crypto::hpke::recipient: a KDF or an AEAD of no value of its enumeration")));
        }
        auto shared = detail::hpke_decap(enc, key, sender_public);
        if (!shared) {
            return unexpected(shared.error());
        }
        recipient out;
        out._c = detail::hpke_schedule(key.kem(), s, detail::hpke_mode(o, sender_public != nullptr), *shared, info, o.psk, o.psk_id);
        return out;
    }

    expected<vector<byte>, error> seal(const public_key& to, span<const byte> plaintext, const suite& s, span<const byte> info,
                                              span<const byte> aad) {
        auto c = sender::setup(to, s, info);
        if (!c) {
            return unexpected(c.error());
        }
        const auto enc = c->enc();
        vector<byte> out(enc.data(), enc.data() + enc.size());
        for (auto b : c->seal(plaintext, aad)) {
            out.push_back(b);
        }
        return out;
    }

    expected<vector<byte>, error> open(const private_key& key, span<const byte> sealed, const suite& s, span<const byte> info,
                                                            span<const byte> aad) {
        const size_t n = detail::hpke_kem_info(key.kem()).enc;
        if (sealed.size() < n) {
            return unexpected(error(errc::malformed, string("sgcl::crypto::hpke::open: shorter than enc")));
        }
        auto c = recipient::setup(sealed.first(n), key, s, info);
        if (!c) {
            return unexpected(c.error());
        }
        return c->open(sealed.subspan(n), aad);
    }
}

namespace sgcl::inline v1::crypto::detail {
    auto HpkeSuiteId::of_kem(HpkeKemId k) noexcept -> HpkeSuiteId {
        HpkeSuiteId s{{'K', 'E', 'M', uint8_t(uint16_t(k) >> 8), uint8_t(k)}, 5};
        return s;
    }

    void hpke_extract(HpkeKdfId k, unsigned char* prk, span<const byte> salt, span<const byte> suite_id, std::string_view label,
                             span<const byte> ikm) {
        hpke_visit_kdf(k, [&](auto f) { decltype(f)::extract(prk, salt, suite_id, label, ikm); });
    }

    void hpke_expand(HpkeKdfId k, unsigned char* out, size_t n, const unsigned char* prk, span<const byte> suite_id, std::string_view label,
                            span<const byte> info) {
        hpke_visit_kdf(k, [&](auto f) { decltype(f)::expand(out, n, prk, suite_id, label, info); });
    }

    HpkeContext::~HpkeContext() {
        _wipe();
    }

    void HpkeContext::_wipe() noexcept {
        secure_zero(base_nonce, 12);
        secure_zero(exporter, 64);
        nh = 0;
    }
}

namespace sgcl::inline v1::crypto::hpke {
    bool recipient::_known(const hpke::suite& s) noexcept {
        const auto f = uint16_t(s.kdf);
        const auto a = uint16_t(s.aead);
        return f >= 1 && f <= 3 && ((a >= 1 && a <= 3) || a == 0xffff);
    }
}

namespace sgcl::inline v1::crypto::detail {
    auto HpkeDerandomized::setup(const hpke::public_key& to, const hpke::suite& s, span<const byte> info, const hpke::options& o,
                                               const hpke::private_key* sender_key, const hpke::private_key& eph) -> expected<hpke::sender, error> {
        return hpke::sender::_setup(to, s, info, o, sender_key, eph);
    }
}

namespace sgcl::inline v1::crypto::detail {
    HpkeContext& HpkeContext::operator=(HpkeContext&& o) noexcept {
        if (this != &o) {
            kem = o.kem;
            suite = o.suite;
            aead = std::move(o.aead);
            nh = o.nh;
            seq = o.seq;
            std::memcpy(base_nonce, o.base_nonce, 12);
            std::memcpy(exporter, o.exporter, 64);
            o._wipe();
        }
        return *this;
    }
}

namespace sgcl::inline v1::crypto::detail {
    HpkeContext::HpkeContext(HpkeContext&& o) noexcept
    : kem(o.kem), suite(o.suite), aead(std::move(o.aead)), nh(o.nh), seq(o.seq) {
        std::memcpy(base_nonce, o.base_nonce, 12);
        std::memcpy(exporter, o.exporter, 64);
        o._wipe();
    }
}

namespace sgcl::inline v1::crypto::hpke {
    expected<sender, error> sender::setup(const public_key& to, const hpke::suite& s, span<const byte> info, const options& o, const private_key& sender_key) {
        return _setup(to, s, info, o, &sender_key, private_key::generate(to.kem()));
    }
}

namespace sgcl::inline v1::crypto::hpke {
    expected<recipient, error> recipient::setup(span<const byte> enc, const private_key& key, const hpke::suite& s, span<const byte> info, const options& o) noexcept {
        return _setup(enc, key, s, info, o, nullptr);
    }
}

namespace sgcl::inline v1::crypto::hpke {
    expected<recipient, error> recipient::setup(span<const byte> enc, const private_key& key, const hpke::suite& s, span<const byte> info, const public_key& sender_public) noexcept {
        return _setup(enc, key, s, info, options(), &sender_public);
    }
}

namespace sgcl::inline v1::crypto::hpke {
    expected<recipient, error> recipient::setup(span<const byte> enc, const private_key& key, const hpke::suite& s, span<const byte> info, const options& o, const public_key& sender_public) noexcept {
        return _setup(enc, key, s, info, o, &sender_public);
    }
}
