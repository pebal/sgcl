//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/crypto/rsa.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/constant_time.h>
#include <sgcl/crypto/detail/bytes.h>
#include <sgcl/crypto/detail/der.h>
#include <sgcl/crypto/detail/rsa_math.h>
#include <sgcl/crypto/detail/rsa_padding.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/hash_id.h>
#include <sgcl/crypto/rsa.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

namespace sgcl::inline v1::crypto::detail {
    auto Rsa::read_algorithm(DerReader& in) noexcept -> expected<void, error> {
        DerReader alg;
        size_t at = in.offset();
        if (!in.read(der::sequence, alg)) {
            return unexpected<error>(der_error(errc::malformed, at, "DER: an AlgorithmIdentifier is a SEQUENCE"));
        }
        if (alg.read_exact(der::object_identifier, oid_rsassa_pss, sizeof oid_rsassa_pss)) {
            return unexpected<error>(der_error(errc::unsupported, at, "an RSASSA-PSS key (only rsaEncryption keys are read)"));
        }
        if (!alg.read_exact(der::object_identifier, oid_rsa_encryption, sizeof oid_rsa_encryption)) {
            return unexpected<error>(der_error(errc::unsupported, alg.offset(), "not an RSA key"));
        }
        static constexpr unsigned char nothing[1] = {};
        if (!alg.read_exact(der::null, nothing, 0) || !alg.empty()) {
            return unexpected<error>(der_error(errc::malformed, alg.offset(), "DER: an RSA key's parameters are NULL"));
        }
        return {};
    }

    bool Rsa::d_above_half(const uint64_t* d, size_t words, size_t bits) noexcept {
        const size_t half = bits / 2;
        uint64_t above = 0, at = 0, below = 0;
        for (size_t i = 0; i < words; ++i) {
            const size_t lo = 64 * i;   // the word's bits are lo..lo + 63
            const uint64_t w = d[i];
            if (lo > half) {
                above |= w;
            } else if (lo + 64 <= half) {
                below |= w;
            } else {
                const unsigned s = unsigned(half - lo);   // the bit at half in this word
                above |= s == 63 ? 0 : w >> (s + 1);
                at |= w >> s & 1;
                below |= s == 0 ? 0 : w << (64 - s);
            }
        }
        return (above != 0) | ((at != 0) & (below != 0));
    }

    expected<RsaPublicKey, error> RsaPublicKey::from_pkix_der(span<const byte> der) noexcept {
        DerReader in(detail::bytes(der.data()), der.size());
        DerReader seq;
        if (!in.read(der::sequence, seq) || !in.empty()) {
            return unexpected<error>(Rsa::der_error(errc::malformed, in.offset(), "DER: a SubjectPublicKeyInfo is one SEQUENCE"));
        }
        if (auto a = Rsa::read_algorithm(seq); !a) {
            return unexpected<error>(a.error());
        }
        DerReader bits;
        size_t at = seq.offset();
        if (!seq.read(der::bit_string, bits) || !seq.empty() || bits.size() < 1 || bits.data()[0] != 0) {
            return unexpected<error>(Rsa::der_error(errc::malformed, at, "DER: the key is a BIT STRING of whole bytes"));
        }
        DerReader body(bits.data() + 1, bits.size() - 1, bits.offset() + 1);
        auto k = _read_pkcs1(body);
        if (k && !body.empty()) {
            return unexpected<error>(Rsa::der_error(errc::malformed, body.offset(), "DER: data after the RSAPublicKey"));
        }
        return k;
    }

    auto RsaPublicKey::to_pkix_der() const -> vector<byte> {
        _check();
        auto w = std::make_unique<DerWriter<Rsa::der_capacity>>();
        _write_pkcs1(*w);
        w->put(0x00);
        w->wrap(der::bit_string, 0);
        Rsa::put_algorithm(*w);
        w->wrap(der::sequence, 0);
        return Rsa::take(*w);
    }

