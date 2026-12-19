//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/compress/detail/codec_stream.h>
#include <sgcl/compress/detail/deflate.h>   // IWYU pragma: keep (append_bytes(std::vector<uint8_t>&, ...): the template's call over its output type finds it only where it is visible at the definition)
#include <sgcl/compress/detail/lz4_block.h>
#include <sgcl/compress/error.h>
#include <sgcl/compress/limits.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/vector.h>
#include <sgcl/hash/crc32.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <memory>

// Snappy (format_description.txt and framing_format.txt of google/snappy).
//
// The block: the length of the data as a varint, then elements, each a tag
// byte whose low two bits say what follows:
//   00 a literal of up to 60 bytes (the length less one in the high six
//      bits), or longer: 60..63 say that one to four bytes of the length
//      less one follow, little-endian;
//   01 a copy of 4..11 bytes (three bits) from an offset of 11 bits, its
//      high three in the tag, its low eight in the next byte;
//   10 a copy of 1..64 bytes from an offset of 16 bits;
//   11 a copy of 1..64 bytes from an offset of 32 bits.
// The compressor cuts the data into fragments of 64 KB and compresses each
// on its own, with a table of 4-byte prefixes per fragment, so its offsets
// fit 16 bits; a match longer than 64 bytes is several copies.
//
// The framing: chunks of a type byte, a 3-byte length and the body. The
// stream identifier (0xFF, "sNaPpY") comes first and may come again; a
// compressed chunk (0x00) and an uncompressed one (0x01) hold the masked
// CRC-32C of the data they make (the CRC rotated right by 15 bits plus
// 0xA282EAD8) and up to 64 KB of it; 0xFE is padding, 0x80..0xFD are
// skipped, 0x02..0x7F may not be skipped.
namespace sgcl::inline v1::compress::detail {
    inline constexpr size_t SnappyFragment = 65536;
    inline constexpr size_t SnappyOutSlack = Lz4OutSlack;
    inline constexpr uint64_t SnappyMaxRatio = 22;   // the most a byte of a block makes: a copy of 3 bytes makes 64
    inline constexpr uint8_t SnappyIdentifier[10] = {0xFF, 0x06, 0x00, 0x00, 's', 'N', 'a', 'P', 'p', 'Y'};

    // The most a block of n bytes compresses to
    SGCL_INLINE_HOT constexpr size_t snappy_bound(size_t n) noexcept {
        return 32 + n + n / 6;
    }

    SGCL_INLINE_HOT uint32_t snappy_mask(uint32_t crc) noexcept {
        return ((crc >> 15) | (crc << 17)) + 0xA282EAD8u;
    }

    SGCL_INLINE_HOT uint32_t snappy_crc(const uint8_t* p, size_t n) noexcept {
        hash::crc32c c;
        c.update(span<const byte>(reinterpret_cast<const byte*>(p), n));
        return snappy_mask(c.value());
    }

    // The varint at p (at most 5 bytes, a value below 2^32): its bytes, 0
    // when cut short or too long
    SGCL_INLINE_HOT size_t snappy_varint(const uint8_t* p, size_t n, uint64_t& value) noexcept {
        value = 0;
        for (size_t i = 0; i < 5 && i < n; ++i) {
            value |= uint64_t(p[i] & 0x7F) << (7 * i);
            if (!(p[i] & 0x80)) {
                return value >> 32 ? 0 : i + 1;
            }
        }
        return 0;
    }

    SGCL_INLINE_HOT uint8_t* snappy_put_varint(uint8_t* op, uint64_t v) noexcept {
        while (v >= 0x80) {
            *op++ = uint8_t(v | 0x80);
            v >>= 7;
        }
        *op++ = uint8_t(v);
        return op;
    }

