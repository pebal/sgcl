//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/compress/detail/bcj.h>
#include <sgcl/compress/detail/bzip2_encode.h>
#include <sgcl/compress/detail/deflate.h>
#include <sgcl/compress/detail/lzma2.h>
#include <sgcl/compress/detail/lzma_encoder.h>
#include <sgcl/compress/detail/ppmd7.h>
#include <sgcl/compress/detail/sevenzip_aes.h>
#include <sgcl/compress/detail/sevenzip_header.h>   // IWYU pragma: keep (the namespace sevenzip_format of the using-directive: a namespace the tool does not count as a use)
#include <sgcl/core/detail/os.h>
#include <sgcl/crypto/secret.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::compress::detail {
    // The writing half of 7z: the filter an entry's first bytes call for,
    // a folder's coders encoding data as it comes, and the header written
    // at the end. Plain memory throughout (the writer's managed state owns
    // it): the records hold std strings, never library strings.
    namespace sevenzip_writing {
        using namespace sevenzip_format;

        enum class Method : uint8_t {
            lzma2,
            lzma,
            ppmd,
            deflate,
            copy,
            bzip2
        };

        // The filter before the folder's coder: none, a branch converter, Delta
        struct FilterChoice {
            bool on = false;
            SimpleKind kind = SimpleKind::x86;
            uint32_t distance = 0;   // Delta's

            SGCL_INLINE_HOT friend bool operator==(const FilterChoice& a, const FilterChoice& b) noexcept {
                return a.on == b.on && (!a.on || (a.kind == b.kind && a.distance == b.distance));
            }
        };

        SGCL_INLINE_HOT uint32_t le16(const uint8_t* p) noexcept {
            return uint32_t(p[0]) | uint32_t(p[1]) << 8;
        }

        // What an entry's first bytes are, as 7-Zip's automatic filters
        // judge it: a program of ELF, Mach-O or PE for a processor whose
        // branches a converter knows (by the machine field of its header),
        // or a WAV file of PCM samples (Delta by the block align). The name
        // does not decide: a file named .exe that is not a PE gets nothing.
        SGCL_API FilterChoice detect(const uint8_t* h, size_t n) noexcept;

        // The ID a filter has in a folder
        SGCL_API uint64_t filter_method(const FilterChoice& f) noexcept;

        struct CoderRecord {
            uint64_t method = 0;
            std::vector<uint8_t> props;
        };

        struct FolderRecord {
            std::vector<CoderRecord> coders;   // the coder of the packed stream first, then the filter (the folder's output), as 7-Zip lists them
            std::vector<uint64_t> coder_sizes; // each coder's output, in that order
            uint64_t unpacked = 0;
            uint64_t packed = 0;
            std::vector<uint64_t> sizes;       // its entries' data
            std::vector<uint32_t> crcs;
        };

        struct FileRecord {
            std::u16string name;
            bool stream = false;
            bool directory = false;
            uint64_t size = 0;
            uint32_t crc = 0;
            uint32_t attributes = 0;
            bool has_time[3] = {false, false, false};   // created, accessed, modified
            uint64_t time[3] = {0, 0, 0};                // FILETIME
        };

        SGCL_INLINE_HOT uint64_t filetime_of_unix_nano(int64_t ns) noexcept {
            return uint64_t(ns / 100 + 116444736000000000LL);
        }

        SGCL_API uint64_t filetime_now() noexcept;

        // UTF-8 to UTF-16LE's code units; false for bytes that are not UTF-8
        SGCL_API bool utf8_to_utf16(std::string_view s, std::u16string& out) noexcept;

        // A dictionary no larger than the data needs: the next 2^k or 3 * 2^(k-1)
        SGCL_API uint32_t round_dictionary(uint64_t n, uint32_t cap) noexcept;

        // PPMd at a level, as 7-Zip sets it: the order from a table, the
        // memory 2^(level + 19) (192 MiB at 9)
        SGCL_API void ppmd_of_level(int level, uint32_t& order, uint32_t& memory) noexcept;

        // A folder's coders encoding its data as it comes: one encoder a
        // writer, its memory kept from folder to folder
        class FolderEncoder {
        public:
            SGCL_INLINE_HOT FolderEncoder(Method m, int level) noexcept
            : _method(m), _level(level) {
                if (m == Method::lzma || m == Method::lzma2) {
                    _settings = LzmaEncoderSettings::of(level, false);
                }
                if (m == Method::ppmd) {
                    ppmd_of_level(level, _order, _memory);
                }
            }

            // With a password: every folder encrypted, 7zAES the coder of
            // its packed stream; one salt a writer (one key), a fresh IV a
            // folder
            SGCL_INLINE_HOT void encrypt(crypto::secret<32> key, const uint8_t* salt) noexcept {
                _key = std::make_unique<crypto::secret<32>>(std::move(key));
                std::memcpy(_salt, salt, 16);
            }

            SGCL_INLINE_HOT const crypto::secret<32>* key() const noexcept {
                return _key.get();
            }

            SGCL_INLINE_HOT const uint8_t* salt() const noexcept {
                return _salt;
            }

            SGCL_API void start(const FilterChoice& f) noexcept;

            SGCL_INLINE_HOT uint64_t unpacked() const noexcept {
                return _unpacked;
            }

            SGCL_API void write(const uint8_t* p, size_t n, std::vector<uint8_t>& out) noexcept;

            SGCL_API void finish(std::vector<uint8_t>& out) noexcept;

            // The folder's coders as 7-Zip lists them: the coder of the
            // packed stream (its dictionary no larger than the folder), then
            // the filter, fed by it
            SGCL_API std::vector<CoderRecord> coders() const noexcept;

            // Each coder's output, as coders() lists them: the encrypted
            // coder's (unpadded), the data's
            SGCL_INLINE_HOT std::vector<uint64_t> coder_sizes() const noexcept {
                std::vector<uint64_t> s;
                if (_key) {
                    s.push_back(_coded);
                }
                s.push_back(_unpacked);
                if (_filter.on) {
                    s.push_back(_unpacked);
                }
                return s;
            }

            // The solid block 7-Zip uses for these settings: 128 times the
            // dictionary (LZMA, LZMA2) or 16 times the model's memory
            // (PPMd), within 16 MiB .. 4 GiB; 16 MiB for Deflate, BZip2 and Copy
            SGCL_INLINE_HOT uint64_t solid_block() const noexcept {
                uint64_t lo = uint64_t(16) << 20, hi = uint64_t(4) << 30;
                uint64_t v = lo;
                if (_method == Method::lzma || _method == Method::lzma2) {
                    v = uint64_t(_settings.props.dictionary) * 128;
                } else if (_method == Method::ppmd) {
                    v = uint64_t(_memory) * 16;
                }
                return std::clamp(v, lo, hi);
            }

            // The plain memory the coders hold besides the object: the
            // filter's chain, each engine made (the Deflater's tables are
            // managed, its object alone here), the bytes gathered for PPMd,
            // the key and the CBC state (a holder counts it, counted_engine.h)
            SGCL_INLINE_HOT size_t held_bytes() const noexcept {
                return _chain.held_bytes() + (_lzma2 ? sizeof(Lzma2Encoder) + _lzma2->held_bytes() : 0) + (_lzma ? sizeof(LzmaEncoder) + _lzma->held_bytes() : 0) +
                       (_ppmd ? sizeof(Ppmd7Encoder) + _ppmd->held_bytes() : 0) + _ppmd_gathered.capacity() + (_deflate ? sizeof(Deflater) : 0) +
                       (_bzip2 ? sizeof(Bzip2Encoder) + _bzip2->held_bytes() : 0) + (_key ? sizeof(crypto::secret<32>) : 0) + (_cbc ? sizeof(sevenzip_aes::Cbc) : 0);
            }

        private:
            // Where the coder's bytes of this call start in out; the bytes
            // held from the last call (short of a block) put back before them
            SGCL_INLINE_HOT size_t _begin(std::vector<uint8_t>& out) noexcept {
                size_t base = out.size();
                _carried = _held;
                if (_cbc && _held) {
                    out.insert(out.end(), _hold, _hold + _held);
                    _held = 0;
                }
                return base;
            }

            // The whole blocks from base encrypted in place, the rest held
            // (the last call pads it with zeros to a block)
            SGCL_API void _seal(std::vector<uint8_t>& out, size_t base, bool last) noexcept;

            SGCL_API void _code(const uint8_t* p, size_t n, std::vector<uint8_t>& out) noexcept;

            // PPMd's model as 7-Zip sizes it for a short input: the
            // smallest power of two from 64 KiB that holds 16 bytes for each
            // byte of the folder, never more than the level's; made when the
            // folder passes a sixteenth of the level's (the level's then) or
            // ends, the bytes gathered before coded into it
            static constexpr uint32_t PpmdReduce = 16;

            SGCL_INLINE_HOT uint32_t _ppmd_reduced() const noexcept {
                uint64_t m = uint64_t(1) << 16;
                while (m < _memory && m < uint64_t(_ppmd_gathered.size()) * PpmdReduce) {
                    m <<= 1;
                }
                return uint32_t(std::min<uint64_t>(m, _memory));
            }

            SGCL_API void _ppmd_start(uint32_t memory, std::vector<uint8_t>& out) noexcept;

            Method _method;
            int _level;
            LzmaEncoderSettings _settings;
            uint32_t _order = 6;
            uint32_t _memory = uint32_t(16) << 20;
            FilterChoice _filter;
            FilterChain _chain;
            std::unique_ptr<Lzma2Encoder> _lzma2;
            std::unique_ptr<LzmaEncoder> _lzma;
            std::unique_ptr<Ppmd7Encoder> _ppmd;
            uint32_t _ppmd_memory = 0;              // the folder's model: the level's, or less for a short folder
            bool _ppmd_ready = false;
            std::vector<uint8_t> _ppmd_gathered;    // plain: the folder's first bytes before the model is made, at most the model's memory over PpmdReduce, let go of when it is made
            std::unique_ptr<Deflater> _deflate;
            std::unique_ptr<Bzip2Encoder> _bzip2;   // one stream a folder, its block 100 KB x max(1, level)
            uint64_t _unpacked = 0;
            std::unique_ptr<crypto::secret<32>> _key;   // the password's key (zeroed when dropped)
            uint8_t _salt[16] = {};
            uint8_t _iv[16] = {};
            std::unique_ptr<sevenzip_aes::Cbc> _cbc;
            uint8_t _hold[16] = {};
            size_t _held = 0;
            size_t _carried = 0;
            uint64_t _coded = 0;                        // the coder's output, before the padding
        };

        // A number of the header: the leading 1 bits of the first byte
        // count the bytes after it, the rest of it the top
        SGCL_API void put_number(std::vector<uint8_t>& out, uint64_t v) noexcept;

        SGCL_API void put_bits(std::vector<uint8_t>& out, const std::vector<uint8_t>& bits) noexcept;

        SGCL_API void put_coder(std::vector<uint8_t>& out, const CoderRecord& c) noexcept;

        // One folder's coders: a chain, each fed by the one before it, the
        // packed stream into the first (the input nothing binds)
        SGCL_API void put_folder(std::vector<uint8_t>& out, const std::vector<CoderRecord>& coders) noexcept;

        // The plain header of these folders and files
        SGCL_API std::vector<uint8_t> header(const std::vector<FolderRecord>& folders, const std::vector<FileRecord>& files) noexcept;

        // The header packed with LZMA (as 7-Zip packs it): the packed bytes,
        // and the small header that describes them (kEncodedHeader), whose
        // stream lies `pack_pos` bytes after the signature header; with a
        // key, the packed bytes encrypted too (7zAES before LZMA)
        SGCL_API void packed_header(const std::vector<uint8_t>& plain, uint64_t pack_pos, std::vector<uint8_t>& packed, std::vector<uint8_t>& encoded,
                                  const crypto::secret<32>* key = nullptr, const uint8_t* salt = nullptr) noexcept;

        // The signature header of an archive whose header lies `offset`
        // bytes after it
        SGCL_API std::vector<uint8_t> signature(uint64_t offset, const std::vector<uint8_t>& header) noexcept;
    }
}