    bool RsaPublicKey::verify_digest(hash_id id, span<const byte> digest, span<const byte> signature) const {
        _check();
        if (digest.size() != digest_size(id)) {
            return false;
        }
        size_t k = _size();
        std::vector<unsigned char> em(k);
        if (!_open(signature, em.data())) {
            return false;
        }
        std::vector<unsigned char> want(k);
        if (!rsa_pad::pkcs1_encode(id, detail::bytes(digest.data()), digest.size(), want.data(), k)) {
            return false;
        }
        return equal_bytes(em.data(), want.data(), k);
    }

    expected<RsaPublicKey, error> RsaPublicKey::_make(const unsigned char* n, size_t len, uint64_t e, size_t offset) noexcept {
        while (len != 0 && *n == 0) {
            ++n;
            --len;
        }
        if (len > Rsa::max_bits / 8) {
            return unexpected<error>(Rsa::der_error(errc::unsupported, offset, "a modulus of more than 16384 bits"));
        }
        size_t kn = bn::words_for_bytes(len);
        RsaPublicKey k;
        k._n.assign(kn, 0);
        if (kn != 0) {
            bn::from_be(k._n.data(), kn, n, len);
        }
        k._bits = bn::bit_length(k._n.data(), kn);
        if (k._bits < Rsa::min_bits) {
            return unexpected<error>(Rsa::der_error(errc::unsupported, offset, "a modulus of fewer than 1024 bits"));
        }
        if (k._bits > Rsa::max_bits) {
            return unexpected<error>(Rsa::der_error(errc::unsupported, offset, "a modulus of more than 16384 bits"));
        }
        if ((k._n[0] & 1) == 0) {
            return unexpected<error>(Rsa::der_error(errc::invalid_key, offset, "the modulus is even"));
        }
        if (e < 3 || (e & 1) == 0) {
            return unexpected<error>(Rsa::der_error(errc::invalid_key, offset, "the public exponent is not an odd number of at least 3"));
        }
        if (e > Rsa::max_exponent) {
            return unexpected<error>(Rsa::der_error(errc::unsupported, offset, "a public exponent above 2^31 - 1"));
        }
        k._e = e;
        k._m0inv = bn::mont_m0inv(k._n[0]);
        k._rr.assign(kn, 0);
        std::vector<Word> scratch(bn::mul_scratch(kn) + kn);
        bn::mont_constants(k._rr.data(), nullptr, k._n.data(), kn, k._m0inv, scratch.data());
        return k;
    }

    expected<RsaPublicKey, error> RsaPublicKey::_read_pkcs1(DerReader& in) noexcept {
            DerReader seq;
            size_t at = in.offset();
            if (!in.read(der::sequence, seq)) {
                return unexpected<error>(Rsa::der_error(errc::malformed, at, "DER: an RSAPublicKey is a SEQUENCE"));
            }
            const unsigned char* n;
            size_t nlen;
            const unsigned char* e;
            size_t elen;
            size_t nat = seq.offset();
            if (!seq.read_unsigned_bytes(n, nlen)) {
                return unexpected<error>(Rsa::der_error(errc::malformed, nat, "DER: the modulus is a non-negative INTEGER"));
            }
            size_t eat = seq.offset();
            if (!seq.read_unsigned_bytes(e, elen)) {
                return unexpected<error>(Rsa::der_error(errc::malformed, eat, "DER: the public exponent is a non-negative INTEGER"));
            }
            if (!seq.empty()) {
                return unexpected<error>(Rsa::der_error(errc::malformed, seq.offset(), "DER: data after an RSAPublicKey's fields"));
            }
            if (elen > 8) {
                return unexpected<error>(Rsa::der_error(errc::unsupported, eat, "a public exponent above 2^31 - 1"));
            }
            uint64_t ev = 0;
            for (size_t i = 0; i < elen; ++i) {
                ev = ev << 8 | e[i];
            }
            return _make(n, nlen, ev, nat);
        }

    void RsaPublicKey::_power(Word* out, const Word* s) const noexcept {
        size_t kn = _n.size();
        bn::Modulus mod = _mod();
        bn::SecretWords<> m(kn), scratch(bn::mul_scratch(kn) + 2 * kn);
        bn::to_mont(m.data(), s, mod, scratch.data());
        bn::mont_pow_public(m.data(), m.data(), _e, mod, scratch.data());
        bn::from_mont(out, m.data(), mod, scratch.data());
    }