    // A literal: its tag, its length bytes, its bytes (8 at a time when
    // more of the input follows it, which `wide` says)
    SGCL_INLINE_HOT uint8_t* snappy_put_literal(uint8_t* op, const uint8_t* p, size_t n, bool wide) noexcept {
        const size_t m = n - 1;
        if (m < 60) {
            *op++ = uint8_t(m << 2);
        } else {
            const int bytes = m < (1u << 8) ? 1 : m < (1u << 16) ? 2 : m < (1u << 24) ? 3 : 4;
            *op++ = uint8_t((59 + bytes) << 2);
            for (int i = 0; i < bytes; ++i) {
                *op++ = uint8_t(m >> (8 * i));
            }
        }
        if (wide && n <= 16) {
            lz4_copy16(op, p);   // the input has 16 bytes here, and the output its bound's room
        } else {
            sgcl::detail::copy_bytes(op, p, n);
        }
        return op + n;
    }

    // A match of n bytes at the offset: copies of up to 64 bytes, the last
    // at least 4 (a 1-byte offset where it fits)
    SGCL_INLINE_HOT uint8_t* snappy_put_copy(uint8_t* op, size_t offset, size_t n) noexcept {
        while (n >= 68) {
            op[0] = uint8_t(((64 - 1) << 2) | 2);
            op[1] = uint8_t(offset);
            op[2] = uint8_t(offset >> 8);
            op += 3;
            n -= 64;
        }
        if (n > 64) {
            op[0] = uint8_t(((60 - 1) << 2) | 2);
            op[1] = uint8_t(offset);
            op[2] = uint8_t(offset >> 8);
            op += 3;
            n -= 60;
        }
        if (n < 12 && offset < 2048) {
            op[0] = uint8_t(1 | ((n - 4) << 2) | ((offset >> 8) << 5));
            op[1] = uint8_t(offset);
            return op + 2;
        }
        op[0] = uint8_t(((n - 1) << 2) | 2);
        op[1] = uint8_t(offset);
        op[2] = uint8_t(offset >> 8);
        return op + 3;
    }

    SGCL_INLINE_HOT uint32_t snappy_hash(uint32_t v, unsigned shift) noexcept {
        return (v * 0x1E35A7BDu) >> shift;
    }

    // The compressor: a table of positions per fragment, cleared for each
    class SnappyCompressor {
    public:
        static constexpr unsigned MaxTableBits = 14;

        SnappyCompressor() noexcept
        : _table(new uint16_t[size_t(1) << MaxTableBits]) {
        }

        // The whole block: the varint, then every fragment; dst has
        // snappy_bound(n) bytes and returns past what was written
        SGCL_API uint8_t* compress(const uint8_t* p, size_t n, uint8_t* dst) noexcept;

        // The plain memory the table holds
        SGCL_INLINE_HOT static constexpr size_t held_bytes() noexcept {
            return (size_t(1) << MaxTableBits) * sizeof(uint16_t);
        }

    private:
        SGCL_API uint8_t* _fragment(const uint8_t* src, size_t n, uint8_t* op) noexcept;

        std::unique_ptr<uint16_t[]> _table;
    };

    // The compressor of a whole call, lent by the thread (no allocation for
    // a small block); a call made while it is out gets one of its own
    class LentSnappy {
    public:
        SGCL_API LentSnappy() noexcept;

        LentSnappy(const LentSnappy&) = delete;
        LentSnappy& operator=(const LentSnappy&) = delete;

        SGCL_INLINE_HOT ~LentSnappy() {
            if (_kept_by) {
                _kept_by->lent = false;
            }
        }

        SGCL_INLINE_HOT SnappyCompressor* operator->() const noexcept {
            return _c;
        }

    private:
        struct Kept {
            std::unique_ptr<SnappyCompressor> compressor;
            bool lent = false;
        };

        SGCL_API static Kept& _kept() noexcept;

        SnappyCompressor* _c = nullptr;
        std::unique_ptr<SnappyCompressor> _own;
        Kept* _kept_by = nullptr;
    };

    enum class SnappyDecoded : uint8_t {
        ok,
        truncated,   // the elements end inside one
        overflow,    // more data than the length says
        offset,      // a copy of offset 0, or before the start
        short_data   // less data than the length says
    };

    struct SnappyDecodeResult {
        SnappyDecoded status;
        size_t at;   // the byte of the elements where it failed
    };

