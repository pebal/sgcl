//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// zstd on any bytes, two ways:
//   - the bytes as frames: decompress in memory and the reader fed in
//     pieces of every size the last byte picks must agree; and against
//     libzstd (its window held to the same 16 MB): what libzstd decodes,
//     the library decodes too, to the same bytes;
//   - the bytes as data: compressed at a level and with options the first
//     bytes pick (now and then against a raw dictionary cut from the data),
//     by compress and by the writer in pieces, decoded by the library and by
//     libzstd to the same; and now and then stored twice, whose frame is
//     one copy more than the frame of the data once (levels 13 to 19), or
//     noise drawn from the bytes stored twice (levels 1 to 4 and -1); with
//     the window the options drew when the copy lies within it, the copy
//     then reaching across a block's start where the window is 2^17 bytes
//     or less (the window measured from each position, DESIGN 1345);
//   - for one input in 16 a table of records as a program's binary holds them
//     (tests/compress/period_tables.h, its shape drawn from the bytes),
//     compressed at an optimal level (16 to 22) and read back by both: the
//     inputs libFuzzer makes never reach such data, a counter rising record
//     by record over tens of KB, where the optimal parser's wrapped prices
//     wrote a match longer than its bytes with the matcher of package 1345's
//     first round (DESIGN 1497). The cause itself is held on every input at
//     16 to 22 by the parser's assertions, which a fuzz build keeps (no
//     NDEBUG): a price without its literals' length code, a price past its
//     bound, a match its bytes do not hold.
//
//   SGCL_FUZZ_LIBS="-I/opt/homebrew/opt/zstd/include -L/opt/homebrew/opt/zstd/lib -lzstd" \
//       tests/fuzz/run.sh tests/compress/fuzz/zstd_fuzz.cpp 300
#include <sgcl/compress/compress.h>
#include <tests/compress/period_tables.h>
#include <tests/fuzz/input.h>
#include <tests/fuzz/memory.h>

#include <zstd.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <string>
#include <vector>

namespace {
    using namespace sgcl;
    using zstd = compress::zstd;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    struct pieces {
    public:
        using families = sgcl::families<io::family::reader>;

        const uint8_t* data;
        size_t size;
        size_t step;
        size_t at = 0;

        expected<size_t, io::error> read(span<std::byte> b) {
            size_t n = std::min({step, b.size(), size - at});
            std::memcpy(b.data(), data + at, n);
            at += n;
            return n;
        }
    };

    // A copy of exactly n bytes in memory of malloc's, which ASan guards:
    // the decoder never reads frames from a managed buffer here (ASan does
    // not see a read past the end of one)
    struct exact {
        uint8_t* p;
        size_t n;

        template<class B>
        explicit exact(const B& b)
        : p(static_cast<uint8_t*>(std::malloc(b.size() ? b.size() : 1)))
        , n(b.size()) {
            std::memcpy(p, b.data(), n);
        }

        ~exact() {
            std::free(p);
        }

        exact(const exact&) = delete;
        exact& operator=(const exact&) = delete;
    };

    constexpr size_t Cap = size_t(1) << 22;

    constexpr unsigned WindowLog = 24;
    // the memory a frame of that window takes: twice the window and a block
    // (a stream's buffer, held against max_memory whole; in memory without a
    // dictionary no window is made, quality-1 Q9), and room for a dictionary
    constexpr uint64_t MaxMemory = (uint64_t(2) << WindowLog) + (uint64_t(4) << 20);

    std::string str(const vector<std::byte>& v) {
        return std::string(reinterpret_cast<const char*>(v.data()), v.size());
    }

    span<const std::byte> view(const uint8_t* p, size_t n) {
        return span<const std::byte>(reinterpret_cast<const std::byte*>(p), n);
    }

    // libzstd's reading of every frame, its window held to 2^WindowLog
    bool theirs(const uint8_t* data, size_t size, const std::string& dict, std::string& out) {
        sgcl_fuzz::unmetered off;   // libzstd's memory and its output's room are not the library's (tests/fuzz/memory.h)
        ZSTD_DCtx* d = ZSTD_createDCtx();
        ZSTD_DCtx_setParameter(d, ZSTD_d_windowLogMax, int(WindowLog));
        if (!dict.empty()) {
            ZSTD_DCtx_refPrefix(d, dict.data(), dict.size());   // raw content, as the library's raw dictionary
        }
        out.assign(Cap, '\0');
        const size_t r = ZSTD_decompressDCtx(d, out.data(), out.size(), data, size);
        ZSTD_freeDCtx(d);
        if (ZSTD_isError(r)) {
            return false;
        }
        out.resize(r);
        return true;
    }

