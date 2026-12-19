//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// DTLS's record layer (src/net/tls/detail/dtls_record.h) on any bytes. The
// first byte picks the keys (1.2's AES-GCM or ChaCha20-Poly1305, 1.3's of
// each suite) and the second the content type; the rest is both a
// plaintext and a datagram. What must hold:
//
// - a plaintext sealed opens to itself (1.2: under its epoch and sequence
//   number; 1.3: its header with the sequence number decrypted by the mask
//   of its ciphertext, the inner type back);
// - a sealed record changed in any byte does not open;
// - the records of any datagram frame within it (each step forward, never
//   past its end), and none of them opens under the keys (the bytes were not
//   sealed by them).
//
// Built with libFuzzer (tests/fuzz/run.sh tests/net/dtls/fuzz/dtls_record_fuzz.cpp)
// or replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <src/net/tls/detail/dtls_record.h>
#include <tests/net/dtls/fuzz/dtls_fuzz_common.h>

using namespace dtls_fuzz;

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 3) {
        return 0;
    }
    static const td::Cipher ciphers[] = {td::Cipher::ecdhe_ecdsa_aes_128_gcm_sha256, td::Cipher::ecdhe_ecdsa_chacha20_poly1305_sha256, td::Cipher::aes_128_gcm_sha256,
                                         td::Cipher::aes_256_gcm_sha384, td::Cipher::chacha20_poly1305_sha256};
    const td::Cipher cipher = ciphers[data[0] % 5];
    const bool tls12 = data[0] % 5 < 2;
    const uint8_t type = uint8_t(20 + data[1] % 7);
    const uint8_t* p = data + 2;
    const size_t n = std::min<size_t>(size - 2, td::MaxPlaintext - 1);
    td::Secret secret;
    secret.size = tls12 ? uint8_t(td::key_size(cipher) + td::iv_size12(cipher)) : uint8_t(td::hash_size(td::hash_of(cipher)));
    for (size_t i = 0; i < secret.size; ++i) {
        secret.bytes[i] = uint8_t(i * 7 + data[0]);
    }
    td::DtlsKeys k;
    {
        td::DtlsLabels labels;
        if (tls12) {
            k.install12(cipher, secret);
        } else {
            k.install13(cipher, secret);
        }
    }
    const uint64_t seq = uint64_t(data[1]) * 977;
    std::vector<uint8_t> rec(n + 64);
    std::vector<uint8_t> plain(n + 64);
    size_t sealed = 0;
    if (tls12) {
        sealed = k.seal12(type, 1, seq, p, n, rec.data());
        auto m = k.open12(type, 1, seq, rec.data() + td::DtlsHeader12, sealed - td::DtlsHeader12, plain.data());
        check(m && *m == n && std::equal(plain.begin(), plain.begin() + long(n), p));
        rec[td::DtlsHeader12 + (data[1] % (sealed - td::DtlsHeader12))] ^= 0x40;
        check(!k.open12(type, 1, seq, rec.data() + td::DtlsHeader12, sealed - td::DtlsHeader12, plain.data()));
    } else {
        sealed = k.seal13(type, 3, seq, p, n, nullptr, 0, 0, rec.data());
        size_t at = 0;
        td::DtlsRecord r;
        check(td::dtls_next_record(rec.data(), sealed, at, 0, r) && at == sealed && r.form == td::DtlsRecord::Form::unified && r.epoch == 3);
        uint8_t mask[16];
        k.sn_mask(r.body, mask);
        const uint64_t low = r.seq ^ (uint64_t(mask[0]) << 8 | mask[1]);
        check(low == (seq & 0xFFFF));
        uint8_t header[5];
        std::copy(r.header, r.header + 5, header);
        header[1] = uint8_t(low >> 8);
        header[2] = uint8_t(low);
        uint8_t inner = 0;
        auto m = k.open13(header, 5, seq, r.body, r.body_size, plain.data(), inner);
        check(m && *m == n && inner == type && std::equal(plain.begin(), plain.begin() + long(n), p));
        rec[5 + (data[1] % (sealed - 5))] ^= 0x40;
        check(!k.open13(header, 5, seq, rec.data() + 5, sealed - 5, plain.data(), inner));
    }
    // the input as a datagram: framed within it; nothing of it opens
    size_t at = 0;
    td::DtlsRecord r;
    while (true) {
        const size_t before = at;
        if (!td::dtls_next_record(data, size, at, 0, r)) {
            break;
        }
        check(at > before && at <= size && r.body + r.body_size <= data + size);
        if (r.form == td::DtlsRecord::Form::unified && r.body_size >= 17) {
            uint8_t inner = 0;
            std::vector<uint8_t> out(r.body_size);
            check(!k.open13(r.header, r.header_size, r.seq, r.body, r.body_size, out.data(), inner) || tls12);
        }
    }
    return 0;
}
