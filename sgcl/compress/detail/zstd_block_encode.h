//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/compress/detail/zstd_decode.h>
#include <sgcl/compress/detail/zstd_entropy.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/os.h>

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

// Zstandard's block encoder: a block's literals and sequences, found by a
// match finder (zstd_match.h), written as RFC 8878 lays them out.
//
// The literals go raw, as one byte repeated, or Huffman-coded (a table of
// their own, or the one before when that costs less; one stream under 256
// bytes, four from there), whichever is smallest. Each sequence comes with
// its offset's value, which the match finder took against the three offsets
// used last as the decoder will track them (a repeat 1..3, shifted when the
// literals' length is 0), and each of the three codes gets the cheapest mode
// of four:
// the predefined table, one symbol (RLE), a table of the block's own counts,
// or the table before; the costs are estimated from the tables' states.
// The bitstream goes backwards: the last sequence starts the states, the
// others follow from the end, so the decoder reads them in order.
namespace sgcl::inline v1::compress::detail {
    struct ZstdSequence {
        uint32_t literals;   // literals before the match
        uint32_t length;     // the match, 3 bytes or more
        uint32_t value;      // the offset as the block names it: 1..3 a repeat, past 3 the distance + 3
    };

    // Where a parse puts what it finds, into room the caller made: the
    // sequences (at most one every three bytes, and one more) and the
    // literals (the block's bytes at most, and ZstdOutSlack)
    struct ZstdSink {
        ZstdSequence* seq;
        uint8_t* lit;

        // the literals [anchor, ip), then a match of `length` named by `value`
        SGCL_INLINE_HOT void match(const uint8_t* anchor, const uint8_t* ip, uint32_t value, size_t length) noexcept {
            const size_t ll = size_t(ip - anchor);
            sgcl::detail::copy_bytes(lit, anchor, ll);
            lit += ll;
            *seq++ = {uint32_t(ll), uint32_t(length), value};
        }

        // the literals at the end of the block
        SGCL_INLINE_HOT void rest(const uint8_t* anchor, const uint8_t* iend) noexcept {
            const size_t ll = size_t(iend - anchor);
            sgcl::detail::copy_bytes(lit, anchor, ll);
            lit += ll;
        }
    };

    // The three last offsets after a match `o` with `ll` literals before
    // it, as the decoder moves them: a repeat of the first changes nothing,
    // of the second swaps the two, anything else goes in front (with no
    // literals the first cannot be named as a repeat, and comes in front
    // again as a new offset)
    SGCL_INLINE_HOT void zstd_update_rep(uint32_t (&rep)[3], uint32_t o, uint32_t ll) noexcept {
        if (ll && o == rep[0]) {
            return;
        }
        if (o == rep[1]) {
            rep[1] = rep[0];
            rep[0] = o;
            return;
        }
        rep[2] = rep[1];
        rep[1] = rep[0];
        rep[0] = o;
    }

    // The value of a match `o` back after `ll` literals against the three
    // last offsets (a repeat 1..3, shifted when ll is 0, or the distance
    // + 3), the offsets moved on
    SGCL_INLINE_HOT uint32_t zstd_offset_value(uint32_t (&rep)[3], uint32_t o, uint32_t ll) noexcept {
        uint32_t value;
        if (ll) {
            value = o == rep[0] ? 1 : o == rep[1] ? 2 : o == rep[2] ? 3 : o + 3;
        } else {
            value = o == rep[1] ? 1 : o == rep[2] ? 2 : (o == rep[0] - 1 && rep[0] > 1) ? 3 : o + 3;
        }
        zstd_update_rep(rep, o, ll);
        return value;
    }

    // The literal length's code (RFC 8878, 3.1.1.3.2.1.1)
    SGCL_INLINE_HOT unsigned zstd_ll_code(uint32_t ll) noexcept {
        static constexpr uint8_t small[64] = {0,  1,  2,  3,  4,  5,  6,  7,  8,  9,  10, 11, 12, 13, 14, 15,
                                              16, 16, 17, 17, 18, 18, 19, 19, 20, 20, 20, 20, 21, 21, 21, 21,
                                              22, 22, 22, 22, 22, 22, 22, 22, 23, 23, 23, 23, 23, 23, 23, 23,
                                              24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24};
        return ll < 64 ? small[ll] : unsigned(31 - std::countl_zero(ll)) + 19;
    }

