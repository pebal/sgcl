//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/compress/detail/brotli_dictionary.h>
#include <sgcl/compress/detail/deflate.h>   // IWYU pragma: keep (append_bytes(std::vector<uint8_t>&, ...): the template's call over its output type finds it only where it is visible at the definition)
#include <sgcl/compress/detail/match_count.h>
#include <sgcl/compress/detail/zstd_block_encode.h>
#include <sgcl/compress/detail/zstd_decode.h>
#include <sgcl/compress/detail/zstd_match.h>
#include <sgcl/compress/detail/zstd_params.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/os.h>

#include <algorithm>
#include <bit>
#include <cstdint>
#include <cstring>
#include <memory>
#include <vector>

// Brotli's encoder (RFC 7932), written from the RFC.
//
// The matches come from the match finders of zstd's levels (zstd_match.h:
// the fast table, the double table, the tagged rows with a lazy parse, the
// binary tree with the optimal parser), the window 16 bytes short of a power
// of two as brotli's is; the qualities map onto them. Each meta-block takes
// up to 2^lgblock bytes of input: its commands (literals inserted, a copy
// and its distance — one of the four last when it is, coded with the
// RFC's offsets otherwise), the literals' contexts and their map, then the
// prefix codes of the counts, length-limited to 15 bits and written simple
// (up to four symbols) or complex (the code lengths run-length coded under
// a code of their own). A meta-block that would not be smaller than its
// bytes goes stored.
namespace sgcl::inline v1::compress::detail {
    // ---- the bit writer -----------------------------------------------------

    // Bits least significant first into a buffer of bytes: whole bytes in
    // buf[0, used), the bits of a partial byte waiting in acc; room made by
    // reserve() before a stretch of writes (eight bytes of slack beyond it)
    struct BrotliBitWriter {
        std::vector<uint8_t> buf;
        size_t used = 0;
        uint64_t acc = 0;
        unsigned bits = 0;

        SGCL_API void reserve(size_t n) noexcept;

        // n <= 32 bits of v (acc holds 31 at most between calls)
        SGCL_INLINE_HOT void add(uint64_t v, unsigned n) noexcept {
            acc |= v << bits;
            bits += n;
            if (bits >= 32) {
                uint64_t word = acc;
                if constexpr (std::endian::native == std::endian::big) {
                    word = __builtin_bswap64(word);
                }
                std::memcpy(buf.data() + used, &word, 8);
                const unsigned whole = bits >> 3;
                used += whole;
                acc >>= 8 * whole;
                bits &= 7;
            }
        }

        // The whole bytes of acc out
        SGCL_API void settle() noexcept;

        // To a byte boundary with zero bits
        SGCL_API void align() noexcept;

        // Whole bytes now
        SGCL_API void bytes(const uint8_t* p, size_t n) noexcept;

        size_t size_bits() const noexcept {
            return used * 8 + bits;
        }

        // The whole bytes made, taken by the caller
        template<class Out>
        void drain(Out& out) noexcept {
            settle();
            if (used) {
                append_bytes(out, buf.data(), used);
                used = 0;
            }
        }

        struct Mark {
            size_t used;
            uint64_t acc;
            unsigned bits;
        };

        Mark mark() const noexcept {
            return {used, acc, bits};
        }

        SGCL_API void restore(const Mark& m) noexcept;
    };

    // ---- codes ---------------------------------------------------------------

    // The insert length's code and the copy length's
    SGCL_INLINE_HOT unsigned brotli_insert_code(uint32_t n) noexcept {
        if (n < 6) {
            return n;
        }
        if (n < 130) {
            const unsigned nbits = unsigned(31 - std::countl_zero(n - 2)) - 1;
            return (nbits << 1) + unsigned((n - 2) >> nbits) + 2;
        }
        if (n < 2114) {
            return unsigned(31 - std::countl_zero(n - 66)) + 10;
        }
        if (n < 6210) {
            return 21;
        }
        if (n < 22594) {
            return 22;
        }
        return 23;
    }