    // An input stored twice is one copy more: the frame of x + x is not
    // larger than the frame of x by more than `slack`. The copy is one
    // match whose source the finder holds: at levels 13 to 19 the tree
    // holds every position of the window (measured: at most 1 % of |x| and
    // 45 bytes over |x| / 64, the second block's headers and tables), and on
    // noise at the levels whose stride starts at 1 (1 to 4, -1) the first 64
    // probes of a run step one byte, so a copy's first probes meet the
    // source's (measured: none of 300 copies of 1 KB to 300 KB missed).
    // Elsewhere no bound holds without the reference: on text of a few
    // letters one table's slot keeps the nearest repeat, not the copy (at
    // level 1 up to 0.46 of |x| over), and a stride starting above 1 misses
    // copies as libzstd's negative levels do (DESIGN 1173)
    // (window_log: the window the options drew, 0 the level's; the copy's
    // source |x| back, within the window)
    void twice_is_one_copy_more(const std::string& x, int level, size_t slack, uint8_t window_log) {
        std::string xx;
        {
            sgcl_fuzz::unmetered off;   // the harness's own input
            xx = x + x;
        }
        const zstd::options o {.level = level, .window_log = window_log};
        const exact once(zstd::compress(view(reinterpret_cast<const uint8_t*>(x.data()), x.size()), o));
        const exact both(zstd::compress(view(reinterpret_cast<const uint8_t*>(xx.data()), xx.size()), o));
        auto back = zstd::decompress(view(both.p, both.n));
        sgcl_fuzz::output(once.n + both.n + (back ? back->size() : 0));
        check(back && str(*back) == xx);
        check(both.n <= once.n + slack);
    }

    // Noise of 1 KB to 256 KB, its bytes and length drawn from the input's,
    // at most `most` bytes
    std::string noise_from(const uint8_t* p, size_t n, size_t most) {
        sgcl_fuzz::unmetered off;   // the harness's own input
        uint64_t h = 14695981039346656037ull;
        for (size_t i = 0; i < n; ++i) {
            h = (h ^ p[i]) * 1099511628211ull;
        }
        std::string s(std::min(most, 1024 + size_t(h % (255u << 10))), '\0');
        for (auto& c : s) {
            h ^= h << 13;
            h ^= h >> 7;
            h ^= h << 17;
            c = char(h);
        }
        return s;
    }

    // How many inputs became a table at an optimal level: printed at the
    // end, and a run of 1000 inputs or more that made none fails
    struct Tables {
        size_t inputs = 0, made = 0;
    };
    Tables tables;
    constexpr size_t ReachInputs = 1000;

    void report_tables() {
        std::fprintf(stderr, "zstd_fuzz: %zu inputs, %zu period tables at levels 16 to 22\n", tables.inputs, tables.made);
        if (tables.inputs >= ReachInputs && tables.made == 0) {
            __builtin_trap();
        }
    }

