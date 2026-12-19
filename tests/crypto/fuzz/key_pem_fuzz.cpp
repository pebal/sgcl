//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The private keys' PEM on any bytes: detail::read_key_pem (the blocks, the
// labels, the text passed over, the refusals) and from_pem of every type of
// key, the input taken as PEM text.
//
//   - a block read has a private key's label and no more DER than the text
//     could hold; written back by write_key_pem, it reads to the same label
//     and the same bytes;
//   - a key's from_pem takes the text only when read_key_pem does, and a
//     "PRIVATE KEY" block goes as its DER goes through from_pkcs8_der;
//   - a key taken writes itself as PEM (to_pem) that reads to the same key
//     and writes the same PEM again;
//   - the whole input as DER under a label, written and read, comes back
//     byte for byte;
//   - the constant-time base64 and base32 of a secret (ct_text.h, DESIGN
//     1484) take and refuse the input as encoding's lenient codecs do
//     (base32 of the input in upper case), with the same bytes, and write
//     the input's bytes as the codecs write them.
//
// A disagreement aborts; ASan and UBSan catch the rest.
//
//   tests/fuzz/run.sh tests/crypto/fuzz/key_pem_fuzz.cpp 300
#include <sgcl/crypto/crypto.h>
#include <sgcl/crypto/detail/key_pem.h>
#include <sgcl/encoding/base32.h>
#include <sgcl/encoding/base64.h>
#include <src/crypto/detail/ct_text.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace {
    using namespace sgcl;

    span<const byte> view(const uint8_t* p, size_t n) {
        return span<const byte>(reinterpret_cast<const byte*>(p), n);
    }

    void check(bool ok, const char* what) {
        if (!ok) {
            std::fprintf(stderr, "key_pem_fuzz: %s\n", what);
            std::abort();
        }
    }

    bool known_label(std::string_view label) {
        for (auto k : crypto::detail::KeyLabels) {
            if (label == k) {
                return true;
            }
        }
        return false;
    }

    // One type of key over the text: from_pem against the reader, and a
    // key taken through its own PEM and back
    template<class K>
    void key(span<const byte> text, const expected<crypto::detail::KeyPem, crypto::error>& block) {
        auto k = K::from_pem(text);
        if (block && block->label == "PRIVATE KEY") {
            check(bool(k) == bool(K::from_pkcs8_der(block->der)), "from_pem and from_pkcs8_der disagree on a PRIVATE KEY block");
        }
        if (!k) {
            return;
        }
        check(bool(block), "from_pem took a text the reader refuses");
        crypto::secret_text pem = k->to_pem();
        auto again = K::from_pem(pem.as_span());
        check(bool(again), "a key's own PEM does not read");
        check(again->to_pem() == pem, "a key's PEM read and written is another PEM");
        check(again->to_pkcs8_der() == k->to_pkcs8_der(), "a key's PEM reads to another key");
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    const auto text = view(data, size);

    // the reader, and its block written back
    auto block = crypto::detail::read_key_pem(text);
    if (block) {
        check(known_label(block->label), "a block read under a label that is not a private key's");
        check(block->der.size() <= size, "more DER than the text holds");
        crypto::secret_bytes written = crypto::detail::write_key_pem(block->label, block->der);
        auto back = crypto::detail::read_key_pem(written);
        check(bool(back), "a block written does not read");
        check(back->label == block->label, "a block written reads under another label");
        check(back->der == block->der, "a block written reads to other bytes");
    }

    // every type of key
    key<crypto::ed25519::private_key>(text, block);
    key<crypto::x25519::private_key>(text, block);
    key<crypto::p256::private_key>(text, block);
    key<crypto::p256::ecdh_key>(text, block);
    key<crypto::p384::private_key>(text, block);
    key<crypto::p384::ecdh_key>(text, block);
    key<crypto::rsa::private_key>(text, block);

    // the constant-time codecs against encoding's, the input as text
    {
        namespace ct = crypto::detail::ct_text;
        const char* chars = reinterpret_cast<const char*>(data);
        const auto& b64 = encoding::base64::standard.lenient();
        std::vector<byte> want(b64.max_decoded_size(size) + 1), got(want.size());
        auto r = b64.decode_to(span<byte>(want.data(), want.size()), std::string_view(chars, size));
        size_t n = 0;
        const bool ok = ct::base64_decode_lenient(chars, size, reinterpret_cast<unsigned char*>(got.data()), &n);
        check(ok == r.has_value(), "the constant-time base64 and the codec disagree on a text");
        check(!ok || (n == *r && std::memcmp(got.data(), want.data(), n) == 0), "the constant-time base64 reads other bytes");
        std::string upper(chars, size);
        for (char& c : upper) {
            if (c >= 'a' && c <= 'z') {
                c = char(c - 'a' + 'A');
            }
        }
        const auto b32 = encoding::base32::standard.without_padding().lenient();
        std::vector<byte> want32(b32.max_decoded_size(size) + 1), got32(want32.size());
        auto r32 = b32.decode_to(span<byte>(want32.data(), want32.size()), std::string_view(upper));
        const bool ok32 = ct::base32_decode_lenient(chars, size, reinterpret_cast<unsigned char*>(got32.data()), &n);
        check(ok32 == r32.has_value(), "the constant-time base32 and the codec disagree on a text");
        check(!ok32 || (n == *r32 && std::memcmp(got32.data(), want32.data(), n) == 0), "the constant-time base32 reads other bytes");
        std::string e64(b64.encoded_size(size) + 4, '\0'), e32(b32.encoded_size(size) + 8, '\0');
        e64.resize(ct::base64_encode(data, size, e64.data()));
        e32.resize(ct::base32_encode(data, size, e32.data()));
        check(e64 == std::string_view(encoding::base64::standard.encode(text).as_string_view()), "the constant-time base64 writes other text");
        check(e32 == std::string_view(b32.encode(text).as_string_view()), "the constant-time base32 writes other text");
    }

    // the input as DER: written under a label and read, byte for byte
    for (auto label : crypto::detail::KeyLabels) {
        crypto::secret_bytes written = crypto::detail::write_key_pem(label, text);
        auto back = crypto::detail::read_key_pem(written);
        check(back && back->label == label, "the input's DER written does not read under its label");
        check(back->der.as_span().size() == size && (size == 0 || std::memcmp(back->der.as_span().data(), data, size) == 0),
              "the input's DER written reads to other bytes");
    }
    return 0;
}