    // The match length's code, from the length less 3
    SGCL_INLINE_HOT unsigned zstd_ml_code(uint32_t mlb) noexcept {
        static constexpr uint8_t small[128] = {
            0,  1,  2,  3,  4,  5,  6,  7,  8,  9,  10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31,
            32, 32, 33, 33, 34, 34, 35, 35, 36, 36, 36, 36, 37, 37, 37, 37, 38, 38, 38, 38, 38, 38, 38, 38, 39, 39, 39, 39, 39, 39, 39, 39,
            40, 40, 40, 40, 40, 40, 40, 40, 40, 40, 40, 40, 40, 40, 40, 40, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
            42, 42, 42, 42, 42, 42, 42, 42, 42, 42, 42, 42, 42, 42, 42, 42, 42, 42, 42, 42, 42, 42, 42, 42, 42, 42, 42, 42, 42, 42, 42, 42};
        return mlb < 128 ? small[mlb] : unsigned(31 - std::countl_zero(mlb)) + 36;
    }

    // What one block leaves to the next on the encoder's side, mirroring
    // what the decoder keeps: the three last offsets, and the last table of
    // each kind (whatever its mode) with the counts it came from
    struct ZstdEncodeState {
        uint32_t rep[3] = {1, 4, 8};
        // the literals' last table
        bool huf_valid = false;
        uint8_t huf_lengths[256];
        uint16_t huf_codes[256];
        unsigned huf_max_bits = 0;
        // the sequences' last tables
        struct Table {
            bool valid = false;
            FseEncoder encoder;
        };
        Table ll, of, ml;

        SGCL_API void reset() noexcept;
    };

    // The encoders of the predefined tables, built once
    struct ZstdDefaultEncoders {
        FseEncoder ll, of, ml;

        SGCL_API ZstdDefaultEncoders() noexcept;

        SGCL_API static const ZstdDefaultEncoders& get() noexcept;
    };

    // A literals table made for a block, kept by the state when the block is
    struct ZstdLiteralTable {
        bool made = false;
        uint8_t lengths[256];
        uint16_t codes[256];
        unsigned max_bits = 0;
    };

    // The literals section into out; its bytes (a table of their own, if
    // they got one, in made)
    SGCL_API size_t zstd_write_literals(const uint8_t* lit, size_t n, const ZstdEncodeState& st, ZstdLiteralTable& made, uint8_t* out,
                                      uint8_t* scratch, bool raw_only = false) noexcept;

    // The mode of one code: chosen by the estimated cost of the block's
    // symbols under each table, the description's bytes counted
    struct ZstdModeChoice {
        unsigned mode = 0;                      // 0 predefined, 1 RLE, 2 compressed, 3 repeat
        const FseEncoder* encoder = nullptr;    // the table used: the predefined one, the one before, or own
        FseEncoder own;                         // for 1 and 2
        uint8_t rle_symbol = 0;
        uint8_t description[512];               // for 2
        size_t description_size = 0;
    };

    SGCL_API void zstd_choose_mode(const uint8_t* codes, size_t n, unsigned max_log, const FseEncoder& predefined, bool predefined_allowed,
                                 const ZstdEncodeState::Table& last, ZstdModeChoice& c) noexcept;

    // A whole compressed block's body (literals and sequences) into out (a
    // room of its own bound); its bytes. The state's tables move on only
    // when the caller keeps the block (commit)
    struct ZstdBlockWork {
        // a block has at most one sequence every three bytes
        static constexpr size_t MaxSequences = ZstdBlockMax / 3 + 1;
        std::unique_ptr<uint8_t[]> codes;   // ll, of, ml: `stride` each
        size_t stride = 0;
        std::vector<uint8_t> scratch;
        ZstdLiteralTable literals;
        ZstdModeChoice ll, of, ml;

        // The plain memory the work holds besides its object
        SGCL_INLINE_HOT size_t held_bytes() const noexcept {
            return 3 * stride + scratch.capacity();
        }

        // Room for a block's codes and its literals' streams, grown by the
        // blocks that came (twice, up to a whole block's), not set aside for
        // the largest block at once
        SGCL_INLINE_HOT void reserve(size_t count, size_t lit_count) noexcept {
            if (count > stride) {
                stride = std::min(MaxSequences, std::max(count, stride * 2));
                codes.reset(new uint8_t[3 * stride]);
            }
            // the streams: at most the literals' bytes and their four
            // headers (a longer coding is left raw), with room to spare
            const size_t need = std::min(ZstdBlockMax, 2 * lit_count) + 64;
            if (scratch.size() < need) {
                scratch.resize(std::min(ZstdBlockMax + 64, std::max(need, scratch.size() * 2)));
            }
        }
    };

    SGCL_API size_t zstd_write_block(const ZstdSequence* seqs, size_t count, const uint8_t* lit, size_t lit_count, const ZstdEncodeState& st,
                                   ZstdBlockWork& w, uint8_t* out, bool raw_literals = false) noexcept;

    // After a block was kept: the offsets as the parse left them, the
    // literals' table if it made one, the tables kept for the modes that say
    // "the one before"
    SGCL_API void zstd_commit_block(size_t count, const uint32_t (&rep)[3], ZstdEncodeState& st, const ZstdBlockWork& w) noexcept;
}
