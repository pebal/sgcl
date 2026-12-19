//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/compress/detail/codec_stream.h>
#include <sgcl/compress/detail/lz4_block.h>
#include <sgcl/compress/detail/zstd_entropy.h>
#include <sgcl/compress/error.h>
#include <sgcl/compress/limits.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/root_ptr.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/hash/xxhash.h>

#include <algorithm>
#include <bit>
#include <cstdint>
#include <cstring>
#include <memory>
#include <vector>

// Zstandard's decoder (RFC 8878, section 3). A frame: the magic, a header
// (the content size, a single segment or a window, a dictionary id, a
// content checksum), blocks of up to 128 KB — raw, one byte repeated, or
// compressed — and the low 32 bits of XXH64 of the content. A compressed
// block is its literals (raw, repeated, or Huffman-coded in one stream or
// four, with a table of their own or the one before) and its sequences: a
// count, the modes of three FSE codes (predefined, one symbol, a table, the
// table before) and one backward bitstream from which every sequence takes
// its literal length, match length and offset code with their extra bits.
// An offset value of 1 to 3 names one of the three offsets used last (the
// literals' length of 0 shifting which), a larger one a new offset.
//
// The sequences are decoded and carried out in one loop: the literals
// copied from the literals' buffer and the match from the history, 16 or
// 32 bytes at a time where both buffers have the room (the output has
// ZstdOutSlack bytes past its end, the literals' buffer as many past its).
namespace sgcl::inline v1::compress::detail {
    inline constexpr uint32_t ZstdMagic = 0xFD2FB528u;
    inline constexpr uint32_t ZstdDictionaryMagic = 0xEC30A437u;
    inline constexpr uint32_t ZstdSkippableMagic = 0x184D2A50u;   // to 0x184D2A5F
    inline constexpr size_t ZstdBlockMax = size_t(128) << 10;
    inline constexpr size_t ZstdOutSlack = 32;
    inline constexpr size_t ZstdFirstRoom = size_t(16) << 10;   // a stream's first room for output (it grows)

    SGCL_INLINE_HOT uint32_t zstd_le32(const uint8_t* p) noexcept {
        return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24;
    }