    SGCL_INLINE_HOT unsigned brotli_copy_code(uint32_t n) noexcept {
        if (n < 10) {
            return n - 2;
        }
        if (n < 134) {
            const unsigned nbits = unsigned(31 - std::countl_zero(n - 6)) - 1;
            return (nbits << 1) + unsigned((n - 6) >> nbits) + 4;
        }
        if (n < 2118) {
            return unsigned(31 - std::countl_zero(n - 70)) + 12;
        }
        return 23;
    }

    // The command code of an insert code, a copy code, and whether the
    // distance is the last one taken without a code
    SGCL_INLINE_HOT unsigned brotli_command_code(unsigned ic, unsigned cc, bool implicit) noexcept {
        const unsigned low = ((ic & 7) << 3) | (cc & 7);
        if (implicit && ic < 8 && cc < 16) {
            return (cc < 8 ? 0u : 64u) + low;
        }
        static constexpr uint8_t cell[3][3] = {{2, 3, 6}, {4, 5, 8}, {7, 9, 10}};
        return 64u * cell[ic >> 3][cc >> 3] + low;
    }

    // A code's canonical codes, reversed for the writer (the first bit
    // read is the code's most significant)
    SGCL_API void brotli_codes(const uint8_t* lengths, unsigned alphabet, uint16_t* codes) noexcept;

    // A prefix code for counts over an alphabet: its lengths (15 at most)
    // and codes. used: how many symbols occur (0 or 1 gives one of no bits)
    struct BrotliCode {
        uint8_t lengths[704];
        uint16_t codes[704];
        unsigned alphabet = 0;
        unsigned used = 0;
        unsigned single = 0;

        SGCL_API void build(const uint32_t* counts, unsigned n) noexcept;

        SGCL_INLINE_HOT void put(BrotliBitWriter& w, unsigned s) const noexcept {
            w.add(codes[s], lengths[s]);
        }

        // The bits the counts cost under the code
        SGCL_API uint64_t cost(const uint32_t* counts) const noexcept;
    };

    // The code written (RFC 7932, 3.4 and 3.5): simple for up to four
    // symbols, else the code lengths run-length coded under a code-length
    // code of up to 5 bits
    SGCL_API void brotli_write_code(BrotliBitWriter& w, BrotliCode& c) noexcept;

    // The window bits, as the stream's header writes them (RFC 7932, 9.1)
    SGCL_API void brotli_write_wbits(BrotliBitWriter& w, unsigned wbits) noexcept;

    // ---- context maps -----------------------------------------------------------

    // n * log2(n), for the cost of counts
    SGCL_API float brotli_nlogn(uint32_t n) noexcept;

    // The 64 contexts' counts (64 x 256) clustered into at most `most` trees,
    // a pair merged while that costs less (and while there are too many):
    // the map of a context to its tree, the trees numbered as they first
    // appear; their count
    // Each cluster keeps the symbols it has as a mask of 256 bits, and a
    // cost walks those alone, in increasing order as the whole walk did (the
    // same sums, the same choices): a meta-block a flush, of a few KB, has
    // some tens of symbols a context, and the 2016 pairs' costs of 256 each
    // took milliseconds a meta-block
    SGCL_API unsigned brotli_cluster(const uint32_t* counts, unsigned most, uint8_t* map) noexcept;

    // VarLenUint8 (RFC 7932, 9.2): 0, or 1 and the bits of v
    SGCL_API void brotli_write_var8(BrotliBitWriter& w, unsigned v) noexcept;

    // A context map (RFC 7932, 7.3): NTREES, the map moved to front and its
    // runs of zeros coded with RLEMAX, under a code of its own
    SGCL_API void brotli_write_map(BrotliBitWriter& w, const uint8_t* map, size_t size, unsigned trees) noexcept;

    // ---- the encoder -----------------------------------------------------------

