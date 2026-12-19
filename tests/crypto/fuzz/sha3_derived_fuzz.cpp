//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// cSHAKE, KMAC, TurboSHAKE and KangarooTwelve on any bytes. The first bytes
// choose the piece sizes of the updates, the lengths of the key, of the
// customization and of the output, and a repeat count that makes the data
// long (KT's chunks of 8192 bytes, two leaves at once); the rest is the data.
// What must hold:
//
// - KMAC128 and KMAC256 fed in pieces give OpenSSL's tag, verify takes it
//   and refuses it with a bit flipped;
// - cSHAKE fed in pieces and read in pieces gives its one-shot output, and
//   with no customization SHAKE's;
// - KT128 and KT256 fed in pieces give the tree written out here on the
//   one-shot TurboSHAKE (RFC 9861 §3: the chunks, 0x03 and seven zeros, the
//   chaining values, length_encode and 0xFF 0xFF), whatever the pieces.
//
//   SGCL_FUZZ_LIBS="-I/opt/homebrew/opt/openssl@3/include /opt/homebrew/opt/openssl@3/lib/libcrypto.dylib" \
//       sh tests/fuzz/run.sh tests/crypto/fuzz/sha3_derived_fuzz.cpp 300
#include <sgcl/crypto/crypto.h>

#include <openssl/core_names.h>
#include <openssl/evp.h>
#include <openssl/params.h>

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace {
    using namespace sgcl;
    using bytes = std::vector<std::byte>;

    void check(bool ok, const char* what) {
        if (!ok) {
            std::fprintf(stderr, "sha3_derived_fuzz: %s\n", what);
            std::abort();
        }
    }

    const unsigned char* u(const bytes& b) {
        static const unsigned char none = 0;
        return b.empty() ? &none : reinterpret_cast<const unsigned char*>(b.data());
    }

    bytes as_bytes(const crypto::secret_bytes& s) {
        auto v = s.as_span();
        return bytes(v.data(), v.data() + v.size());
    }

    template<class X>
    void feed(X& x, const bytes& data, size_t piece) {
        for (size_t at = 0; at < data.size(); at += piece) {
            x.update(span<const byte>(data.data() + at, std::min(piece, data.size() - at)));
        }
    }

    template<class K>
    void kmac(const char* name, const bytes& key, const bytes& custom, const bytes& data, size_t n, size_t piece) {
        if (key.size() < 4) {
            return;   // OpenSSL takes keys of 4 bytes and more
        }
        EVP_MAC* mac = EVP_MAC_fetch(nullptr, name, nullptr);
        EVP_MAC_CTX* ctx = EVP_MAC_CTX_new(mac);
        size_t size = n;
        OSSL_PARAM params[] = {
            OSSL_PARAM_construct_size_t(OSSL_MAC_PARAM_SIZE, &size),
            OSSL_PARAM_construct_octet_string(OSSL_MAC_PARAM_CUSTOM, const_cast<unsigned char*>(u(custom)), custom.size()),
            OSSL_PARAM_construct_end(),
        };
        EVP_MAC_init(ctx, u(key), key.size(), params);
        EVP_MAC_update(ctx, u(data), data.size());
        std::vector<unsigned char> want(n);
        size_t got = 0;
        EVP_MAC_final(ctx, want.data(), &got, n);
        EVP_MAC_CTX_free(ctx);
        EVP_MAC_free(mac);
        K m(key, n, custom);
        feed(m, data, piece);
        auto tag = m.value();
        check(tag.size() == n && std::memcmp(tag.data(), want.data(), n) == 0, "kmac differs from OpenSSL");
        check(m.verify(tag), "kmac verify");
        tag[piece % n] ^= std::byte(1);
        check(!m.verify(tag), "kmac verify of a wrong tag");
    }

    template<class C, class S>
    void cshake(const bytes& custom, const bytes& data, size_t n, size_t piece) {
        C x(custom);
        feed(x, data, piece);
        bytes a(n);
        const size_t first = piece % (n + 1);
        x.read_to(span<byte>(a.data(), first));
        x.read_to(span<byte>(a.data() + first, n - first));
        check(a == as_bytes(C::of(data, n, custom)), "cshake in pieces");
        if (custom.empty()) {
            check(a == as_bytes(S::of(data, n)), "cshake without a customization is not shake");
        }
    }

    bytes length_encode(uint64_t x) {
        bytes out;
        while (x != 0) {
            out.insert(out.begin(), std::byte(x & 0xff));
            x >>= 8;
        }
        out.push_back(std::byte(out.size()));
        return out;
    }

    // RFC 9861 §3.2 written out on the one-shot TurboSHAKE
    template<class T>
    bytes tree(const bytes& m, const bytes& c, size_t n, size_t cv) {
        bytes s = m;
        s.insert(s.end(), c.begin(), c.end());
        bytes e = length_encode(c.size());
        s.insert(s.end(), e.begin(), e.end());
        if (s.size() <= 8192) {
            return as_bytes(T::of(s, n, 0x07));
        }
        bytes node(s.begin(), s.begin() + 8192);
        node.push_back(std::byte(0x03));
        node.insert(node.end(), 7, std::byte(0));
        size_t chunks = 0;
        for (size_t at = 8192; at < s.size(); at += 8192, ++chunks) {
            bytes chunk(s.begin() + at, s.begin() + std::min(at + 8192, s.size()));
            bytes v = as_bytes(T::of(chunk, cv, 0x0b));
            node.insert(node.end(), v.begin(), v.end());
        }
        e = length_encode(chunks);
        node.insert(node.end(), e.begin(), e.end());
        node.push_back(std::byte(0xff));
        node.push_back(std::byte(0xff));
        return as_bytes(T::of(node, n, 0x06));
    }

    template<class K, class T>
    void kt(const bytes& custom, const bytes& data, size_t n, size_t piece, size_t cv) {
        K x(custom);
        feed(x, data, piece);
        check(as_bytes(x.read(n)) == tree<T>(data, custom, n, cv), "kt differs from its tree");
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* p, size_t size) {
    if (size < 8) {
        return 0;
    }
    const size_t piece = 1 + (size_t(p[0]) << 8 | p[1]) % 20000;
    const size_t key_size = p[2] % 80;
    const size_t custom_size = p[3] % 40;
    const size_t n = 1 + p[4] % 200;
    const size_t repeat = 1 + p[5] % 12;
    const unsigned which = p[6] % 4;
    const std::byte* q = reinterpret_cast<const std::byte*>(p) + 8;
    size_t left = size - 8;
    const size_t k = std::min(key_size, left);
    bytes key(q, q + k);
    q += k;
    left -= k;
    const size_t c = std::min(custom_size, left);
    bytes custom(q, q + c);
    q += c;
    left -= c;
    bytes data;
    for (size_t i = 0; i < (which >= 2 ? repeat * 4000 / std::max<size_t>(left, 1) + 1 : 1); ++i) {
        data.insert(data.end(), q, q + left);
    }
    switch (which) {
        case 0:
            kmac<crypto::kmac128>("KMAC128", key, custom, data, n, piece);
            kmac<crypto::kmac256>("KMAC256", key, custom, data, n, piece);
            break;
        case 1:
            cshake<crypto::cshake128, crypto::shake128>(custom, data, n, piece);
            cshake<crypto::cshake256, crypto::shake256>(custom, data, n, piece);
            break;
        case 2:
            kt<crypto::kt128, crypto::turboshake128>(custom, data, n, piece, 32);
            break;
        default:
            kt<crypto::kt256, crypto::turboshake256>(custom, data, n, piece, 64);
            break;
    }
    return 0;
}
