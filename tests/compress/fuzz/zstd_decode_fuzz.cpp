//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The zstd decoder alone on any bytes (zstd_fuzz spends most of its time
// compressing; this one only reads frames, many more of them a second):
// decompress in memory and the reader fed in pieces of every size the last
// byte picks must agree, and what libzstd decodes, the library decodes too,
// to the same bytes, unless a frame's window (ZSTD_getFrameHeader) passes
// the 16 MiB the harness allows: libzstd's one-shot decoding does not hold
// its windowLogMax, the library refuses such a frame (too_large) and no
// other. The input is libFuzzer's own buffer, of exactly its size, which
// ASan guards. With the last byte's bit 6 set, the async-only mode
// (tests/compress/fuzz/async_source.h, DESIGN 835): the reader over a
// source with async_read alone, in the pieces the middle byte picks,
// against the reader over the same pieces through read: the same bytes,
// the same refusal.
//
//   SGCL_FUZZ_LIBS="-I/opt/homebrew/opt/zstd/include -L/opt/homebrew/opt/zstd/lib -lzstd" \
//       tests/fuzz/run.sh tests/compress/fuzz/zstd_decode_fuzz.cpp 300
#include <sgcl/compress/compress.h>
#include <tests/compress/fuzz/async_source.h>
#include <tests/fuzz/memory.h>

#define ZSTD_STATIC_LINKING_ONLY   // ZSTD_getFrameHeader
#include <zstd.h>

