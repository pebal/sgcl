//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// compress's Deflater on any data, round trip: the first byte picks the
// level (0..9, Huffman only) and the strategy (default or filtered, zlib's
// Z_FILTERED), the second the size of the pieces written (1..256, a flush
// after every fourth piece when its bit is set); the rest is the data. The
// stream inflated must be the data. Written without a flush, the stream
// must be what a new Deflater makes of the data in one write (streaming ==
// one-shot, any piece size): write() gathers the pieces and codes them
// only when the window is full, so this holds the gathering, the coding
// running at the same points either way. Without the filtered strategy, the one-shot
// flate::compress (the thread's Deflater, reset from the inputs and levels
// before) must make it too. The
// stream, its flushes among it, is read by zlib too (DESIGN 562): it must
// end there, every byte taken, with the data.
//
//   tests/fuzz/run.sh tests/compress/fuzz/deflater_fuzz.cpp 300
#include <sgcl/compress/flate.h>
#include <tests/fuzz/memory.h>

#include <zlib.h>

#include <cstdlib>
#include <cstring>
#include <vector>

namespace {
    // The bytes copied into malloc memory of exactly their size: a read
    // past their end is ASan's to see, which a managed buffer or a
    // vector's spare capacity hides
    struct exact {
        uint8_t* p;
        size_t n;

        exact(const void* src, size_t size)
        : p(static_cast<uint8_t*>(std::malloc(size ? size : 1))), n(size) {
            if (size) {
                std::memcpy(p, src, size);
            }
        }

        exact(const exact&) = delete;
        exact& operator=(const exact&) = delete;

        ~exact() {
            std::free(p);
        }

        sgcl::span<const std::byte> bytes() const {
            return sgcl::span<const std::byte>(reinterpret_cast<const std::byte*>(p), n);
        }
    };
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 2) {
        return 0;
    }
    using namespace sgcl;
    const int levels[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, compress::level::huffman_only};
    const int level = levels[(data[0] & 0x7F) % 11];
    const bool filtered = data[0] & 0x80;
    const size_t piece = 1 + (data[1] & 0x7F) * 2;
    const bool flushes = data[1] & 0x80;
    data += 2;
    size -= 2;
    compress::detail::Deflater d(level, filtered);
    std::vector<uint8_t> out;
    size_t pieces = 0;
    for (size_t at = 0; at < size; at += piece) {
        d.write(data + at, std::min(piece, size - at), out);
        if (flushes && ++pieces % 4 == 0) {
            d.flush(out);
        }
    }
    d.finish(out);
    auto back = compress::flate::decompress(exact(out.data(), out.size()).bytes());
    if (!back || back->size() != size || (size && std::memcmp(back->data(), data, size) != 0)) {
        std::abort();
    }
    {
        sgcl_fuzz::unmetered off;   // zlib's memory is not the library's (tests/fuzz/memory.h)
        z_stream z{};
        inflateInit2(&z, -15);
        std::vector<uint8_t> plain(size + 1);
        z.next_in = out.data();
        z.avail_in = uInt(out.size());
        z.next_out = plain.data();
        z.avail_out = uInt(plain.size());
        const int st = inflate(&z, Z_FINISH);
        const size_t got = plain.size() - z.avail_out;
        const bool all = z.avail_in == 0;
        inflateEnd(&z);
        if (st != Z_STREAM_END || !all || got != size || (size && std::memcmp(plain.data(), data, size) != 0)) {
            std::abort();
        }
    }
    // the reference, a new Deflater given the data in one write, is the
    // harness's own: its tables (as large as the stream's d above) are not
    // counted, as a reference library's are not (tests/fuzz/memory.h)
    std::vector<uint8_t> want;
    {
        sgcl_fuzz::unmetered off;
        compress::detail::Deflater f(level, filtered);
        f.write(data, size, want);
        f.finish(want);
    }
    // written in pieces without a flush, the stream is the one write's:
    // the pieces gathered until the window is full, the coding at the
    // same points
    if (!flushes && out != want) {
        std::abort();
    }
    if (!filtered) {
        auto got = compress::flate::compress(span<const std::byte>(reinterpret_cast<const std::byte*>(data), size), {.level = level});
        if (got.size() != want.size() || (!want.empty() && std::memcmp(got.data(), want.data(), want.size()) != 0)) {
            std::abort();
        }
    }
    return 0;
}
