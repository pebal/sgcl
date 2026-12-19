//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// crypto::sealer (sgcl/crypto/sealer.h) on any bytes, under a fixed key set
// of two keys. The first byte picks the purpose's length (0..15); then the
// purpose, the rest the data. What must hold:
//
// - the data as sealed data, a signed token, a sealed token, a stream's
//   bytes, a stream's header to rewrap, and exported keys: none opens,
//   verifies or imports (each would need the key), and none crashes;
// - the data sealed opens back to itself under the purpose and not under
//   another one; as a signed and as a sealed token it reads back; as a
//   stream it opens back, and its header rewrapped opens it too.
//
// A difference aborts.
//
//   tests/fuzz/run.sh tests/crypto/fuzz/sealer_fuzz.cpp 60
#include <sgcl/crypto/sealer.h>
#include <sgcl/io/stream.h>
#include <tests/fuzz/memory.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>

namespace {
    using namespace sgcl;
    using crypto::sealer;

    void check(bool ok, const char* what) {
        if (!ok) {
            std::fprintf(stderr, "sealer_fuzz: %s\n", what);
            std::abort();
        }
    }

    // a set of two keys, made for each input (a handle lives on the stack)
    sealer keys() {
        static const unsigned char k[32] = {7, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31};
        return sealer::from_key(span<const byte>(reinterpret_cast<const byte*>(k), 32))->rotate();
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size == 0) {
        return 0;
    }
    const sealer s = keys();
    const size_t pn = (data[0] & 15) < size - 1 ? (data[0] & 15) : size - 1;
    const string purpose(reinterpret_cast<const char*>(data + 1), pn);
    const span<const byte> d(reinterpret_cast<const byte*>(data + 1 + pn), size - 1 - pn);
    const string text(reinterpret_cast<const char*>(d.data()), d.size());
    // what comes from outside
    check(!s.open(d, purpose), "data opened that no key sealed");
    check(!s.verify_token(text, purpose), "a token verified that no key signed");
    check(!s.open_token(text, purpose), "a token opened that no key sealed");
    {
        io::buffer in(d);
        check(!s.open_stream(in, io::discard, purpose), "a stream opened that no key sealed");
    }
    check(!s.rewrap(d), "a header rewrapped that no key made");
    static const unsigned char wk[32] = {1};
    (void)sealer::import_keys(text, span<const byte>(reinterpret_cast<const byte*>(wk), 32));
    // round trips
    auto sealed = s.seal(d, purpose);
    auto back = s.open(sealed, purpose);
    check(back && back->size() == d.size() && (d.size() == 0 || std::memcmp(back->data(), d.data(), d.size()) == 0), "sealed data does not open back");
    check(!s.open(sealed, string(std::string(purpose.as_string_view()) + "x")), "sealed data opened under another purpose");
    if (text.size() <= 40000) {   // a token is at most 64 KiB of text
        auto t = s.sign_token(text, purpose, std::chrono::hours(1));
        auto v = s.verify_token(t, purpose);
        check(v && *v == text, "a signed token does not read back");
        auto st = s.seal_token(text, purpose, std::chrono::hours(1));
        auto o = s.open_token(st, purpose);
        check(o && *o == text, "a sealed token does not read back");
    } else {
        // refused exactly when the token's text would pass 64 KiB
        bool thrown = false;
        try {
            (void)s.sign_token(text, purpose, std::chrono::hours(1));
        } catch (const std::invalid_argument&) {
            thrown = true;
        }
        check(thrown == ((45 + text.size() + 2) / 3 * 4 > 65536), "sign_token's 64 KiB contract");
    }
    io::buffer in(d), out;
    check(s.seal_stream(in, out, purpose).has_value(), "a stream does not seal");
    auto stream = out.data();
    io::buffer again(stream), plain;
    check(s.open_stream(again, plain, purpose).has_value(), "a stream does not open back");
    check(plain.data().size() == d.size() && (d.size() == 0 || std::memcmp(plain.data().data(), d.data(), d.size()) == 0), "a stream opens to other data");
    auto header = s.rewrap(stream);
    check(header.has_value() && header->size() == sealer::stream_header_size, "a header does not rewrap");
    return 0;
}