    // A command: literals inserted, then a copy from a distance (0: none,
    // the meta-block ends with the literals)
    struct BrotliCommand {
        uint32_t insert;
        uint32_t copy;
        uint32_t distance;
        bool word = false;   // the copy is a word of the static dictionary (the distance past the window)
        uint8_t more = 0;    // the bytes its transform adds to the copy's length (a word's space)
    };

    // The static dictionary's words by their first four bytes: those of the
    // identity transform and of the word with a space after it (transform
    // 1), the common ones in text, for the encoder's search
    struct BrotliWords {
        static constexpr unsigned Bits = 15;
        uint8_t bytes[BrotliDictionarySize];
        std::vector<uint32_t> head;    // the last entry of a bucket, or ~0
        std::vector<uint32_t> next;    // the entry before in its bucket
        std::vector<uint32_t> entry;   // the length << 24 | the word's index

        static uint32_t hash(const uint8_t* p) noexcept {
            uint32_t v;
            std::memcpy(&v, p, 4);
            return (v * 0x9E3779B1u) >> (32 - Bits);
        }

        SGCL_API BrotliWords() noexcept;

        SGCL_API static const BrotliWords& get() noexcept;

        // The longest word at p (avail bytes there), plain or with a space
        // after it: its length in the data (0 for none) and its word id's
        // transform-free index and transform
        SGCL_API unsigned find(const uint8_t* p, size_t avail, uint32_t& index, unsigned& transform) const noexcept;
    };

    struct BrotliSettings {
        int quality = 11;
        unsigned window_log = 22;
        const char* error = nullptr;

        template<class O>
        static BrotliSettings of(const O& o) noexcept {
            BrotliSettings s;
            s.quality = o.level.value();
            s.window_log = o.window_log;
            if (s.window_log < 10 || s.window_log > 24) {
                s.error = "a window_log of 10..24";
            }
            return s;
        }
    };

    // The match finder's parameters of a quality: the zstd level whose
    // output in brotli's coding comes nearest the ratio of libbrotli's
    // quality (measured on text: 2..9 at or a little under its sizes; 10 and
    // 11 the optimal parser, short of libbrotli's by 2-4%)
    SGCL_API ZstdParams brotli_params(int quality, uint64_t size, unsigned window_log) noexcept;

    class BrotliEngine {
    public:
        // size_hint: the data's size, or UINT64_MAX, which sizes the match
        // finders; stream_log: the window the stream's header names (0: the
        // match finders' own), against which the dictionary's words are
        // coded (RFC 7932, 8) — larger when the finders are made for less
        // data than the stream may bring (BrotliFrameEncoder, a flush)
        SGCL_API explicit BrotliEngine(const BrotliSettings& s, uint64_t size_hint, unsigned stream_log = 0) noexcept;

        // The window the stream's header names
        SGCL_INLINE_HOT unsigned window_log() const noexcept {
            return _stream_log;
        }

        // The window the match finders reach, as a power of two
        SGCL_INLINE_HOT unsigned match_log() const noexcept {
            return _params.window_log;
        }

        // The match finders made again for `size_hint` bytes (more than
        // they were made for, never past the stream's window), the history
        // [o.at, to) (o.at the position o.index) put in them; the stream's
        // state (the distances, the offsets) kept
        SGCL_API void grow(uint64_t size_hint, MatchOrigin o, const uint8_t* to) noexcept;

        // The largest meta-block's input at a quality, as a power of two
        static constexpr unsigned block_log(int quality) noexcept {
            return quality <= 4 ? 18 : 20;
        }

        // The window the stream's header names, in bytes: the dictionary's
        // words are coded past it
        SGCL_INLINE_HOT size_t window() const noexcept {
            return (size_t(1) << _stream_log) - 16;
        }

        // The largest meta-block's input
        SGCL_INLINE_HOT size_t block() const noexcept {
            return size_t(1) << _block_log;
        }

        SGCL_API void start(BrotliBitWriter& w) noexcept;

