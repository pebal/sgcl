//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/compress/detail/stream.h>
#include <sgcl/compress/error.h>
#include <sgcl/compress/limits.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/vector.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace sgcl::inline v1::compress::detail {
    // The header of a 7z archive (7zFormat.txt of the LZMA SDK). The
    // signature header (32 bytes: the magic, the version, a CRC-32 and the
    // place, size and CRC-32 of the header) at the start; the header at the
    // end, plain (kHeader) or itself packed (kEncodedHeader: the streams of
    // a folder whose output is the plain header). The header describes the
    // packed streams, the folders — each a graph of coders joined by bind
    // pairs, fed by some of the packed streams, whose output is split into
    // the files' data (substreams) — and the files: names in UTF-16LE,
    // which have no stream (directories, empty files, anti-items), times,
    // attributes. Every count is checked against the bytes left before
    // anything of its size is made. The internal tables are plain memory.
    namespace sevenzip_format {
        constexpr uint8_t Signature[6] = {'7', 'z', 0xBC, 0xAF, 0x27, 0x1C};
        constexpr size_t SignatureSize = 32;
        constexpr uint32_t MaxCoders = 32;
        constexpr uint32_t MaxStreams = 64;

        enum Id : uint8_t {
            kEnd = 0x00, kHeader = 0x01, kArchiveProperties = 0x02, kAdditionalStreamsInfo = 0x03, kMainStreamsInfo = 0x04,
            kFilesInfo = 0x05, kPackInfo = 0x06, kUnpackInfo = 0x07, kSubStreamsInfo = 0x08, kSize = 0x09, kCRC = 0x0A,
            kFolder = 0x0B, kCodersUnpackSize = 0x0C, kNumUnpackStream = 0x0D, kEmptyStream = 0x0E, kEmptyFile = 0x0F,
            kAnti = 0x10, kName = 0x11, kCTime = 0x12, kATime = 0x13, kMTime = 0x14, kWinAttributes = 0x15, kComment = 0x16,
            kEncodedHeader = 0x17, kStartPos = 0x18, kDummy = 0x19
        };

        // The methods, as their IDs read big-endian
        constexpr uint64_t Copy = 0x00;
        constexpr uint64_t Delta = 0x03;
        constexpr uint64_t Arm64 = 0x0A;
        constexpr uint64_t Riscv = 0x0B;
        constexpr uint64_t Lzma2 = 0x21;
        constexpr uint64_t Lzma = 0x030101;
        constexpr uint64_t X86 = 0x03030103;
        constexpr uint64_t Bcj2 = 0x0303011B;
        constexpr uint64_t PowerPC = 0x03030205;
        constexpr uint64_t Ia64 = 0x03030401;
        constexpr uint64_t Arm = 0x03030501;
        constexpr uint64_t ArmThumb = 0x03030701;
        constexpr uint64_t Sparc = 0x03030805;
        constexpr uint64_t Ppmd = 0x030401;
        constexpr uint64_t Deflate = 0x040108;
        constexpr uint64_t Deflate64 = 0x040109;
        constexpr uint64_t Bzip2 = 0x040202;
        constexpr uint64_t Aes = 0x06F10701;

        // The header's records: managed (DESIGN 885), as the archive's state
        // that keeps them is; parsed on the stack or in a frame
        struct Coder {
            uint64_t method = 0;
            vector<uint8_t> props;
            uint32_t inputs = 1;       // packed-side streams (BCJ2: 4); one output always
            uint32_t first_input = 0;  // the folder's index of its first input
        };

        struct Folder {
            vector<Coder> coders;
            vector<std::pair<uint32_t, uint32_t>> binds;   // (input, coder whose output feeds it)
            vector<uint32_t> packed;                        // inputs fed by packed streams, in the order of the streams
            vector<uint64_t> sizes;                         // each coder's output
            uint32_t main = 0;                                   // the coder whose output is the folder's
            uint32_t inputs = 0;
            bool has_crc = false;
            uint32_t crc = 0;
            size_t first_pack = 0;                               // its first packed stream
            uint64_t substreams = 1;

            SGCL_INLINE_HOT uint64_t size() const noexcept {
                return sizes[main];
            }

            SGCL_API bool encrypted() const noexcept;
        };

        struct Streams {
            uint64_t pack_pos = 0;
            vector<uint64_t> pack_sizes;
            vector<uint64_t> pack_offsets;   // from the archive's start
            vector<Folder> folders;
            vector<uint64_t> sub_sizes;      // every substream, folder after folder
            vector<uint8_t> sub_has_crc;
            vector<uint32_t> sub_crc;
        };

        struct File {
            std::u16string name;
            bool empty_stream = false;
            bool empty_file = false;
            bool anti = false;
            bool has_attributes = false;
            uint32_t attributes = 0;
            bool has_time[3] = {false, false, false};   // created, accessed, modified
            uint64_t time[3] = {0, 0, 0};                // FILETIME
        };

        // A reader of a header's bytes that stops at the first fault
        class HeaderReader {
        public:
            SGCL_INLINE_HOT HeaderReader(const uint8_t* p, size_t n, uint64_t origin, const limits& l) noexcept
            : _p(p), _n(n), _origin(origin), _limits(l) {
            }

            SGCL_INLINE_HOT const optional<error>& failure() const noexcept {
                return _error;
            }

            SGCL_INLINE_HOT size_t at() const noexcept {
                return _at;
            }

            SGCL_INLINE_HOT size_t left() const noexcept {
                return _n - _at;
            }

            SGCL_API bool fail(errc code, const char* text) noexcept;

            SGCL_INLINE_HOT bool byte(uint8_t& v) noexcept {
                if (_at >= _n) {
                    return fail(errc::corrupt, "7z: the header ends early");
                }
                v = _p[_at++];
                return true;
            }

            // A number: the leading 1 bits of its first byte count the
            // bytes after it (little-endian), the rest of it is the top
            SGCL_API bool number(uint64_t& v) noexcept;

            // A count of things of at least `each` bytes: no more than the header can hold
            SGCL_INLINE_HOT bool count(uint64_t& v, size_t each, uint64_t max) noexcept {
                if (!number(v)) {
                    return false;
                }
                if (v > max || (each && v > left() / each)) {
                    return fail(errc::corrupt, "7z: a count past what the header holds");
                }
                return true;
            }

            SGCL_INLINE_HOT bool u32(uint32_t& v) noexcept {
                if (left() < 4) {
                    return fail(errc::corrupt, "7z: the header ends early");
                }
                v = le32(_p + _at);
                _at += 4;
                return true;
            }

            SGCL_INLINE_HOT bool u64(uint64_t& v) noexcept {
                uint32_t a, b;
                if (!u32(a) || !u32(b)) {
                    return false;
                }
                v = uint64_t(a) | uint64_t(b) << 32;
                return true;
            }

            SGCL_INLINE_HOT bool skip(uint64_t n) noexcept {
                if (n > left()) {
                    return fail(errc::corrupt, "7z: the header ends early");
                }
                _at += size_t(n);
                return true;
            }

            SGCL_INLINE_HOT bool expect(uint8_t id) noexcept {
                uint8_t b;
                if (!byte(b)) {
                    return false;
                }
                return b == id || fail(errc::corrupt, "7z: an unexpected property in the header");
            }

            // n bits, the first in the top bit of the first byte
            SGCL_API bool bits(size_t n, std::vector<uint8_t>& out) noexcept;

            // A byte saying all are there, or a vector of which are
            SGCL_INLINE_HOT bool defined(size_t n, std::vector<uint8_t>& out) noexcept {
                uint8_t all;
                if (!byte(all)) {
                    return false;
                }
                if (all) {
                    out.assign(n, 1);
                    return true;
                }
                return bits(n, out);
            }

            SGCL_API bool digests(size_t n, std::vector<uint8_t>& has, std::vector<uint32_t>& crc) noexcept;

            SGCL_API bool streams(Streams& s) noexcept;

            SGCL_API bool files(const Streams& s, std::vector<File>& files) noexcept;

        private:
            SGCL_API bool _pack_info(Streams& s) noexcept;

            SGCL_API bool _folder(Folder& f) noexcept;

            SGCL_API bool _unpack_info(Streams& s) noexcept;

            // One substream per folder, the folder's size and CRC
            SGCL_API void _default_substreams(Streams& s) noexcept;

            SGCL_API bool _substreams(Streams& s) noexcept;

            // Every folder's first packed stream, and where each stream lies
            SGCL_API bool _assign_packs(Streams& s) noexcept;

            SGCL_API bool _names(std::vector<File>& files, size_t end) noexcept;

            const uint8_t* _p;
            size_t _n;
            size_t _at = 0;
            uint64_t _origin;
            limits _limits;
            optional<error> _error;
        };

        // UTF-16LE to UTF-8; nullopt for a surrogate without its pair
        SGCL_API optional<std::string> utf16_to_utf8(const std::u16string& s) noexcept;
    }
}
