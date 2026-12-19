//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Encrypted private keys on any bytes. The input is read under the password
// "pw" (the seeds are OpenSSL's keys sealed under it, one of every
// encryption it writes, DER and PEM, the traditional DEK-Info form among
// them), the derivations capped at 4096 iterations and scrypt at 256 KiB so
// that a mutated count does not stall the run: as an EncryptedPrivateKeyInfo
// (pkcs8::decrypt: what decrypts is one DER SEQUENCE) and as PEM text
// (p256::private_key::from_pem with the password: a key read seals and reads
// back to itself). Nothing crashes or reads out of bounds. Then the input as
// a password: a fixed PrivateKeyInfo sealed under it reads back under it to
// the same bytes, and not under another one. And the input (up to 64 KiB)
// as the plaintext, sealed under "pw" (DESIGN 844): read under "pw" its
// padding reads; a plaintext that is one DER
// SEQUENCE reads to itself, one that is one SEQUENCE in BER to the definite
// form encoding::asn1 writes of it, and only what is neither but one
// SEQUENCE by its header reads as it is; every other is refused as a
// plaintext that is not a key (errc::authentication without a MAC, named).
//
//   tests/fuzz/run.sh tests/crypto/fuzz/pkcs8_fuzz.cpp 300
#include <tests/fuzz/input.h>
#include <tests/common/text_bytes.h>
#include <sgcl/crypto/p256.h>
#include <sgcl/crypto/pkcs8.h>
#include <sgcl/encoding/asn1.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {
    using namespace sgcl;
    namespace pkcs8 = sgcl::crypto::pkcs8;

    void check(bool ok, const char* what) {
        if (!ok) {
            std::fprintf(stderr, "pkcs8_fuzz: %s\n", what);
            std::abort();
        }
    }

    // A DER SEQUENCE whose length is exactly the rest
    bool one_sequence(const crypto::secret_bytes& b) {
        const auto* p = reinterpret_cast<const uint8_t*>(b.as_span().data());
        if (b.size() < 2 || p[0] != 0x30) {
            return false;
        }
        if (p[1] < 0x80) {
            return size_t(p[1]) + 2 == b.size();
        }
        const size_t k = p[1] & 0x7F;
        size_t len = 0;
        for (size_t i = 0; i < k && 2 + i < b.size(); ++i) {
            len = len << 8 | p[2 + i];
        }
        return len + 2 + k == b.size();
    }

    bool same(const crypto::secret_bytes& a, span<const byte> b) {
        return a.size() == b.size() && (b.empty() || std::memcmp(a.as_span().data(), b.data(), b.size()) == 0);
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    const span<const byte> input(reinterpret_cast<const byte*>(data), size);
    // the forms that keep (they parse through asn1::parse) read a slice of a
    // buffer of exactly the input's size (DESIGN 826, 832)
    const sgcl_fuzz::exact exact(data, size);
    const slice<const byte> owned = exact.bytes();
    const pkcs8::options limits{.iterations = 1, .max_iterations = 4096, .max_memory = 256 * 1024};
    if (auto pki = pkcs8::decrypt(owned, crypto::secret_text("pw").as_span(), limits)) {
        check(one_sequence(*pki), "a decrypted PrivateKeyInfo that is not one SEQUENCE");
    }
    if (auto key = crypto::p256::private_key::from_pem(input, crypto::secret_text("pw").as_span(), limits)) {
        auto sealed = key->to_pem(crypto::secret_text("pw").as_span(), limits);
        auto back = crypto::p256::private_key::from_pem(sealed.as_span(), crypto::secret_text("pw").as_span(), limits);
        check(bool(back), "a key sealed does not read back");
        check(back->to_pkcs8_der() == key->to_pkcs8_der(), "a key reads back to another");
    }
    if (size <= 65536) {
        using encoding::asn1;
        const auto pw = crypto::secret_text("pw");
        const vector<byte> sealed = pkcs8::encrypt(input, pw.as_span(), limits);
        auto back = pkcs8::decrypt(sealed, pw.as_span(), limits);
        auto ber = asn1::parse(owned, asn1::ber);
        const bool ber_sequence = ber && ber->is(asn1::type::sequence);
        // no MAC stands before the decryption: every failure after it is a
        // padding's one answer (RULES 14.32), in pkcs8 and in a key's reader
        auto key = crypto::p256::private_key::from_pkcs8_der(sealed, pw.as_span(), limits);
        if (!key) {
            check(key.error().code() == crypto::errc::authentication &&
                      key.error().message().as_string_view() == "sgcl::crypto::p256: the key does not decrypt (a wrong password?)",
                  "a plaintext the key's reader refuses answered otherwise than a padding");
        }
        if (!back) {
            check(back.error().code() == crypto::errc::authentication &&
                      back.error().message().as_string_view() == "sgcl::crypto::pkcs8: the key does not decrypt (a wrong password?)",
                  "a plaintext under its own password refused otherwise than a padding");
            // asn1's BER parse, with no header shortcut, finds no SEQUENCE in
            // what the shortcut refused
            check(!ber_sequence, "a SEQUENCE in BER refused");
        } else {
            check(one_sequence(*back), "a plaintext read to what is not one SEQUENCE");
            if (asn1::parse(owned, asn1::der)) {
                check(same(*back, input), "a DER SEQUENCE read to other bytes");
            } else if (ber_sequence && ber->bytes().data() != owned.data()) {
                // BER asn1::parse writes the definite form of
                check(same(*back, ber->bytes()), "a BER SEQUENCE read to other bytes than its definite form");
            } else if (ber_sequence) {
                // BER asn1::parse reads where it lies (lengths in more bytes
                // than they need, a content DER does not take): the definite
                // form is written all the same, in DER's headers, no longer
                const vector<byte> copy(back->as_span().data(), back->as_span().data() + back->size());
                auto again = asn1::parse(slice<const byte>(copy), asn1::ber);
                check(again && again->is(asn1::type::sequence) && again->bytes().data() == copy.data(), "a BER SEQUENCE read to what is not its own definite form");
                check(back->size() <= size, "a definite form longer than BER that needed no joining");
            } else {
                check(same(*back, input), "a SEQUENCE by its header read to other bytes");
            }
        }
    }
    if (size <= 64) {
        static const unsigned char fixed[] = {0x30, 0x05, 0x02, 0x01, 0x00, 0x05, 0x00};
        const span<const byte> pki(reinterpret_cast<const byte*>(fixed), sizeof fixed);
        auto der = pkcs8::encrypt(pki, input, limits);
        auto back = pkcs8::decrypt(der, input, limits);
        check(bool(back), "a key sealed under a password does not read under it");
        check(back->size() == sizeof fixed && std::memcmp(back->as_span().data(), fixed, sizeof fixed) == 0, "a key reads to other bytes");
        // HMAC pads a key shorter than its block with zeros: a password and
        // the same with zero bytes after it are one key to PBKDF2 (OpenSSL's too)
        const char other[] = "another password";
        size_t n = size;
        while (n > 0 && data[n - 1] == 0) {
            --n;
        }
        if (n != sizeof other - 1 || std::memcmp(data, other, n) != 0) {
            auto wrong = pkcs8::decrypt(der, crypto::secret_text("another password").as_span(), limits);
            check(!wrong || (wrong->size() == sizeof fixed && std::memcmp(wrong->as_span().data(), fixed, sizeof fixed) == 0) == false,
                  "a key reads under another password");
        }
    }
    return 0;
}
