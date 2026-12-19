//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The streams of io over any bytes cut into any pieces, against the bytes
// read at once. The source is a reader that hands the data out in pieces
// of the sizes the input gives (1..9436 bytes, so that reads cross the 8 KB
// block of a buffered_reader both ways), or an io::buffer holding it all.
// A buffered_reader over it takes a sequence of operations from the input
// — read, read_line, read_until, peek, read_byte, discard, read_all — each
// held to a model that is only a position in the data: what a line, a
// token, a peek must be there. A bound on the line (set_max_line) is
// refused exactly when the token is longer, and the token is skipped with
// its delimiter, wherever its end lies. Then, each over a fresh
// source: io::copy of a limit_reader into an io::buffer, a tee_reader read
// to the end with its copy in a second buffer, a multi_reader of the data
// cut in two, and lines() to the end: each must give the data (or its
// lines) as one read of the whole does. Last, an io::buffer of the data
// takes the operations again as writes of slices of its own bytes back
// into it (own_bytes_written_back below), held to a model of its bytes.
//
// The sources here are synchronous; the same streams over a class with
// async_read alone are streams_async_fuzz.cpp's, whose memory follows a
// coroutine frame a piece and has a row of its own (tests/fuzz/
// memory_bounds.txt). This harness keeps the default bound, 64 x the input
// + 1 MB.
//
// The input (streams_model.h): a mode byte (bit 0: a line bound, bit 1: an
// io::buffer for the source of the operations), the bound, four piece
// sizes, the count of operations, two bytes an operation, then the data.
//
// Built with libFuzzer (tests/fuzz/run.sh tests/io/fuzz/streams_fuzz.cpp)
// or replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <tests/io/fuzz/streams_model.h>

#include <string>

namespace {
    using namespace streams_fuzz;