    bool RsaPublicKey::_open(span<const byte> signature, unsigned char* em) const noexcept {
        size_t k = _size();
        size_t kn = _n.size();
        if (signature.size() != k) {
            return false;
        }
        std::vector<Word> s(kn), m(kn);
        bn::from_be(s.data(), kn, detail::bytes(signature.data()), k);
        if (bn::less_mask(s.data(), _n.data(), kn) == 0) {
            return false;
        }
        _power(m.data(), s.data());
        bn::to_be(em, k, m.data(), kn);
        return true;
    }

    bool RsaPublicKey::_verify_pss(hash_id id, span<const byte> digest, span<const byte> signature, const size_t* salt_length) const {
        _check();
        if (digest.size() != digest_size(id)) {
            return false;
        }
        size_t k = _size();
        std::vector<unsigned char> em(k);
        if (!_open(signature, em.data())) {
            return false;
        }
        size_t em_bits = _bits - 1;
        size_t em_len = (em_bits + 7) / 8;
        // em_len is k or k - 1; in the second case the top byte is 0
        if (em_len < k && em[0] != 0) {
            return false;
        }
        const unsigned char* d = detail::bytes(digest.data());
        unsigned char* e = em.data() + (k - em_len);
        return salt_length ? rsa_pad::pss_verify(id, d, digest.size(), e, em_bits, *salt_length) : rsa_pad::pss_verify(id, d, digest.size(), e, em_bits);
    }

    auto RsaPublicKey::_encrypt(hash_id id, hash_id mgf, span<const byte> message, span<const byte> label, const unsigned char* seed) const -> vector<byte> {
        _check();
        size_t k = _size();
        size_t h = digest_size(id);
        (void)digest_size(mgf);   // an unknown id is std::invalid_argument before anything else
        if (k < 2 * h + 2 || message.size() > k - 2 * h - 2) {
            throw invalid_argument("sgcl::crypto::rsa: a message too long for OAEP under this key and hash");
        }
        size_t kn = _n.size();
        bn::SecretWords<> buf(bn::words_for_bytes(k) + kn);
        unsigned char* em = reinterpret_cast<unsigned char*>(buf.data());
        Word* m = buf.data() + bn::words_for_bytes(k);
        rsa_pad::oaep_encode(id, mgf, detail::bytes(message.data()), message.size(), detail::bytes(label.data()), label.size(), seed, em, k);
        bn::from_be(m, kn, em, k);   // below n: its top byte is 0
        std::vector<Word> c(kn);
        _power(c.data(), m);
        vector<byte> out(k);
        bn::to_be(detail::bytes(out.data()), k, c.data(), kn);
        return out;
    }
}

namespace sgcl::inline v1::crypto::detail {
    RsaPublicKey& RsaPublicKey::operator=(RsaPublicKey&& other) noexcept {
        if (this != &other) {
            _n = std::move(other._n);
            _rr = std::move(other._rr);
            _m0inv = other._m0inv;
            _e = other._e;
            _bits = other._bits;
        }
        return *this;
    }
}

namespace sgcl::inline v1::crypto::detail {
    expected<RsaPublicKey, error> RsaPublicKey::from_modulus(span<const byte> n, uint64_t e) noexcept {
        return _make(detail::bytes(n.data()), n.size(), e, 0);
    }

    auto RsaPublicKey::encrypt_oaep(hash_id id, span<const byte> message) const -> vector<byte> {
        return _encrypt(id, id, message, slice<const byte>());
    }

    auto RsaPublicKey::encrypt_oaep(hash_id id, span<const byte> message, span<const byte> label) const -> vector<byte> {
        return _encrypt(id, id, message, label);
    }

    auto RsaPublicKey::encrypt_oaep(hash_id id, hash_id mgf1, span<const byte> message, span<const byte> label) const -> vector<byte> {
        return _encrypt(id, mgf1, message, label);
    }
}