    // Decodes the elements [src, src + n) into exactly `length` bytes at dst,
    // which has SnappyOutSlack bytes of room past them
    SGCL_API SnappyDecodeResult snappy_decode(const uint8_t* src, size_t n, uint8_t* dst, size_t length) noexcept;

    SGCL_INLINE_HOT const char* snappy_why(SnappyDecoded d) noexcept {
        switch (d) {
            case SnappyDecoded::truncated: return "snappy: an element cut short";
            case SnappyDecoded::overflow: return "snappy: more data than the block's length";
            case SnappyDecoded::offset: return "snappy: a copy before the start of the data";
            case SnappyDecoded::short_data: return "snappy: less data than the block's length";
            case SnappyDecoded::ok: break;
        }
        return "snappy: corrupt data";
    }

    // A whole block in memory: its length checked against the limit before
    // anything is made
    SGCL_API expected<vector<byte>, error> snappy_decompress_block(const uint8_t* p, size_t n, const limits& l) noexcept;

    // A chunk of the framing format out: compressed, or as it is when that
    // saves less than an eighth
    template<class Out>
    void snappy_put_chunk(Out& out, SnappyCompressor& c, uint8_t* scratch, const uint8_t* p, size_t n) noexcept {
        const uint32_t crc = snappy_crc(p, n);
        uint8_t* const body = scratch + 8;
        const size_t size = size_t(c.compress(p, n, body) - body);
        const bool stored = size >= n - n / 8;
        const size_t len = (stored ? n : size) + 4;
        scratch[0] = stored ? 0x01 : 0x00;
        scratch[1] = uint8_t(len);
        scratch[2] = uint8_t(len >> 8);
        scratch[3] = uint8_t(len >> 16);
        scratch[4] = uint8_t(crc);
        scratch[5] = uint8_t(crc >> 8);
        scratch[6] = uint8_t(crc >> 16);
        scratch[7] = uint8_t(crc >> 24);
        if (stored) {
            append_bytes(out, scratch, 8);
            append_bytes(out, p, n);
        } else {
            append_bytes(out, scratch, 8 + size);
        }
    }

    // A whole compress of the framing format in memory
    template<class Out>
    void snappy_compress_framed(Out& out, const uint8_t* p, size_t n) noexcept {
        append_bytes(out, SnappyIdentifier, sizeof SnappyIdentifier);
        LentSnappy c;
        std::unique_ptr<uint8_t[]> scratch(new uint8_t[8 + snappy_bound(SnappyFragment) + SnappyOutSlack]);
        for (size_t at = 0; at < n; at += SnappyFragment) {
            snappy_put_chunk(out, *c.operator->(), scratch.get(), p + at, std::min(SnappyFragment, n - at));
        }
    }

    // The framing format's writer: what is written gathers in a chunk of
    // 64 KB, which goes out when full, at a flush and at the close
    class SnappyFramedEncoder {
    public:
        static constexpr const char* name = "snappy";

        template<class O>
        explicit SnappyFramedEncoder(const O&) noexcept
        : _data(new uint8_t[SnappyFragment])
        , _scratch(new uint8_t[8 + snappy_bound(SnappyFragment) + SnappyOutSlack]) {
        }

        SGCL_INLINE_HOT const char* setup_error() const noexcept {
            return nullptr;
        }

        template<class Out>
        void start(Out& out) noexcept {
            append_bytes(out, SnappyIdentifier, sizeof SnappyIdentifier);
        }

        template<class Out>
        void write(const uint8_t* p, size_t n, Out& out) noexcept {
            while (n) {
                const size_t k = std::min(n, SnappyFragment - _fill);
                sgcl::detail::copy_bytes(_data.get() + _fill, p, k);
                _fill += k;
                p += k;
                n -= k;
                if (_fill == SnappyFragment) {
                    flush(out);
                }
            }
        }

        template<class Out>
        void flush(Out& out) noexcept {
            if (_fill) {
                snappy_put_chunk(out, _c, _scratch.get(), _data.get(), _fill);
                _fill = 0;
            }
        }