    // A slice of an io::buffer's own bytes written back into it, an
    // operation of the input's two bytes each: appended as it is, after
    // clear(), after reads took the front (all of it: the buffer clears
    // itself), after other bytes went over the slice's place, and at a
    // position a seek set (inside what is held, or past it, the gap's zeros
    // over the slice). The slice holds the buffer's old block as its owner,
    // so after a clear() it views memory past the size, where the write
    // puts its bytes. The model is the bytes the buffer holds; a slice
    // gives the model's bytes where nothing wrote over them, and its write
    // gives the bytes it viewed just before the call. The buffer stays
    // within 2 x the data + 4 KB (an append that would pass it is made
    // after a clear() instead), each operation moves at most 15.5 KB: the
    // memory and the work per input stay within the harness's default bound
    void own_bytes_written_back(const Input& in, const uint8_t* p, size_t n) {
        io::buffer b(span<const byte>(reinterpret_cast<const byte*>(p), n));
        std::string model(reinterpret_cast<const char*>(p), n);
        const size_t cap = 2 * n + 4096;
        std::vector<byte> taken;
        for (size_t i = 0; i < in.ops; ++i) {
            const uint8_t op = in.op[2 * i];
            const uint8_t arg = in.op[2 * i + 1];
            if (model.empty()) {   // refilled from the data
                const size_t m = std::min(n, size_t(arg) + 1);
                check(b.write(span<const byte>(reinterpret_cast<const byte*>(p), m)).value_or(0) == m);
                model.assign(reinterpret_cast<const char*>(p), m);
                continue;
            }
            const size_t live = model.size();
            const size_t from = (size_t(op) * 257 + arg) % live;
            const size_t len = std::min(live - from, size_t(arg) * 61 + 1);
            const slice<const byte> s = b.data().subslice(from, len);
            check(same(s.data(), reinterpret_cast<const uint8_t*>(model.data()) + from, len));
            const std::string want = model.substr(from, len);
            unsigned kind = op % 5;
            const size_t k = size_t(op / 5) % live + 1;   // the bytes reads take first (kind 2)
            if ((kind == 0 && live + len > cap) || (kind == 2 && live - k + len > cap)) {
                kind = 1;   // an append past the bound: after clear() instead
            }
            size_t at = 0;   // where the slice's bytes go in the model
            switch (kind) {
            case 0:   // appended as it is
                at = live;
                check(b.write(s).value_or(0) == len);
                model += want;
                break;
            case 1:   // after clear()
                b.clear();
                check(b.write(s).value_or(0) == len);
                model = want;
                break;
            case 2: {   // after reads took the front
                taken.resize(k);
                check(b.read_full(taken).value_or(0) == k);
                model.erase(0, k);
                at = model.size();
                check(b.write(s).value_or(0) == len);
                model += want;
                break;
            }
            case 3:
            case 4: {   // other bytes first, then the slice at the end or at a seek's position
                b.clear();
                const size_t m = std::min(n, size_t(op / 5) % 64);
                check(b.write(span<const byte>(reinterpret_cast<const byte*>(p), m)).value_or(0) == m);
                model.assign(reinterpret_cast<const char*>(p), m);
                at = kind == 3 ? m : size_t(arg) % (m + 64);
                if (kind == 4) {
                    check(b.seek(int64_t(at)).value_or(~uint64_t(0)) == at);
                }
                const std::string viewed(reinterpret_cast<const char*>(s.data()), len);   // what the slice views at the call
                check(b.write(s).value_or(0) == len);
                model.resize(std::max(model.size(), at + len), '\0');
                model.replace(at, len, viewed);
                if (kind == 4) {
                    check(b.seek(0, io::seek_from::end).value_or(~uint64_t(0)) == model.size());
                }
                break;
            }
            }
            check(b.size() == model.size());
            check(same(b.data().data() + at, reinterpret_cast<const uint8_t*>(model.data()) + at, len));
        }
        check(b.size() == model.size() && same(b.data().data(), reinterpret_cast<const uint8_t*>(model.data()), model.size()));
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    using namespace streams_fuzz;
    const Input in = parse(data, size);
    if (!in.ok) {
        return 0;
    }
    const uint8_t* p = in.p;
    const size_t n = in.n;

    // The operations
    {
        Pieces src = pieces(in, p, n);
        io::buffered_reader r = (in.mode & 2) ? io::buffered_reader(io::buffer(span<const byte>(reinterpret_cast<const byte*>(p), n)))
                                              : io::buffered_reader(src.reader());
        run_operations(in, r);
    }

    // copy of a limit_reader into a buffer
    {
        Pieces src = pieces(in, p, n);
        const uint64_t limit = uint64_t(in.bound) * 97;
        io::limit_reader lim(src.reader(), limit);
        io::buffer out;
        auto got = io::copy(out, std::move(lim));   // a temporary: the value keeps its own copy
        const size_t want = size_t(std::min<uint64_t>(limit, n));
        check(got.has_value() && *got == want);
        check(out.size() == want && same(out.data().data(), p, want));
    }

    // a tee_reader read to the end
    {
        Pieces src = pieces(in, p, n);
        io::buffer copy;
        io::tee_reader tee(src.reader(), copy);
        auto got = tee.read_all();
        check(got.has_value() && got->size() == n && same(got->data(), p, n));
        check(copy.size() == n && same(copy.data().data(), p, n));
    }

    // a multi_reader of the data cut in two
    {
        const size_t cut = n ? size_t(in.bound) * 131 % (n + 1) : 0;
        Pieces a = pieces(in, p, cut);
        Pieces b = pieces(in, p + cut, n - cut);
        io::multi_reader both(vector<io::reader>{a.reader(), b.reader()});
        auto got = both.read_all();
        check(got.has_value() && got->size() == n && same(got->data(), p, n));
    }

    // lines() to the end
    {
        Pieces src = pieces(in, p, n);
        io::buffered_reader r(src.reader());
        check_lines(r, p, n);
    }

    // an io::buffer's own bytes written back into it
    own_bytes_written_back(in, p, n);
    return 0;
}
