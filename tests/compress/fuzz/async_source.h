//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The async-only mode of compress's stream harnesses (DESIGN 835, review
// finding 2): a source class with async_read alone, under which a reader
// that fills its own input refills it through the source's async_read,
// waited on the calling thread (`_fill_waited`, tar's `_read_waited`), and
// its synchronous twin handing out the same pieces through read. The
// harness reads one reader over each and holds them to the same outcome:
// the same bytes, and where one fails, the same failure (code and message)
// at the same place: the waited refill changes no byte and no refusal.
//
// The pieces: the size the input's middle byte picks, 2^0 to 2^16 bytes a
// call, or as much as each room takes (every 18th value: the reader's
// managed input then grows to its largest block); never fewer bytes a call
// than 1/1024 of the input, so that a long input makes at most about a
// thousand calls of the source (each async_read is a coroutine frame,
// which the memory bound counts) beside one a room.
#pragma once

#include <sgcl/compress/compress.h>
#include <tests/fuzz/memory.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>

namespace compress_fuzz {
    using namespace sgcl;

    // The size of the pieces a source hands out, from the byte `b` of the input
    inline size_t async_step(uint8_t b, size_t size) {
        const unsigned k = b % 18;
        const size_t chosen = k == 17 ? SIZE_MAX : size_t(1) << k;
        return std::max(chosen, size / 1024 + 1);
    }

    // The data [p, p + n) in pieces of `step` through read; plain memory
    // the harness owns, outliving the reader
    struct SyncPieces {
    public:
        using families = sgcl::families<io::family::reader>;

        const uint8_t* p;
        size_t n;
        size_t step;
        size_t at = 0;

        expected<size_t, io::error> read(span<std::byte> b) {
            const size_t k = std::min({step, b.size(), n - at});
            if (k) {
                std::memcpy(b.data(), p + at, k);
            }
            at += k;
            return k;
        }
    };

    // The same pieces through async_read alone: io finds no read on the
    // class, so a reader over it refills through the waited task
    struct AsyncPieces {
    public:
        using families = sgcl::families<io::family::reader>;

        const uint8_t* p;
        size_t n;
        size_t step;
        size_t at = 0;

        async::task<expected<size_t, io::error>> async_read(slice<std::byte> b) {
            const size_t k = std::min({step, b.size(), n - at});
            if (k) {
                std::memcpy(b.data(), p + at, k);
            }
            at += k;
            co_return k;
        }
    };

    inline io::reader sync_source(const uint8_t* p, size_t n, size_t step) {
        return io::reader(make_tracked<SyncPieces>(SyncPieces{p, n, step}));
    }

    inline io::reader async_source(const uint8_t* p, size_t n, size_t step) {
        return io::reader(make_tracked<AsyncPieces>(AsyncPieces{p, n, step}));
    }

    inline void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    // What a reader gave, read to its end, a failure or `cap` bytes
    struct Outcome {
        std::string bytes;
        bool ended = false;
        bool failed = false;
        error_code code;
        std::string message;
    };

    template<class R>
    Outcome drain(R& r, size_t cap) {
        Outcome o;
        std::byte buf[4096];
        while (o.bytes.size() < cap) {
            auto n = r.read(span<std::byte>(buf, sizeof buf));
            if (!n) {
                o.failed = true;
                o.code = n.error().code();
                o.message = std::string(n.error().message().as_string_view());
                break;
            }
            if (*n == 0) {
                o.ended = true;
                break;
            }
            o.bytes.append(reinterpret_cast<const char*>(buf), *n);
        }
        sgcl_fuzz::output(o.bytes.size());   // what the library produced (tests/fuzz/memory.h)
        return o;
    }

    inline void same(const Outcome& a, const Outcome& b) {
        check(a.ended == b.ended && a.failed == b.failed && a.bytes == b.bytes);
        check(a.code == b.code && a.message == b.message);
    }

    // A reader of type R over the data in the pieces `step` picks, once
    // through read and once through async_read alone: the same outcome.
    // `make(source)` builds the reader (its options as the harness's)
    template<class Make>
    void sync_equals_async(const uint8_t* p, size_t n, size_t step, size_t cap, Make make) {
        Outcome s;
        {
            auto r = make(sync_source(p, n, step));
            s = drain(r, cap);
        }
        Outcome a;
        {
            auto r = make(async_source(p, n, step));
            a = drain(r, cap);
        }
        same(s, a);
    }
}