#include <cstring>
#include <string>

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

    constexpr size_t Cap = size_t(1) << 22;
    constexpr unsigned WindowLog = 24;
    // the memory a frame of that window takes: twice the window and a block
    // (a stream's buffer, held against max_memory whole; in memory no
    // window is made, quality-1 Q9), and room for a dictionary
    constexpr uint64_t MaxMemory = (uint64_t(2) << WindowLog) + (uint64_t(4) << 20);

    // Whether a frame of the input declares a window past 2^WindowLog
    // (libzstd's reading of each frame's header, frame after frame while
    // their sizes can be found)
    bool window_past_limit(const uint8_t* data, size_t size) {
        sgcl_fuzz::unmetered off;
        size_t at = 0;
        while (at < size) {
            ZSTD_FrameHeader h;
            if (ZSTD_getFrameHeader(&h, data + at, size - at) != 0) {
                return false;
            }
            if (h.frameType == ZSTD_frame && h.windowSize > (uint64_t(1) << WindowLog)) {
                return true;
            }
            const size_t n = ZSTD_findFrameCompressedSize(data + at, size - at);
            if (ZSTD_isError(n) || n == 0) {
                return false;
            }
            at += n;
        }
        return false;
    }

    // Whether a block of the input is larger than its frame's
    // Block_Maximum_Size (RFC 8878 3.1.1.2.3: the smaller of the window and
    // 128 KiB, for the bytes a block makes, an RLE block's repeats too):
    // the library refuses such a frame, libzstd (1.5.7) decodes an RLE
    // block past it (seeds/zstd_decode/regression_rle_past_block_maximum:
    // 1831281 repeats under a window of 576 MiB). The frames are found by
    // libzstd's reading of their headers and sizes, the blocks walked here
    bool block_past_maximum(const uint8_t* data, size_t size) {
        sgcl_fuzz::unmetered off;
        size_t at = 0;
        while (at < size) {
            ZSTD_FrameHeader h;
            if (ZSTD_getFrameHeader(&h, data + at, size - at) != 0) {
                return false;
            }
            const size_t n = ZSTD_findFrameCompressedSize(data + at, size - at);
            if (ZSTD_isError(n) || n == 0) {
                return false;
            }
            if (h.frameType == ZSTD_frame) {
                size_t b = at + h.headerSize;
                for (;;) {
                    if (b > size || size - b < 3) {
                        return false;
                    }
                    const uint32_t bh = uint32_t(data[b]) | uint32_t(data[b + 1]) << 8 | uint32_t(data[b + 2]) << 16;
                    const size_t bytes = bh >> 3;
                    if (bytes > h.blockSizeMax) {
                        return true;
                    }
                    b += 3 + (((bh >> 1) & 3) == 1 ? 1 : bytes);
                    if (bh & 1) {
                        break;
                    }
                }
            }
            at += n;
        }
        return false;
    }

    std::string str(const vector<std::byte>& v) {
        return std::string(reinterpret_cast<const char*>(v.data()), v.size());
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size == 0) {
        return 0;
    }
    const size_t step = 1 + data[size - 1] % 13 * 997 % 4099;
    compress::limits l {Cap, MaxMemory};
    auto whole = zstd::decompress(span<const std::byte>(reinterpret_cast<const std::byte*>(data), size), l);
    sgcl_fuzz::output(whole ? whole->size() : 0);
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
            if (got.size() > Cap) {
                failed = true;
                break;
            }
        }
        sgcl_fuzz::output(got.size());
        // the stream holds the window, in memory none is made: a frame whose
        // window passes the limit is too_large for the stream alone
        const bool window_refused = failed && r.last_error() && r.last_error()->code() == compress::errc::too_large && window_past_limit(data, size);
        if (whole && !window_refused) {
            check(!failed && got == str(*whole));
        } else if (!whole && whole.error().code() != compress::errc::too_large) {
            check(failed);
        }
    }
    // the waited refill of a reader over a source with async_read alone
    // changes nothing the reader gives
    if (data[size - 1] & 0x40) {
        const size_t s = compress_fuzz::async_step(data[size / 2], size);
        compress_fuzz::sync_equals_async(data, size, s, Cap + 1, [&](const io::reader& src) { return zstd::reader(src, l); });
    }
    // what libzstd decodes, the library decodes alike; but a frame naming a
    // dictionary, which libzstd reads without one, Huffman streams that
    // end before their symbols do: libzstd's fast loop over four streams
    // never checks that each was read to its start and no further (it reads
    // zeros past it), the library refuses them (seeds/zstd_decode/
    // regression_huffman_past_start: the first stream read 6 bits past its
    // start), and a match farther back than the frame's window, which
    // libzstd takes in memory where it still holds the bytes and the
    // library refuses in memory and in a stream alike (audit compress-b 10,
    // seeds/zstd_decode/match_past_window), and a block past its frame's
    // Block_Maximum_Size, which libzstd decodes when it is an RLE block and
    // the library refuses as RFC 8878 says (block_past_maximum)
    // (libzstd's context and the harness's buffer of Cap are not the
    // library's memory: tests/fuzz/memory.h)
    std::string ref;
    size_t r;
    {
        sgcl_fuzz::unmetered off;
        ZSTD_DCtx* d = ZSTD_createDCtx();
        ZSTD_DCtx_setParameter(d, ZSTD_d_windowLogMax, int(WindowLog));
        ref.assign(Cap, '\0');
        r = ZSTD_decompressDCtx(d, ref.data(), ref.size(), data, size);
        ZSTD_freeDCtx(d);
    }
    // A frame whose window passes 2^WindowLog is decoded in memory as
    // libzstd's one-shot decoding writes it into the output, without
    // windowLogMax (quality-1 Q9; a frame of zstd --ultra -22 from a pipe
    // declares 128 MiB: seeds/zstd_decode/large-two-frames). Any too_large
    // where libzstd decodes within Cap is a difference.
    const bool lenient = !whole && (whole.error().code() == compress::errc::dictionary_required ||
                                    whole.error().message().find("Huffman-coded literals that do not decode") != std::string::npos ||
                                    whole.error().message().find("farther back than the frame's window") != std::string::npos ||
                                    (whole.error().message().find("a block larger than the frame allows") != std::string::npos && block_past_maximum(data, size)));
    if (!ZSTD_isError(r) && !lenient) {
        ref.resize(r);
        check(whole && str(*whole) == ref);
    }
    return 0;
}