        // One meta-block of [src, src + n), its history from o.at (the
        // position o.index); `before` the stream's bytes before src, from
        // which the dictionary's distances count
        SGCL_API void compress(BrotliBitWriter& w, MatchOrigin o, size_t before, const uint8_t* src, size_t n, bool last) noexcept;

        // An empty last meta-block, to a byte boundary
        SGCL_API void finish(BrotliBitWriter& w) noexcept;

        // An empty metadata meta-block: everything so far to a byte boundary
        SGCL_API void flush(BrotliBitWriter& w) noexcept;

        // A new stream: the tables cleared, the offsets as a stream starts
        SGCL_API void reset() noexcept;

        // Every index lowered by a multiple of the tree's ring below delta;
        // what it was lowered by
        SGCL_API uint32_t shift(uint32_t delta) noexcept;

        // The index a stretch of n bytes may start at, with `keep` bytes of
        // history before it (the tables shifted down before 2^31,
        // ZstdMatcher::rebase_at)
        SGCL_API uint32_t room(size_t n, size_t keep) noexcept;

        // The plain memory the engine holds besides its object: the match
        // finders', the commands and counts kept from one meta-block to the
        // next, a parse's sequences and literals
        SGCL_INLINE_HOT size_t held_bytes() const noexcept {
            return _matcher.held_bytes() + (_alt ? sizeof(ZstdMatcher) + _alt->held_bytes() : 0) + _lit.capacity() * sizeof(BrotliCode) +
                   (_commands.capacity() + _commands_alt.capacity()) * sizeof(BrotliCommand) + _coded.capacity() * sizeof(Coded) + (_parse_room ? (_parse_room / 3 + 1) * sizeof(ZstdSequence) + _parse_room + ZstdOutSlack : 0) +
                   (_cmd_counts.capacity() + _dist_counts.capacity() + _lit_counts.capacity() + _merged.capacity()) * sizeof(uint32_t);
        }

    private:
        // the lazy parse's (qualities 10 and 11): zstd's level 12 in the
        // optimal parse's window
        SGCL_API ZstdParams _lazy_params(uint64_t size_hint) const noexcept;

        SGCL_API void _parse(ZstdMatcher& m, uint32_t (&zrep)[3], std::vector<BrotliCommand>& out, MatchOrigin o, const uint8_t* src,
                    size_t n) noexcept;
        SGCL_API void _write(BrotliBitWriter& w, const std::vector<BrotliCommand>& commands, const uint8_t* src, size_t n, size_t before, bool last) noexcept;
        SGCL_API void _words(std::vector<BrotliCommand>& commands, const uint8_t* src, size_t before) noexcept;

        BrotliSettings _s;
        ZstdParams _params;          // the match finders'
        unsigned _stream_log = 10;   // the stream's window (its header's)
        ZstdMatcher _matcher;
        unsigned _block_log = 18;
        uint32_t _next = 0;
        uint32_t _rep[3] = {1, 4, 8};             // the matcher's (zstd's) last offsets
        uint32_t _ring[4] = {4, 16, 15, 11};      // brotli's last distances: the last at _ring_at, older below it
        unsigned _ring_at = 0;
        std::vector<BrotliCommand> _commands;
        std::unique_ptr<ZstdMatcher> _alt;               // qualities 10 and 11: a lazy parse beside the optimal one
        uint32_t _rep_alt[3] = {1, 4, 8};
        std::vector<BrotliCommand> _commands_alt;
        // a command's codes
        struct Coded {
            uint16_t cmd;
            uint16_t dist;        // the distance code, 0xFFFF for none
            uint32_t dist_extra;
            uint8_t dist_bits;
            uint8_t ic, cc;       // the insert and copy codes
        };
        std::vector<Coded> _coded;
        // a meta-block's counts and literal codes, kept from one to the
        // next (a stream flushed every 200 bytes made them 350 times)
        std::vector<uint32_t> _cmd_counts, _dist_counts, _lit_counts, _merged;
        std::vector<BrotliCode> _lit;
        // a parse's sequences and literals, sized by the parses that came
        // (twice, up to the largest), not set aside for the largest at once
        std::unique_ptr<ZstdSequence[]> _seqs;
        std::unique_ptr<uint8_t[]> _lits;
        size_t _parse_room = 0;
    };