        template<class Out>
        void finish(Out& out) noexcept {
            flush(out);
        }

        SGCL_API void reset() noexcept;

        // The plain memory the encoder holds besides its object: the
        // compressor's table, a fragment's data and its compressed room
        SGCL_INLINE_HOT size_t held_bytes() const noexcept {
            return SnappyCompressor::held_bytes() + SnappyFragment + 8 + snappy_bound(SnappyFragment) + SnappyOutSlack;
        }

    private:
        SnappyCompressor _c;
        std::unique_ptr<uint8_t[]> _data;
        std::unique_ptr<uint8_t[]> _scratch;
        size_t _fill = 0;
    };

    // One chunk read: what it is and what to do (the framing's rules)
    enum class SnappyChunk : uint8_t {
        identifier,
        compressed,
        uncompressed,
        skip,
        bad
    };

    SGCL_INLINE_HOT SnappyChunk snappy_chunk_kind(uint8_t type) noexcept {
        if (type == 0xFF) {
            return SnappyChunk::identifier;
        }
        if (type == 0x00) {
            return SnappyChunk::compressed;
        }
        if (type == 0x01) {
            return SnappyChunk::uncompressed;
        }
        if (type >= 0x80) {
            return SnappyChunk::skip;   // 0x80..0xFD skippable, 0xFE padding
        }
        return SnappyChunk::bad;        // 0x02..0x7F: reserved, not to be skipped
    }

    // A chunk's body checked and decoded into dst (64 KB and the slack):
    // the bytes made, or the failure's code and words
    struct SnappyChunkResult {
        size_t made = 0;
        errc code = errc::corrupt;
        const char* text = nullptr;
        size_t at = 0;   // within the body
    };

    SGCL_API SnappyChunkResult snappy_chunk(SnappyChunk kind, const uint8_t* body, size_t len, uint8_t* dst) noexcept;

    // A whole decompress of the framing format in memory
    SGCL_API expected<vector<byte>, error> snappy_decompress_framed(const uint8_t* p, size_t n, const limits& l) noexcept;

    // The framing format's streaming decoder: a chunk gathered whole (its
    // length at most 16 MB, the body of a compressed one at most what 64 KB
    // compresses to), decoded into a window of 64 KB and handed out
    class SnappyFramedDecoder {
    public:
        static constexpr const char* name = "snappy";

        errc error = errc::corrupt;
        const char* error_text = nullptr;

        template<class O>
        SnappyFramedDecoder(const O&, const limits&) noexcept
        : _window(new uint8_t[SnappyFragment + SnappyOutSlack])
        , _body(new uint8_t[snappy_bound(SnappyFragment) + 16]) {
            reset();
        }

        SGCL_API void reset() noexcept;

        SGCL_INLINE_HOT uint64_t offset() const noexcept {
            return _taken;
        }

        // The plain memory the decoder holds besides its object: a
        // fragment's window and a chunk's body
        SGCL_INLINE_HOT size_t held_bytes() const noexcept {
            return SnappyFragment + SnappyOutSlack + snappy_bound(SnappyFragment) + 16;
        }

        SGCL_API CodecStatus decode(const uint8_t*& in, const uint8_t* end, bool final, uint8_t* out, size_t& pos, size_t cap) noexcept;

    private:
        SGCL_INLINE_HOT CodecStatus _more(bool final, const char* text) noexcept {
            if (final) {
                return _fail(errc::unexpected_end, text);
            }
            return CodecStatus::need_input;
        }

        SGCL_API CodecStatus _fail(errc code, const char* text) noexcept;

        std::unique_ptr<uint8_t[]> _window;
        std::unique_ptr<uint8_t[]> _body;
        uint8_t _head[4];
        size_t _have = 0;
        bool _started = false;
        bool _in_chunk = false;
        SnappyChunk _kind = SnappyChunk::bad;
        size_t _len = 0;
        size_t _body_have = 0;
        uint64_t _skip = 0;
        uint64_t _taken = 0;
        uint64_t _chunk_at = 0;
        size_t _out_begin = 0;
        size_t _out_end = 0;
    };
}
