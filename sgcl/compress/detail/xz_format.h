//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/compress/detail/bcj.h>
#include <sgcl/compress/detail/stream.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/crypto/sha256.h>
#include <sgcl/hash/crc32.h>
#include <sgcl/hash/crc64.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace sgcl::inline v1::compress::detail {
    // The .xz container (xz-file-format 1.2): a stream is a header of 12
    // bytes (the magic, the flags naming the check, their CRC-32), blocks,
    // an index of the blocks' sizes, and a footer of 12 bytes (a CRC-32,
    // the index's size, the flags again, "YZ"); streams may follow one
    // another with zero bytes between them in fours. A block is a header
    // (its size in the first byte, the sizes of the block when known, up
    // to four filters with their properties, zeros, a CRC-32), the data
    // the filters make (LZMA2 last), zeros to a multiple of four, and the
    // check of the data decompressed.
    namespace xz_format {
        constexpr uint8_t Magic[6] = {0xFD, '7', 'z', 'X', 'Z', 0x00};
        constexpr size_t StreamHeaderSize = 12;
        constexpr size_t BlockHeaderMax = 1024;
        constexpr uint64_t VliMax = (uint64_t(1) << 63) - 1;
        constexpr uint64_t FilterDelta = 0x03;
        constexpr uint64_t FilterX86 = 0x04;
        constexpr uint64_t FilterRiscv = 0x0B;
        constexpr uint64_t FilterLzma2 = 0x21;

        // The bytes of a check type's field (the types without a check
        // defined still have a size, so that a reader can skip them)
        SGCL_API size_t check_size(uint8_t type) noexcept;

        SGCL_INLINE_HOT bool check_supported(uint8_t type) noexcept {
            return type == 0 || type == 1 || type == 4 || type == 10;
        }

        SGCL_INLINE_HOT uint32_t crc32(const uint8_t* p, size_t n) noexcept {
            return hash::crc32::of(span<const byte>(reinterpret_cast<const byte*>(p), n));
        }

        // A variable-length integer: 7 bits a byte, least significant first,
        // at most 9 bytes, the last not 0 unless it is the only one. The
        // bytes it took, 0 when it needs more than there are, -1 when invalid.
        SGCL_API int read_vli(const uint8_t* p, size_t n, uint64_t& v) noexcept;

        SGCL_API void put_vli(std::vector<uint8_t>& out, uint64_t v) noexcept;

        SGCL_INLINE_HOT void put_le64(std::vector<uint8_t>& out, uint64_t v) noexcept {
            put_le32(out, uint32_t(v));
            put_le32(out, uint32_t(v >> 32));
        }

        // The check of a block, over its data decompressed
        class Check {
        public:
            SGCL_INLINE_HOT void reset(uint8_t type) noexcept {
                _type = type;
                _crc32 = hash::crc32();
                _crc64 = hash::crc64();
                _sha256 = crypto::sha256();
            }

            SGCL_INLINE_HOT uint8_t type() const noexcept {
                return _type;
            }

            SGCL_API void update(const uint8_t* p, size_t n) noexcept;

            // The field as the format stores it (CRCs little-endian)
            SGCL_API void value(uint8_t* out) const noexcept;

        private:
            uint8_t _type = 0;
            hash::crc32 _crc32;
            hash::crc64 _crc64;
            crypto::sha256 _sha256;
        };

        struct Filter {
            uint64_t id = 0;
            uint32_t value = 0;   // LZMA2: the dictionary; Delta: the distance; BCJ: the start offset
        };

        struct BlockHeader {
            size_t size = 0;                    // the header's bytes
            uint64_t compressed = UINT64_MAX;   // when the header gives them
            uint64_t uncompressed = UINT64_MAX;
            Filter filters[4];
            size_t count = 0;
        };

        // The simple filter of an ID (BCJ or Delta)
        SGCL_API bool simple_kind(uint64_t id, SimpleKind& k) noexcept;

        // A block header from p[0, n): Parsed::more when it needs the rest
        SGCL_API Parsed parse_block_header(const uint8_t* p, size_t n, BlockHeader& h) noexcept;

        // The decoding stages of a block's filters (before LZMA2, last first)
        SGCL_API void decoding_chain(const BlockHeader& h, FilterChain& chain) noexcept;

        SGCL_INLINE_HOT void stream_header(std::vector<uint8_t>& out, uint8_t check) noexcept {
            out.insert(out.end(), Magic, Magic + 6);
            uint8_t flags[2] = {0, check};
            out.insert(out.end(), flags, flags + 2);
            put_le32(out, crc32(flags, 2));
        }

        // A header of the filters given (IDs and one-byte properties or
        // none), with the sizes when known
        SGCL_API void block_header(std::vector<uint8_t>& out, const Filter* filters, size_t count, uint64_t compressed, uint64_t uncompressed) noexcept;

        struct Record {
            uint64_t unpadded;
            uint64_t uncompressed;
        };

        // The index and the footer of a stream of these blocks
        SGCL_API void index_and_footer(std::vector<uint8_t>& out, const std::vector<Record>& records, uint8_t check) noexcept;

        // The stream flags of a header (p: its 12 bytes): the check type
        SGCL_API Parsed parse_stream_header(const uint8_t* p, size_t n, uint8_t& check) noexcept;

        // The footer (its 12 bytes), against the index's size and the header's flags
        SGCL_API Parsed parse_footer(const uint8_t* p, size_t n, uint64_t index_size, uint8_t check) noexcept;

        // An index read a piece at a time, against the blocks decoded
        class IndexReader {
        public:
            SGCL_API void start() noexcept;

            SGCL_INLINE_HOT uint64_t size() const noexcept {
                return _size;
            }

            // Takes what it can of p[0, n) into used; ok when the index is whole
            SGCL_API Parsed step(const uint8_t* p, size_t n, span<const Record> blocks, size_t& used) noexcept;

        private:
            int _phase = 0;
            uint64_t _records = 0;
            uint64_t _next = 0;
            uint64_t _size = 0;
            hash::crc32 _crc;
        };
    }
}