    // The commands of [src, src + n), the matcher's sequences turned into
    // distances (its values are against zstd's three offsets)

    // Words of the static dictionary in the runs of literals: a word where
    // its reference costs fewer bits than its bytes as literals would (about
    // six a byte); a run split around it into two commands, the word's copy
    // reaching past the data the window holds (RFC 7932, 8)

    // The meta-block of the commands: compressed, or stored when that is
    // not smaller

    // A whole compress in memory: the meta-blocks straight from the input,
    // the history the input itself
    template<class Out>
    void brotli_compress_all(Out& out, const BrotliSettings& s, const uint8_t* p, size_t n) noexcept {
        auto engine = std::make_unique<BrotliEngine>(s, n);
        BrotliBitWriter w;
        w.reserve(64);
        engine->start(w);
        const size_t block = engine->block();
        size_t at = 0;
        do {
            const size_t k = std::min(block, n - at);
            const size_t keep = std::min(at, engine->window());
            const uint32_t start = engine->room(k, keep);
            const uint8_t* src = p + at;
            // the input before src as the history, from the position 0 when
            // the indexes were shifted beyond the input's start
            engine->compress(w, MatchOrigin::history(p, src, start), at, src, k, at + k == n);
            at += k;
            w.drain(out);
        } while (at < n);
        w.drain(out);
    }

    // The stream's encoder (codec_stream.h): what is written gathers into
    // a buffer of two windows and a meta-block's input; a meta-block goes
    // out when its input is whole (and a byte after it), at a flush and at
    // the end. Until the data passes the window (or a flush), nothing is
    // coded: the buffer grows with it, doubling, and the engine (its match
    // finders) and the stream's header are made at that point, by the
    // data's size when the end comes first, so that a short stream costs
    // what it holds, not the quality's window and tables.
    class BrotliFrameEncoder {
    public:
        static constexpr const char* name = "brotli";

        template<class O>
        explicit BrotliFrameEncoder(const O& o, uint64_t size_hint = UINT64_MAX) noexcept
        : _s(BrotliSettings::of(o))
        , _hint(size_hint) {
            if (_s.error) {
                return;
            }
            if (_s.quality < 0 || _s.quality > 11) {
                _s.error = "a level of 0..11";
                return;
            }
            _header_log = brotli_params(_s.quality, size_hint, _s.window_log).window_log;
            _window = (size_t(1) << _header_log) - 16;
            _block = size_t(1) << BrotliEngine::block_log(_s.quality);
            _full = 2 * _window + 2 * _block + ZstdOutSlack;
            reset();
        }

        SGCL_INLINE_HOT const char* setup_error() const noexcept {
            return _s.error;
        }

        // The header waits for the engine (the first meta-block, a flush or
        // the end), whose window it names
        template<class Out>
        void start(Out&) noexcept {
        }

        template<class Out>
        void write(const uint8_t* p, size_t n, Out& out) noexcept {
            while (n) {
                // the buffer grows with the data up to its full size (before
                // the engine is made, nothing is coded: it is all gathered);
                // at its full size, the history slides to the front
                if (_end + n + ZstdOutSlack > _capacity && _capacity < _full) {
                    _grow(_end + n + ZstdOutSlack);
                }
                if (_engine_ready && _capacity == _full && _end + _block + ZstdOutSlack > _capacity) {
                    _slide();
                }
                const size_t room = _capacity - ZstdOutSlack - _end;
                const size_t k = std::min(n, room);
                sgcl::detail::copy_bytes(_buffer.get() + _end, p, k);
                _end += k;
                _written += k;
                p += k;
                n -= k;
                if (!_engine_ready) {
                    if (_end <= _window) {
                        continue;
                    }
                    _ready_up(UINT64_MAX, false);
                }
                while (_end - _pending > _block) {
                    _meta(out, _block, false);
                }
            }
        }