    // A table of records drawn from the bytes, at most 64 KiB, compressed at
    // level 16 + pick % 7 with the window and the checksum the options drew
    // and read back by the library and by libzstd
    void period_table(const uint8_t* p, size_t n, uint8_t pick, const zstd::options& drawn) {
        std::string t;
        {
            sgcl_fuzz::unmetered off;   // the harness's own input
            uint64_t h = 14695981039346656037ull;
            for (size_t i = 0; i < n; ++i) {
                h = (h ^ p[i]) * 1099511628211ull;
            }
            t = compress_test::PeriodTables(h).make();
            t.resize(std::min(t.size(), size_t(64) << 10));
        }
        ++tables.made;
        const zstd::options o {.level = 16 + pick % 7, .checksum = drawn.checksum, .window_log = drawn.window_log};
        const exact c(zstd::compress(view(reinterpret_cast<const uint8_t*>(t.data()), t.size()), o));
        auto back = zstd::decompress(view(c.p, c.n));
        sgcl_fuzz::output(c.n + (back ? back->size() : 0));
        check(back && str(*back) == t);
        std::string out;
        check(theirs(c.p, c.n, "", out) && out == t);
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    static const bool reported = std::atexit(report_tables) == 0;
    (void)reported;
    if (size == 0) {
        return 0;
    }
    const size_t step = 1 + data[size - 1] % 13;
    compress::limits l {Cap, MaxMemory};

    // as frames
    auto whole = zstd::decompress(view(data, size), l);
    sgcl_fuzz::output(whole ? whole->size() : 0);   // what the library produced (tests/fuzz/memory.h)
    {
        zstd::reader r(pieces {data, size, step}, l);
        std::byte buf[4096];
        std::string got;
        bool failed = false;
        for (;;) {
            auto n = r.read(span<std::byte>(buf, sizeof buf));
            if (!n) {
                failed = true;
                break;
            }
            if (*n == 0) {
                break;
            }
            got.append(reinterpret_cast<const char*>(buf), *n);
            sgcl_fuzz::output(*n);
            if (got.size() > Cap) {
                failed = true;
                break;
            }
        }
        // the stream holds the window, in memory none is made (quality-1
        // Q9): with the output within Cap, a too_large of the stream alone
        // is a window past MaxMemory
        const bool window_refused = failed && r.last_error() && r.last_error()->code() == compress::errc::too_large;
        if (whole && !window_refused) {
            check(!failed && got == str(*whole));
        } else if (!whole && whole.error().code() != compress::errc::too_large) {
            check(failed);
        }
    }
    // what libzstd decodes, the library decodes alike (a frame naming a
    // dictionary libzstd reads without one when no match reaches before
    // the data; the library asks for it; Huffman streams that end before
    // their symbols do, which libzstd's fast loop does not check and the
    // library refuses, and a match farther back than the frame's window,
    // which libzstd takes in memory: see zstd_decode_fuzz.cpp)
    std::string ref;
    const bool lenient = !whole && (whole.error().code() == compress::errc::dictionary_required ||
                                    whole.error().message().find("Huffman-coded literals that do not decode") != std::string::npos ||
                                    whole.error().message().find("farther back than the frame's window") != std::string::npos);
    if (theirs(data, size, "", ref) && !lenient) {
        check(whole && str(*whole) == ref);
    }

    // as data
    if (size >= 3) {
        // the negative levels at their limits too: -127 and -128, where the
        // old shift wrapped, then down to level::fastest; from -64 down the
        // stride grows by one a byte
        static const int levels[] = {1, 2, 3, 4, 5, 6, 7, 9, 12, 13, 15, 16, 17, 19, 22, -1, -5, -100, -127, -128, -129, -1024, -131072};
        const int level = levels[data[0] % std::size(levels)];
        const uint8_t flags = data[1];
        const uint8_t* p = data + 2;
        const size_t n = size - 2;
        std::string dict;
        if ((flags & 64) && n >= 8) {
            dict.assign(reinterpret_cast<const char*>(p), n / 3);
        }
        zstd::options o {.level = level, .checksum = bool(flags & 1), .content_size = bool(flags & 2)};
        if (flags & 4) {
            o.window_log = uint8_t(10 + (flags >> 3) % 8);
        } else if (level >= 20) {
            o.window_log = uint8_t(WindowLog);   // the writer's window of --ultra is past the limit
        }
        if (!dict.empty()) {
            // parsed from a buffer of its own size (tests/fuzz/input.h)
            const sgcl_fuzz::exact bytes(dict);
            o.dictionary = zstd::dictionary(bytes.bytes());
        }
        const std::string plain(reinterpret_cast<const char*>(p), n);
        const exact c(zstd::compress(view(p, n), o));
        auto back = zstd::decompress(view(c.p, c.n), o, l);
        sgcl_fuzz::output(c.n + (back ? back->size() : 0));
        check(back && str(*back) == plain);
        std::string out;
        check(theirs(c.p, c.n, dict, out) && out == plain);
        io::buffer sink;
        {
            zstd::writer w(sink, o);
            size_t at = 0;
            while (at < n) {
                size_t k = std::min(n - at, step * 97);
                check(bool(w.write(view(p + at, k))));
                at += k;
                if (flags & 32) {
                    check(bool(w.flush()));
                }
            }
            check(bool(w.close()));
        }
        const exact d(sink.data());
        auto streamed = zstd::decompress(view(d.p, d.n), o, l);
        sgcl_fuzz::output(d.n + (streamed ? streamed->size() : 0));
        check(streamed && str(*streamed) == plain);
        check(theirs(d.p, d.n, dict, out) && out == plain);
        ++tables.inputs;
        if (data[size - 1] % 16 == 0) {
            period_table(p, n, uint8_t(data[size - 1] >> 4), o);
        }
        if (flags & 128) {
            // the window the options drew, where the copy |x| back lies within
            // it (less than 2^window_log: RFC 8878, 3.1.1.4); else the level's
            const size_t window = o.window_log ? size_t(1) << o.window_log : 0;
            const uint8_t wl = window && n < window ? o.window_log : 0;
            if (level >= 13 && level <= 19 && n <= (512u << 10)) {
                twice_is_one_copy_more(plain, level, n / 32 + 256, wl);
            } else if ((level >= 1 && level <= 4) || level == -1) {
                const std::string x = noise_from(p, n, window ? window - 1 : SIZE_MAX);
                twice_is_one_copy_more(x, level, x.size() / 8 + 256, window ? o.window_log : 0);
            }
        }
    }
    return 0;
}