    // The codes of the literal lengths and the match lengths: a base and
    // the extra bits read after it (RFC 8878, 3.1.1.3.2.1.1)
    inline constexpr uint32_t ZstdLiteralBase[36] = {
        0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 18, 20, 22, 24, 28, 32, 40, 48, 64, 128, 256, 512, 1024,
        2048, 4096, 8192, 16384, 32768, 65536};
    inline constexpr uint8_t ZstdLiteralBits[36] = {
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 3, 3, 4, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
    inline constexpr uint32_t ZstdMatchBase[53] = {
        3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 33,
        34, 35, 37, 39, 41, 43, 47, 51, 59, 67, 83, 99, 131, 259, 515, 1027, 2051, 4099, 8195, 16387, 32771, 65539};
    inline constexpr uint8_t ZstdMatchBits[53] = {
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
        1, 1, 1, 1, 2, 2, 3, 3, 4, 4, 5, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};

    // The predefined distributions (RFC 8878, 3.1.1.3.2.2)
    inline constexpr int16_t ZstdLiteralDefault[36] = {
        4, 3, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 1, 1, 1, 2, 2, 2, 2, 2, 2, 2, 2, 2, 3, 2, 1, 1, 1, 1, 1, -1, -1, -1, -1};
    inline constexpr int16_t ZstdMatchDefault[53] = {
        1, 4, 3, 2, 2, 2, 2, 2, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
        1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, -1, -1, -1, -1, -1, -1, -1};
    inline constexpr int16_t ZstdOffsetDefault[29] = {
        1, 1, 1, 1, 1, 1, 2, 2, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, -1, -1, -1, -1, -1};

    enum class ZstdCode : uint8_t {
        literal,
        offset,
        match
    };

    // An entry of a sequence code's decoding table, eight bytes: the code's
    // base value and extra bits, the new state's base and the bits read to it
    struct ZstdSeqEntry {
        uint32_t value;   // the code's base value
        uint16_t next;    // the new state's base
        uint8_t bits;     // the bits read to it
        uint8_t extra;    // the code's extra bits
    };

    static_assert(sizeof(ZstdSeqEntry) == 8);

    // An entry as one word, little-endian: the value in the low 32 bits,
    // the next state's base in the 16 above, then the bits, the extra bits
    SGCL_INLINE_HOT uint64_t zstd_entry_word(const ZstdSeqEntry* e) noexcept {
        uint64_t w;
        std::memcpy(&w, e, 8);
        if constexpr (std::endian::native == std::endian::big) {
            w = uint64_t(e->value) | uint64_t(e->next) << 32 | uint64_t(e->bits) << 48 | uint64_t(e->extra) << 56;
        }
        return w;
    }

    // A decoding table of one of the three codes: the FSE table (its symbols
    // for the encoder's use of a dictionary's tables) and the decoder's
    // entries with the base and the extra bits of each code
    struct ZstdSeqTable {
        FseEntry entry[512];
        ZstdSeqEntry seq[512];
        unsigned log = 0;
        bool valid = false;
        bool predefined = false;   // the predefined table in use, entry left as it was (no copy)
    };

    // The decoder's entries of a table built from counts
    SGCL_API void zstd_fill_values(ZstdSeqTable& t, ZstdCode kind) noexcept;

    inline constexpr unsigned zstd_max_symbol(ZstdCode kind) noexcept {
        return kind == ZstdCode::literal ? 35 : kind == ZstdCode::match ? 52 : 31;
    }

    inline constexpr unsigned zstd_max_log(ZstdCode kind) noexcept {
        return kind == ZstdCode::offset ? 8 : 9;
    }

    // The offsets' codes as the other two have theirs: the base 2^code, the
    // code's own number of extra bits
    inline constexpr auto ZstdOffsetTables = [] {
        struct {
            uint32_t base[32];
            uint8_t bits[32];
        } t {};
        for (unsigned s = 0; s < 32; ++s) {
            t.base[s] = uint32_t(1) << s;
            t.bits[s] = uint8_t(s);
        }
        return t;
    }();

    // The decoder's entries straight from counts (the FSE spread of the
    // symbols, then each state's bits and next base with its code's value
    // and extra bits, in one pass); the FSE entries are left as they were
    SGCL_API bool zstd_build_seq(ZstdSeqTable& t, const FseCounts& c, ZstdCode kind) noexcept;

    // A table from counts for the decoder alone (a block's)
    SGCL_API bool zstd_build_seq_from_counts(ZstdSeqTable& t, const FseCounts& c, ZstdCode kind) noexcept;

    // A table from counts with its FSE entries too (the predefined ones and
    // a dictionary's, which the encoder reads)
    SGCL_API bool zstd_build_from_counts(ZstdSeqTable& t, const FseCounts& c, ZstdCode kind) noexcept;

    SGCL_API void zstd_build_default(ZstdSeqTable& t, ZstdCode kind) noexcept;

    // The three predefined tables, built once
    struct ZstdDefaults {
        ZstdSeqTable literal, offset, match;

        SGCL_API ZstdDefaults() noexcept;

        SGCL_API static const ZstdDefaults& get() noexcept;
    };

    // What one block leaves to the next, and a dictionary to the first: the
    // last Huffman table and the three last sequence tables (for the modes
    // that say "the one before"), and the three offsets used last
    struct ZstdEntropy {
        HufTable huf;
        ZstdSeqTable literal, offset, match;
        uint32_t rep[3] = {1, 4, 8};

        SGCL_API void reset() noexcept;
    };

    enum class ZstdFail : uint8_t {
        none,
        corrupt,
        truncated,
        overflow,   // a block that makes more than the block's room
        offset      // a match before the data the frame may reach
    };

    struct ZstdBlockResult {
        ZstdFail status = ZstdFail::none;
        size_t written = 0;
        size_t at = 0;             // within the block's bytes
        const char* text = nullptr;
    };

    // Decodes the Huffman-coded literals of `regenerated` bytes from
    // [p, p + n) (one stream or four) into out
    SGCL_API bool zstd_huf_decode(const HufTable& t, const uint8_t* p, size_t n, bool four, uint8_t* out, size_t regenerated) noexcept;

    // The literals section at p (n bytes of the block): decoded into lit
    // (ZstdBlockMax + ZstdOutSlack bytes), the table kept in e. Returns the
    // section's bytes, 0 on a failure (r says which)
    SGCL_API size_t zstd_literals(const uint8_t* p, size_t n, ZstdEntropy& e, uint8_t* lit, size_t& count, ZstdBlockResult& r) noexcept;

    // How many literals the literals section at p (n bytes) names, at most
    // ZstdBlockMax; 0 for a header cut short (zstd_literals then refuses it)
    SGCL_API size_t zstd_literals_size(const uint8_t* p, size_t n) noexcept;

    // A sequence table of the block from its mode at p (n bytes); the bytes
    // read, or SIZE_MAX on a failure
    SGCL_API size_t zstd_seq_table(unsigned mode, const uint8_t* p, size_t n, ZstdSeqTable& t, ZstdCode kind, const ZstdSeqTable& predefined) noexcept;

    // A sequence as decoded: its literals' length, its match's length and
    // its offset (SIZE_MAX for a repeated offset of 0, which the check of
    // the offset then refuses)
    struct ZstdSeq {
        size_t ll;
        size_t ml;
        size_t offset;
    };

    // The decoding of the sequences of a block: the bitstream, the three
    // tables and their states, the three offsets used last. On the stack
    // and used through inlined members only, so that all of it may live in
    // registers
    struct ZstdSeqDecoder {
        ZstdBitReader bits;
        const ZstdSeqEntry* ll_t = nullptr;
        const ZstdSeqEntry* of_t = nullptr;
        const ZstdSeqEntry* ml_t = nullptr;
        unsigned ll_s = 0;
        unsigned of_s = 0;
        unsigned ml_s = 0;
        size_t rep0 = 0;
        size_t rep1 = 0;
        size_t rep2 = 0;

        template<bool Fast>
        SGCL_INLINE_HOT void refill() noexcept {
            if constexpr (Fast) {
                bits.refill_fast();
            } else {
                bits.refill();
            }
        }

        // The next sequence. Fast: 16 bytes of the stream left before the
        // word, so that the refills (three at most: the first moves back 8
        // bytes at most, the other two 4 each) need no tests. Last: no
        // states after it
        template<bool Fast, bool Last>
        SGCL_INLINE_HOT ZstdSeq next() noexcept {
            refill<Fast>();
            // each entry as one word (fewer registers than its four fields):
            // the value in the low 32 bits, then next, bits, extra
            const uint64_t le = zstd_entry_word(ll_t + ll_s);
            const uint64_t oe = zstd_entry_word(of_t + of_s);
            const uint64_t me = zstd_entry_word(ml_t + ml_s);
            const unsigned le_extra = unsigned(le >> 56);
            const unsigned oe_extra = unsigned(oe >> 56);
            const unsigned me_extra = unsigned(me >> 56);
            const unsigned le_bits = unsigned(le >> 48) & 0xFF;
            const unsigned oe_bits = unsigned(oe >> 48) & 0xFF;
            const unsigned me_bits = unsigned(me >> 48) & 0xFF;
            // a refill leaves 56 bits at least: a sequence's bits mostly
            // fit, and need no other (else one before the lengths and one
            // before the states)
            const unsigned state_bits = Last ? 0u : le_bits + me_bits + oe_bits;
            const bool one = oe_extra + me_extra + le_extra + state_bits <= 56;
            // the offset, its extra bits first
            size_t offset;
            const uint32_t v = uint32_t(oe) + uint32_t(bits.read(int(oe_extra)));
            if (oe_extra > 1) {
                offset = v - 3;
                rep2 = rep1;
                rep1 = rep0;
                rep0 = offset;
            } else {
                // a repeat: the value 1..3 (a code of 0 or 1), shifted by one
                // when the literals' length is 0 (only its code 0 has the
                // base 0)
                const unsigned index = v - 1 + unsigned(uint32_t(le) == 0);
                if (index == 0) {
                    offset = rep0;
                } else {
                    // values, not the members (a conditional of two
                    // members would select between their addresses)
                    const size_t r0 = rep0;
                    const size_t r1 = rep1;
                    const size_t r2 = rep2;
                    offset = index == 1 ? r1 : index == 2 ? r2 : r0 - 1;
                    offset -= offset == 0;   // no offset of 0: SIZE_MAX, which the check refuses
                    rep2 = index == 1 ? r2 : r1;
                    rep1 = r0;
                    rep0 = offset;
                }
            }
            if (!one) {
                refill<Fast>();
            }
            // the two lengths' extra bits in one read (32 at most), the
            // match's first; the three states' bits in one read likewise
            // (26 at most): fewer steps through the reader's position
            const uint32_t lengths = uint32_t(bits.read(int(me_extra + le_extra)));
            const size_t ml = uint32_t(me) + size_t(lengths >> le_extra);
            const size_t ll = uint32_t(le) + size_t(lengths & ((uint32_t(1) << le_extra) - 1));
            if constexpr (!Last) {
                if (!one) {
                    refill<Fast>();
                }
                const uint32_t states = uint32_t(bits.read(int(state_bits)));
                ll_s = (unsigned(le >> 32) & 0xFFFF) + (states >> (me_bits + oe_bits));
                ml_s = (unsigned(me >> 32) & 0xFFFF) + ((states >> oe_bits) & ((uint32_t(1) << me_bits) - 1));
                of_s = (unsigned(oe >> 32) & 0xFFFF) + (states & ((uint32_t(1) << oe_bits) - 1));
                // the next states made here, before the copies and their
                // branches (a compiler would rather make them after): a
                // mispredicted branch of the copies then leaves the next
                // sequence's start done
                __asm__ volatile("" : "+r"(ll_s), "+r"(ml_s), "+r"(of_s));
            }
            return {ll, ml, offset};
        }
    };

    // Carries out a sequence: its literals from lp, its match from the
    // history (from low on), both to op, 16 or 32 bytes at a time (both
    // buffers have ZstdOutSlack bytes past their ends). False, with nothing
    // done, when the literals run past lend, the output past dst_end or the
    // match before low
    SGCL_INLINE_HOT bool zstd_execute(const ZstdSeq& s, uint8_t*& op, const uint8_t*& lp, const uint8_t* lend, const uint8_t* dst_end,
                                      const uint8_t* low) noexcept {
        const size_t ll = s.ll;
        const size_t ml = s.ml;
        const size_t offset = s.offset;
        // the match's source asked for while the literals are copied (a
        // prefetch of any address is harmless: the checks come after)
        __builtin_prefetch(reinterpret_cast<const uint8_t*>(uintptr_t(op) + ll - offset));
        // the three checks in one test
        if ((ll > size_t(lend - lp)) | (ll + ml > size_t(dst_end - op)) | (offset > size_t(op - low) + ll)) {
            return false;
        }
        // the literals: 32 bytes whatever their length (most are shorter:
        // one branch less to mispredict), the rest 32 at a time
        lz4_copy16(op, lp);
        lz4_copy16(op + 16, lp + 16);
        if (ll > 32) [[unlikely]] {
            uint8_t* o = op + 32;
            const uint8_t* q = lp + 32;
            uint8_t* const e = op + ll;
            do {
                lz4_copy16(o, q);
                lz4_copy16(o + 16, q + 16);
                o += 32;
                q += 32;
            } while (o < e);
        }
        uint8_t* o = op + ll;
        lp += ll;
        // the match: from 16 back or further 32 bytes (16 and 16, the second
        // from bytes the first may have made), the rest 32 or 16 at a time;
        // nearer, as LZ4's
        if (offset >= 16) [[likely]] {
            const uint8_t* m = o - offset;
            lz4_copy16(o, m);
            lz4_copy16(o + 16, m + 16);
            if (ml > 32) [[unlikely]] {
                uint8_t* const e = o + ml;
                o += 32;
                m += 32;
                if (offset >= 32) {
                    do {
                        lz4_copy16(o, m);
                        lz4_copy16(o + 16, m + 16);
                        o += 32;
                        m += 32;
                    } while (o < e);
                } else {
                    do {
                        lz4_copy16(o, m);
                        o += 16;
                        m += 16;
                    } while (o < e);
                }
            }
            op += ll + ml;
        } else {
            op = lz4_copy_match(o, offset, ml);
        }
        return true;
    }

    // Decodes one compressed block [src, src + n) into [dst, dst_end), the
    // history from `low` on (the frame's data before the block, a
    // dictionary's content before that): no offset reaches before it
    SGCL_API ZstdBlockResult zstd_decode_block(const uint8_t* src, size_t n, uint8_t* dst, uint8_t* dst_end, const uint8_t* low, ZstdEntropy& e,
                                             uint8_t* lit) noexcept;

    // A frame's header, read
    struct ZstdFrameHeader {
        uint64_t content_size = 0;
        bool has_size = false;
        bool single_segment = false;
        bool checksum = false;
        uint32_t dictionary_id = 0;
        uint64_t window = 0;
        size_t size = 0;   // the header's bytes, the magic included

        // nullptr: read (size set), or need more (size 0 and *more true);
        // else what is wrong
        SGCL_API const char* read(const uint8_t* p, size_t n, bool& more) noexcept;
    };

    // A dictionary as the decoder and the encoder take it: its id, its
    // content, and, for one of zstd's format, the entropy tables and the
    // offsets the first block starts from
    struct ZstdDictionaryData {
        uint32_t id = 0;
        std::vector<uint8_t> bytes;   // plain: the options' dictionary as given (zstd's format or raw content), a setting copied once, not the data
        size_t content_at = 0;        // where its content starts in them
        bool has_entropy = false;
        ZstdEntropy entropy;
        // what the encoder needs of the tables: the counts as written
        FseCounts ll_counts, of_counts, ml_counts;
        uint8_t huf_weights[256];
        unsigned huf_symbols = 0;

        SGCL_INLINE_HOT const uint8_t* content_data() const noexcept {
            return bytes.data() + content_at;
        }

        SGCL_INLINE_HOT size_t content_size() const noexcept {
            return bytes.size() - content_at;
        }

        // nullptr: parsed; else what is wrong
        SGCL_API const char* parse(const uint8_t* p, size_t n) noexcept;
    };

    // The door to the state a public zstd::dictionary holds
    struct ZstdDictionaryAccess {
        template<class D>
        SGCL_INLINE_HOT static const tracked_ptr<ZstdDictionaryData>& get(const D& d) noexcept {
            return d._state;
        }
    };

    // The work of a decode: the literals' buffer and the tables, made once
    struct ZstdWork {
        uint8_t literals[ZstdBlockMax + ZstdOutSlack];
        ZstdEntropy entropy;
    };

    // How far decompress in memory believes a frame's content size: its
    // bytes (from the frame on) times this, plus 64 KiB, as gzip believes
    // its trailer (DESIGN 560). Data that compresses less (text, 3 to 10
    // times) gets its whole room at once; more (zeros, RLE blocks up to
    // 32 768 times) grows by doubling
    inline constexpr uint64_t ZstdContentRatio = 16;

    // A match farther back than the frame's window reaches (Window_Size
    // before its block, once the frame is that long): libzstd takes such a
    // match where it still holds the bytes, which a stream of bounded
    // memory cannot promise; the library refuses it in memory and in a
    // stream alike (audit compress-b 10). No encoder makes one: libzstd's
    // and the library's keep every match within the window
    inline constexpr const char* ZstdPastWindow = "zstd: a match farther back than the frame's window";

    // Whether a frame's window takes more than max_memory as a stream
    // holds it: the dictionary, twice the window, a block and the slack,
    // the sum saturated (a single segment's window is its content size,
    // up to 2^64 - 1: 2 * 2^63 wrapped to 0 under max_memory = UINT64_MAX
    // and passed, the buffer made small). The same for both forms
    SGCL_INLINE_HOT bool zstd_window_past(uint64_t window, uint64_t dict, uint64_t max_memory) noexcept {
        const uint64_t fixed = dict + std::min<uint64_t>(window, ZstdBlockMax) + ZstdOutSlack;
        if (fixed < dict || fixed > max_memory) {
            return true;
        }
        return window > (max_memory - fixed) / 2;
    }

    // A whole decompress in memory with no dictionary: every frame, each
    // block decoded straight into the result, the history the result
    // itself; skippable frames passed over
    SGCL_API expected<vector<byte>, error> zstd_decompress_all(const uint8_t* p, size_t n, const limits& l) noexcept;

    // The streaming decoder: frames one after another, each block decoded
    // into a buffer of the dictionary, twice the window and a block, and
    // handed out from there; when the buffer fills, its last window (and
    // what of the dictionary the frame may still reach) moves to the front
    class ZstdFrameDecoder {
    public:
        static constexpr const char* name = "zstd";

        errc error = errc::corrupt;
        const char* error_text = nullptr;

        template<class O>
        ZstdFrameDecoder(const O& o, const limits& l) noexcept
        : _max_memory(l.max_memory)
        , _dictionary(ZstdDictionaryAccess::get(o.dictionary))
        , _entropy(new ZstdEntropy) {
            reset();
        }

        SGCL_API void reset() noexcept;

        SGCL_INLINE_HOT uint64_t offset() const noexcept {
            return _taken;
        }

        // The plain memory the decoder holds besides its object: its
        // tables, a block's literals, the buffer (the dictionary, twice the
        // window and a block) and a block gathered over the input
        SGCL_INLINE_HOT size_t held_bytes() const noexcept {
            return (_entropy ? sizeof(ZstdEntropy) : 0) + _literals_capacity + (_buffer ? _capacity : 0) + (_block ? _block_capacity : 0);
        }

        SGCL_API CodecStatus decode(const uint8_t*& in, const uint8_t* end, bool final, uint8_t* out, size_t& pos, size_t cap) noexcept;

    private:
        enum class Stage : uint8_t {
            magic,
            skip_size,
            skip,
            header,
            block_header,
            block_data,
            checksum,
            frame_end
        };

        SGCL_INLINE_HOT bool _gather(const uint8_t*& in, const uint8_t* end, size_t n) noexcept {
            const size_t k = std::min(n > _have ? n - _have : 0, size_t(end - in));
            sgcl::detail::copy_bytes(_head + _have, in, k);
            _have += k;
            in += k;
            _taken += k;
            return _have >= n;
        }

        SGCL_INLINE_HOT CodecStatus _more(bool final, const char* text) noexcept {
            if (final) {
                return _fail(errc::unexpected_end, text);
            }
            return CodecStatus::need_input;
        }

        SGCL_API CodecStatus _fail(errc code, const char* text) noexcept;

        // A frame begins: its dictionary checked, its window made
        SGCL_API optional<CodecStatus> _start_frame() noexcept;

        SGCL_API optional<CodecStatus> _decode_block(const uint8_t* data) noexcept;
        SGCL_API void _room_for(size_t n) noexcept;

        uint64_t _max_memory;
        root_ptr<ZstdDictionaryData> _dictionary;   // a root: the decoder lives outside the managed heap
        std::unique_ptr<ZstdEntropy> _entropy;
        std::unique_ptr<uint8_t[]> _literals;   // a block's literals: as many as the largest block's so far, doubling (ZstdOutSlack more)
        size_t _literals_capacity = 0;
        Stage _stage = Stage::magic;
        uint8_t _head[24];
        size_t _have = 0;
        ZstdFrameHeader _h;
        bool _last = false;
        unsigned _type = 0;
        size_t _size = 0;
        size_t _block_have = 0;
        uint64_t _block_at = 0;
        uint64_t _skip = 0;
        uint64_t _frames = 0;
        uint64_t _taken = 0;
        uint64_t _produced = 0;
        size_t _window = 0;
        size_t _block_max = 0;
        std::unique_ptr<uint8_t[]> _buffer;
        size_t _capacity = 0;
        size_t _full = 0;    // the frame's buffer at its full size: the dictionary, twice the window and a block
        std::unique_ptr<uint8_t[]> _block;   // a block split over the input, gathered (_block_capacity bytes)
        size_t _block_capacity = 0;
        size_t _low = 0;     // where the history the frame may reach begins in the buffer
        size_t _pos = 0;     // where the next block goes
        size_t _out_begin = 0;
        size_t _out_end = 0;
        hash::xxh64 _hasher;
    };
}
