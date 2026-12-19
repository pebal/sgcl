//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// NTPv4's NTS extension fields (RFC 8915 §5) of net::ntp: the server's
// reading of a request and the client's reading of an answer, under fixed
// keys and a fixed clock. The first byte picks the form: odd, the rest of
// the input as it is; even, a valid request (built under the fixed keys,
// 0..7 placeholders by the second byte, AES-SIV-CMAC-256 or
// AES-128-GCM-SIV by the third) with the rest of the input XORed over it
// from the offset the fourth byte gives, so the deep paths are reached.
// What must hold:
//
// - the server's answer is never larger than the request (§5.7's
//   amplification rule, and a NAK is the header and the UID echoed);
// - an answer that is not a NAK authenticates under the S2C key of the
//   request's cookie with the request's UID, and carries 1 to 8 cookies,
//   each of which opens under the server's cookie keys to the same AEAD;
// - an unchanged valid request is always answered so;
// - the input itself, read as an answer by a client with fixed keys, never
//   authenticates (a forgery under a key the input does not know) — at most
//   it is a NAK echoing the fixed UID.
//
// Built with libFuzzer (tests/fuzz/run.sh tests/net/fuzz/ntp_nts_fuzz.cpp) or
// replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <src/net/detail/nts.h>

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace {
    using namespace sgcl;
    namespace nd = sgcl::net::ntp::detail;

    void check(bool ok) {
        if (!ok) {
            std::abort();
        }
    }

    const int64_t Now = int64_t(1800000000) * 1000000000;

    nd::NtsCookieKeysState& keys() {
        static nd::NtsCookieKeysState* k = [] {
            auto* s = new nd::NtsCookieKeysState();
            s->derived = true;
            const char secret[] = "the fuzzer's cookie secret";
            s->secret.assign(reinterpret_cast<const std::byte*>(secret), reinterpret_cast<const std::byte*>(secret) + sizeof secret - 1);
            return s;
        }();
        return *k;
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 4) {
        return 0;
    }
    uint8_t c2s_key[32], s2c_key[32];
    for (int i = 0; i < 32; ++i) {
        c2s_key[i] = uint8_t(i + 1);
        s2c_key[i] = uint8_t(200 - i);
    }
    const uint16_t aead = (data[2] & 1) ? nd::NtsAeadGcmSiv128 : nd::NtsAeadSivCmac256;
    const size_t ks = nd::NtsAead::key_size(aead);
    nd::NtsAead c2s, s2c;
    c2s.set(aead, c2s_key, ks);
    s2c.set(aead, s2c_key, ks);
    uint8_t uid[32];
    for (int i = 0; i < 32; ++i) {
        uid[i] = uint8_t(0xA0 + i);
    }
    std::vector<uint8_t> req;
    bool pristine = false;
    if (data[0] & 1) {
        req.assign(data + 1, data + size);
    } else {
        std::string cookie = nd::nts_cookie_seal(keys(), Now, aead, c2s_key, s2c_key, ks);
        req.resize(2048);
        const size_t n = nd::nts_request(req.data(), req.size(), 0x1122334455667788ull, uid, cookie, data[1] % 8, c2s);
        req.resize(n);
        const size_t from = data[3] % (n ? n : 1);
        pristine = true;
        for (size_t i = 4; i < size && from + i - 4 < n; ++i) {
            req[from + i - 4] ^= data[i];
            pristine = pristine && data[i] == 0;
        }
    }
    nd::NtpServerSettings s;
    std::vector<uint8_t> out(2048);
    const size_t m = nd::nts_answer(req.data(), req.size(), out.data(), out.size(), s, keys(), Now, Now + 1000);
    check(m <= req.size());
    if (pristine) {
        check(m > 48 && out[1] != 0);
    }
    if (m > 48 && out[1] != 0) {
        // answered (not a NAK): the UID echoed, the Authenticator under the cookie's S2C
        std::vector<nd::NtsField> fields;
        check(nd::nts_fields(out.data(), m, 48, fields));
        check(!fields.empty() && fields[0].type == nd::NtsEfUniqueId);
        if (pristine) {
            auto reply = nd::nts_read_reply(out.data(), m, uid, s2c);
            check(reply && !reply->nak && !reply->cookies.empty() && reply->cookies.size() <= nd::NtsCookiesHeld);
            for (auto& c : reply->cookies) {
                uint16_t a = 0;
                uint8_t x[32], y[32];
                size_t z = 0;
                check(nd::nts_cookie_open(keys(), Now, reinterpret_cast<const uint8_t*>(c.data()), c.size(), a, x, y, z));
                check(a == aead && z == ks && std::memcmp(y, s2c_key, ks) == 0);
            }
        }
    }
    // the input as an answer: never authentic
    auto forged = nd::nts_read_reply(data, size, uid, s2c);
    check(!forged || forged->nak);
    return 0;
}
