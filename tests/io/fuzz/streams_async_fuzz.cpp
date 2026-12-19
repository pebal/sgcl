//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The streams of io over a class with async_read alone (DESIGN 831, 833),
// handing out any bytes in the pieces the input gives, against the bytes
// read at once: streams_fuzz.cpp's checks over the asynchronous source.
//
// A buffered_reader over the class refills its own managed block through
// async_read and waits, held to streams_fuzz.cpp's model (the operations
// of streams_model.h); a refill takes no block of the value's bounce. A
// tee_reader, a multi_reader of the data cut in two and lines() read the
// class to the end. The value over it is then read whole by the derived
// forms, read_all, read_all_text and read_full, directly, through a
// limit_reader and through a buffered_reader: their synchronous read is
// the value's bounce, so each runs its async form once (a block of the
// remaining room for every piece was quadratic in the stream, review of
// 831), and through the buffered_reader that async form hands a room of
// 8 KB or more straight to the class. io::copy is streams_fuzz.cpp's only:
// it reads through a 32 KB block a call, which over the bounce is a block a
// piece (review of 831, finding 3, the coordinator's).
//
// Every async_read of the class is a coroutine frame, so the memory
// follows the pieces, not the input: the bytes the reads produce are the
// harness's output (tests/fuzz/memory_bounds.txt: io/streams_async, the
// peak and the total bounded per byte of it).
//
// The input (streams_model.h): a mode byte (bit 0: a line bound; bit 1 is
// streams_fuzz.cpp's and unused here), the bound, four piece sizes, the
// count of operations, two bytes an operation, then the data.
//
// Built with libFuzzer (tests/fuzz/run.sh tests/io/fuzz/streams_async_fuzz.cpp)
// or replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <tests/io/fuzz/streams_model.h>
#include <tests/fuzz/memory.h>

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    using namespace streams_fuzz;
    const Input in = parse(data, size);
    if (!in.ok) {
        return 0;
    }
    const uint8_t* p = in.p;
    const size_t n = in.n;
    auto whole = [&]() {
        return async_source(in, p, n);
    };

    // The operations
    {
        io::buffered_reader r(whole());
        run_operations(in, r);
    }

    // a tee_reader read to the end
    {
        io::buffer copy;
        io::tee_reader tee(whole(), copy);
        auto got = tee.read_all();
        check(got.has_value() && got->size() == n && same(got->data(), p, n));
        check(copy.size() == n && same(copy.data().data(), p, n));
        sgcl_fuzz::output(n);
    }

    // a multi_reader of the data cut in two
    {
        const size_t cut = n ? size_t(in.bound) * 131 % (n + 1) : 0;
        io::multi_reader both(vector<io::reader>{async_source(in, p, cut), async_source(in, p + cut, n - cut)});
        auto got = both.read_all();
        check(got.has_value() && got->size() == n && same(got->data(), p, n));
        sgcl_fuzz::output(n);
    }

    // lines() to the end
    {
        io::buffered_reader r(whole());
        check_lines(r, p, n);
        sgcl_fuzz::output(n);
    }

    // the derived forms, read whole; read_full's buffer is the harness's
    // own (unmetered), filled by the library
    {
        auto got = whole().read_all();
        check(got.has_value() && got->size() == n && same(got->data(), p, n));
        sgcl_fuzz::output(n);
    }
    {
        auto got = whole().read_all_text();
        check(got.has_value() && got->size() == n && same(got->data(), p, n));
        sgcl_fuzz::output(n);
    }
    {
        io::limit_reader lim(whole(), uint64_t(n));
        auto got = lim.read_all();
        check(got.has_value() && got->size() == n && same(got->data(), p, n));
        sgcl_fuzz::output(n);
    }
    {
        io::buffered_reader r(whole());
        auto got = r.read_all();
        check(got.has_value() && got->size() == n && same(got->data(), p, n));
        sgcl_fuzz::output(n);
    }
    std::vector<byte> out;
    {
        sgcl_fuzz::unmetered off;
        out.resize(n + 1);
    }
    {
        auto got = whole().read_full(span<byte>(out.data(), n));
        check(got.has_value() && *got == n && same(out.data(), p, n));
        sgcl_fuzz::output(n);
    }
    {
        // one byte more than the stream: the end part way, the bytes at the front
        io::limit_reader lim(whole(), uint64_t(n) + 1);
        auto got = lim.read_full(span<byte>(out.data(), n + 1));
        check(n == 0 ? got.has_value() && *got == 0 : !got.has_value() && got.error().is_eof() && got.error().count() == n && same(out.data(), p, n));
        sgcl_fuzz::output(n);
    }
    {
        // through a buffered_reader, whose async_read hands the room on
        io::buffered_reader r(whole());
        auto got = r.read_full(span<byte>(out.data(), n + 1));
        check(n == 0 ? got.has_value() && *got == 0 : !got.has_value() && got.error().is_eof() && got.error().count() == n && same(out.data(), p, n));
        sgcl_fuzz::output(n);
    }
    {
        sgcl_fuzz::unmetered off;
        out = std::vector<byte>();
    }
    return 0;
}
