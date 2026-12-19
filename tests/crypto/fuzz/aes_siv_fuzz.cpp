//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// crypto::aes_siv's open on any bytes, and seal and open on any plaintext.
// The first byte picks the key's length (32, 48, 64), whether there is a
// nonce, and the additional data's length; the key, the nonce and the AD
// come from the next bytes, the rest is the data. What must hold:
//
// - the data as sealed bytes does not open (a forgery needs the SIV of a key
//   the input does not know: 2^-128), and the bytes open_to would have
//   written are zero after it;
// - the data as plaintext seals to plaintext + 16 bytes, the same twice
//   (deterministic), the same in place, and opens back to itself, in place
//   too;
// - the sealed data with one bit changed (the bit chosen by the input) does
//   not open, nor does it under another nonce.
//
// Built with libFuzzer (tests/fuzz/run.sh tests/crypto/fuzz/aes_siv_fuzz.cpp)
// or replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/crypto/siv.h>

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace {
    using namespace sgcl;
    using bytes = std::vector<std::byte>;

    void check(bool ok) {
        if (!ok) {
            std::abort();
        }
    }

    span<const std::byte> sl(const bytes& b) {
        return span<const byte>(b.data(), b.size());
    }

    span<std::byte> ml(bytes& b) {
        return span<byte>(b.data(), b.size());
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 1) {
        return 0;
    }
    const uint8_t mode = data[0];
    const size_t key_size = 32 + 16 * size_t(mode % 3);
    const size_t nonce_size = (mode & 4) ? 16 : 0;
    const size_t aad_size = size_t(mode >> 3) * 2;
    if (size < 1 + key_size + nonce_size + aad_size) {
        return 0;
    }
    const auto* p = reinterpret_cast<const std::byte*>(data + 1);
    bytes key(p, p + key_size);
    bytes nonce(p + key_size, p + key_size + nonce_size);
    bytes aad(p + key_size + nonce_size, p + key_size + nonce_size + aad_size);
    bytes msg(p + key_size + nonce_size + aad_size, reinterpret_cast<const std::byte*>(data + size));
    crypto::aes_siv s(sl(key));

    // the data as a sealed message
    check(!s.open(sl(nonce), sl(msg), sl(aad)));
    if (msg.size() >= 16) {
        bytes out(msg.size() - 16, std::byte(0x5a));
        check(!s.open_to(ml(out), sl(nonce), sl(msg), sl(aad)));
        for (auto b : out) {
            check(b == std::byte(0));
        }
    }

    // the data as plaintext
    auto sealed = s.seal(sl(nonce), sl(msg), sl(aad));
    check(sealed.size() == msg.size() + 16);
    auto again = s.seal(sl(nonce), sl(msg), sl(aad));
    check(sealed.size() == again.size() && std::memcmp(sealed.data(), again.data(), sealed.size()) == 0);
    bytes place(msg.size() + 16);
    std::memcpy(place.data(), msg.data(), msg.size());
    check(s.seal_to(ml(place), sl(nonce), span<const byte>(place.data(), msg.size()), sl(aad)) == msg.size() + 16);
    check(std::memcmp(place.data(), sealed.data(), sealed.size()) == 0);
    auto back = s.open_to(ml(place), sl(nonce), span<const byte>(place.data(), place.size()), sl(aad));
    check(back && *back == msg.size() && std::memcmp(place.data(), msg.data(), msg.size()) == 0);
    auto opened = s.open(sl(nonce), span<const byte>(sealed.data(), sealed.size()), sl(aad));
    check(opened && opened->size() == msg.size() && std::memcmp(opened->data(), msg.data(), msg.size()) == 0);

    // one bit changed, another nonce
    bytes bad(sealed.begin(), sealed.end());
    const size_t bit = (size_t(mode) * 131 + msg.size()) % (bad.size() * 8);
    bad[bit / 8] ^= std::byte(1u << (bit % 8));
    check(!s.open(sl(nonce), sl(bad), sl(aad)));
    bytes other = nonce;
    other.push_back(std::byte(1));
    check(!s.open(sl(other), span<const byte>(sealed.data(), sealed.size()), sl(aad)));
    return 0;
}