        template<class Out>
        void flush(Out& out) noexcept {
            if (!_engine_ready) {
                _ready_up(UINT64_MAX, true);
            }
            while (_end > _pending) {
                _meta(out, std::min(_block, _end - _pending), false);
            }
            _engine->flush(_w);
            _drain(out);
        }

        template<class Out>
        void finish(Out& out) noexcept {
            if (!_engine_ready) {
                _ready_up(_end, false);
            }
            while (_end - _pending > _block) {
                _meta(out, _block, false);
            }
            if (_end > _pending) {
                _meta(out, _end - _pending, true);
            } else {
                _engine->finish(_w);
            }
            _drain(out);
        }

        // A new stream: its data gathered first, as the first stream's
        // (the buffer and the engine kept)
        SGCL_API void reset() noexcept;

        // The plain memory the encoder holds besides its object: the
        // buffer (two windows and two meta-blocks at most), the bit
        // writer's bytes and the engine
        SGCL_INLINE_HOT size_t held_bytes() const noexcept {
            return (_buffer ? _capacity : 0) + _w.buf.capacity() + (_engine ? sizeof(BrotliEngine) + _engine->held_bytes() : 0);
        }

    private:
        template<class Out>
        void _drain(Out& out) noexcept {
            _w.drain(out);
        }

        // The buffer grown to hold `need`: twice what it held, at most its
        // full size
        SGCL_API void _grow(size_t need) noexcept;

        // The engine for this stream and the stream's header: at the end
        // (`size` known), both by the data's size; when the data passes the
        // window, both the options'; at a flush before it, the header the
        // options' window (the stream goes on) and the match finders made
        // for twice the data, grown with it (_meta). An engine of a stream
        // before is kept when it is for the same.
        SGCL_API void _ready_up(uint64_t size, bool flushing) noexcept;

        template<class Out>
        void _meta(Out& out, size_t k, bool last) noexcept {
            if (_engine->match_log() < _engine->window_log() && _written > (uint64_t(1) << _engine->match_log()) - 16) {
                // the match finders made for less than the data now: made
                // again for twice it, the history (all of it: the data is
                // within the stream's window) put in them
                _engine_hint = std::min<uint64_t>(_hint, 2 * _written);
                _engine->grow(_engine_hint, {_buffer.get() + _low, _origin + uint32_t(_low)}, _buffer.get() + _pending);
            }
            uint8_t* const src = _buffer.get() + _pending;
            _engine->compress(_w, {_buffer.get() + _low, _origin + uint32_t(_low)}, _pending - _low, src, k, last);
            _pending += k;
            _drain(out);
        }

        // The last window of what went out, and what has not, to the front
        SGCL_API void _slide() noexcept;

        BrotliSettings _s;
        uint64_t _hint = UINT64_MAX;          // the size the encoder was made for
        uint64_t _engine_hint = UINT64_MAX;   // the size the engine was made for
        unsigned _engine_stream_log = 0;      // and the stream's window it was given (0: its own)
        unsigned _header_log = 22;            // the options' window (the data's size when known)
        uint64_t _written = 0;                // the stream's bytes so far
        static constexpr uint64_t FirstFinder = uint64_t(4) << 10;   // a flushed stream's first match finders: for at least this much
        std::unique_ptr<BrotliEngine> _engine;
        BrotliBitWriter _w;
        size_t _window = 0;
        size_t _block = 0;
        size_t _capacity = 0;
        size_t _full = 0;        // the buffer's full size: two windows and two meta-blocks
        std::unique_ptr<uint8_t[]> _buffer;
        uint32_t _origin = 0;    // the index of the buffer's first byte
        size_t _low = 0;
        size_t _pending = 0;
        size_t _end = 0;
        bool _engine_ready = false;   // the engine made and the header written for this stream
    };
}
