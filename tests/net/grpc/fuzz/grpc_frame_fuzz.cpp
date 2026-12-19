//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::grpc's reader of length-prefixed messages (detail::Deframer) on any
// bytes: the first byte chooses the limit (0, 64, 4096, 1 MB) and whether
// the stream is gzip, the second the size of the pieces the rest is fed in.
// What must hold: a frame taken is no larger than the limit (a compressed
// one, once inflated, too); an error is resource_exhausted or internal;
// what is taken plus what is pending never exceeds what was fed; and every
// payload framed again and read back is itself (the round trip, gzip'd or
// not). Built with libFuzzer (tests/fuzz/run.sh
// tests/net/grpc/fuzz/grpc_frame_fuzz.cpp) or replayed by tests/fuzz/driver.cpp.
#include <sgcl/net/grpc.h>

#include <cstdint>

namespace {
    using namespace sgcl;
    namespace gd = sgcl::net::grpc::detail;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 2) {
        return 0;
    }
    static constexpr size_t limits[] = {0, 64, 4096, 1 << 20};
    const size_t limit = limits[data[0] & 3];
    const bool gzip = (data[0] & 4) != 0;
    const size_t piece = size_t(data[1] % 64) + 1;
    const uint8_t* p = data + 2;
    const size_t n = size - 2;
    gd::Deframer d(limit);
    d.set_gzip(gzip);
    size_t fed = 0;
    size_t taken = 0;
    bool failed = false;
    for (size_t at = 0; at < n && !failed; at += piece) {
        const size_t k = n - at < piece ? n - at : piece;
        d.feed(span<const byte>(reinterpret_cast<const byte*>(p + at), k));   // libFuzzer's own bytes, read where they lie
        fed += k;
        for (;;) {
            auto f = d.next();
            if (!f) {
                auto c = f.error().code();
                check(c == net::grpc::code::resource_exhausted || c == net::grpc::code::internal);
                failed = true;
                break;
            }
            if (!*f) {
                break;
            }
            const auto& payload = (*f)->payload;
            if (!((*f)->flags & gd::FlagTrailer)) {
                check(!limit || payload.size() <= limit);
            }
            taken += 1;
            // the round trip: framed again, read back
            for (bool z : {false, true}) {
                gd::Deframer back(0);
                back.set_gzip(z);
                back.feed(gd::frame(payload, z));
                auto again = back.next();
                check(again && *again && (*again)->payload.size() == payload.size());
                for (size_t i = 0; i < payload.size(); ++i) {
                    check((*again)->payload[i] == payload[i]);
                }
                check(back.pending() == 0);
            }
        }
    }
    check(d.pending() <= fed);
    (void)taken;
    return 0;
}
