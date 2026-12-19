//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/compress/detail/deflate.h>   // IWYU pragma: keep (append_bytes(std::vector<uint8_t>&, ...): the template's call over its output type finds it only where it is visible at the definition)
#include <sgcl/compress/detail/match_count.h>
#include <sgcl/compress/detail/zstd_block_encode.h>
#include <sgcl/compress/detail/zstd_decode.h>
#include <sgcl/compress/detail/zstd_match.h>
#include <sgcl/compress/detail/zstd_params.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/root_ptr.h>
#include <sgcl/hash/detail/xxhash.h>
#include <sgcl/hash/xxhash.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>

// Zstandard's frame encoder: the header (a single segment when the content's
// size is known and fits the window, else a window descriptor), blocks of up
// to 128 KB — compressed where that is smaller, one byte repeated where the
// block is one byte, raw otherwise — and the content's checksum. A block
// kept raw leaves the encoder's state as it was, as the decoder's is left.
namespace sgcl::inline v1::compress::detail {
    // The largest window_log of a stream's encoder (a writer, or compress
    // with a dictionary): its buffer of the dictionary, two windows and two
    // blocks keeps its indexes below 2^32 (audit compress-enc 4); compress
    // without a dictionary takes 31
    inline constexpr unsigned ZstdStreamWindowLogMax = 30;

    // What the encoder takes from the options, checked
    struct ZstdSettings {
        int level = 3;
        bool checksum = true;
        bool content_size = true;
        unsigned window_log = 0;
        bool write_dictionary_id = true;
        const char* error = nullptr;

        template<class O>
        static ZstdSettings of(const O& o) noexcept {
            ZstdSettings s;
            s.level = o.level.value();
            s.checksum = o.checksum;
            s.content_size = o.content_size;
            s.window_log = o.window_log;
            s.write_dictionary_id = o.write_dictionary_id;
            if (s.window_log && (s.window_log < 10 || s.window_log > 31)) {
                s.error = "a window_log of 10..31";
            }
            return s;
        }
    };

    // The frame's header
    template<class Out>
    void zstd_frame_header(Out& out, const ZstdSettings& s, unsigned window_log, const uint64_t* content_size, uint32_t dictionary_id) noexcept {
        uint8_t h[18];
        size_t k = 0;
        h[k++] = 0x28;
        h[k++] = 0xB5;
        h[k++] = 0x2F;
        h[k++] = 0xFD;
        const bool single = content_size && *content_size <= (uint64_t(1) << window_log);
        unsigned fcs = 0;
        if (content_size) {
            const uint64_t v = *content_size;
            fcs = v < 256 ? 0 : v < 65536 + 256 ? 1 : v <= 0xFFFFFFFFu ? 2 : 3;
            if (fcs == 0 && !single) {
                fcs = 1;   // without a single segment, flag 0 means no size at all
            }
        }
        const unsigned did = !dictionary_id ? 0 : dictionary_id < 256 ? 1 : dictionary_id < 65536 ? 2 : 3;
        h[k++] = uint8_t((content_size ? fcs : 0) << 6 | (single ? 0x20 : 0) | (s.checksum ? 0x04 : 0) | did);
        if (!single) {
            h[k++] = uint8_t((window_log - 10) << 3);
        }
        const unsigned did_bytes = did == 0 ? 0 : did == 1 ? 1 : did == 2 ? 2 : 4;
        for (unsigned i = 0; i < did_bytes; ++i) {
            h[k++] = uint8_t(dictionary_id >> (8 * i));
        }
        if (content_size) {
            uint64_t v = *content_size;
            const unsigned bytes = fcs == 0 ? 1 : fcs == 1 ? 2 : fcs == 2 ? 4 : 8;
            if (fcs == 1) {
                v -= 256;
            }
            for (unsigned i = 0; i < bytes; ++i) {
                h[k++] = uint8_t(v >> (8 * i));
            }
        }
        append_bytes(out, h, k);
    }

    // The engine of a frame: the match finder, the state the decoder will
    // mirror, the room of a block's sequences and literals and of its output
    struct ZstdEngine {
        ZstdMatcher matcher;
        ZstdEncodeState state;
        ZstdBlockWork work;
        std::unique_ptr<ZstdSequence[]> seqs;    // a block's: at most one every three bytes
        std::unique_ptr<uint8_t[]> literals;
        std::unique_ptr<uint8_t[]> block;        // its output
        size_t block_room = 0;   // the largest block the three hold
        uint32_t next = 0;   // the first index never used
        bool raw_literals = false;   // the negative levels: literals left raw (faster, as zstd --fast)

        // The plain memory the engine holds besides its object: the match
        // finder's, the block work's and the rooms of a block's sequences,
        // literals and output
        SGCL_INLINE_HOT size_t held_bytes() const noexcept {
            return matcher.held_bytes() + work.held_bytes()
                   + (block_room ? (block_room / 3 + 1) * sizeof(ZstdSequence) + block_room + ZstdOutSlack + 5 * block_room + 4096 : 0);
        }

        // Room for a block of n bytes: sized by the blocks that came, not
        // by the largest a block may be (a short input's are short)
        SGCL_INLINE_HOT void reserve(size_t n) noexcept {
            if (n > block_room) {
                _grow(n);
            }
        }

        // One block [src, src + n), its history from o.at (the position
        // o.index), written as a block of the frame (last says whether it ends it)
        template<class Out>
        void compress(Out& out, MatchOrigin o, const uint8_t* src, size_t n, bool last) noexcept {
            const uint32_t end = o.of(src + n);
            if (end > next) {
                next = end;
            }
            auto header = [&](unsigned type, size_t size) noexcept {
                const uint32_t v = uint32_t(last) | type << 1 | uint32_t(size) << 3;
                const uint8_t b[3] = {uint8_t(v), uint8_t(v >> 8), uint8_t(v >> 16)};
                append_bytes(out, b, 3);
            };
            if (n == 0) {
                header(0, 0);
                return;
            }
            bool same = true;
            for (size_t i = 1; i < n && same; ++i) {
                same = src[i] == src[0];
            }
            if (same && n > 3) {
                header(1, n);
                append_bytes(out, src, 1);
                return;
            }
            uint32_t rep[3] = {state.rep[0], state.rep[1], state.rep[2]};
            reserve(n);
            ZstdSink sink {seqs.get(), literals.get()};
            matcher.parse(o, src, n, rep, sink);
            const size_t count = size_t(sink.seq - seqs.get());
            const size_t lit_count = size_t(sink.lit - literals.get());
            const size_t size = zstd_write_block(seqs.get(), count, literals.get(), lit_count, state, work, block.get(), raw_literals);
            if (size >= n) {
                // kept raw: the decoder's state does not move
                header(0, n);
                append_bytes(out, src, n);
                return;
            }
            zstd_commit_block(count, rep, state, work);
            header(2, size);
            append_bytes(out, block.get(), size);
        }

        // The index a stretch of n bytes may start at, with `keep` bytes of
        // history before it: the tables shifted down before 2^31
        // (ZstdMatcher::rebase_at)
        SGCL_API uint32_t room(size_t n, size_t keep) noexcept;

    private:
        // twice the room, at least n, at most a whole block
        SGCL_API void _grow(size_t n) noexcept;
    };

    // A whole compress in memory with no dictionary: the blocks straight
    // from the input, its history the input itself
    template<class Out>
    void zstd_compress_frame(Out& out, const ZstdSettings& s, const uint8_t* p, size_t n) noexcept {
        const uint64_t size = n;
        // the tables and the window by the input's size, written in the header or not
        const ZstdParams params = zstd_params(s.level, size, s.window_log);
        zstd_frame_header(out, s, params.window_log, s.content_size ? &size : nullptr, 0);
        std::unique_ptr<ZstdEngine> engine(new ZstdEngine);
        engine->matcher.configure(params);
        engine->raw_literals = s.level < 0;
        const size_t window = size_t(1) << params.window_log;
        const size_t block_max = std::min(window, ZstdBlockMax);
        size_t at = 0;
        do {
            const size_t k = std::min(block_max, n - at);
            const size_t keep = std::min(at, window);
            const uint32_t start = engine->room(k, keep);
            const uint8_t* src = p + at;
            // the input before src as the history; past rebase_at the
            // indexes were shifted beyond the input's start, and the history
            // begins at the position 0 (audit compress-enc 2)
            engine->compress(out, MatchOrigin::history(p, src, start), src, k, at + k == n);
            at += k;
        } while (at < n);
        if (s.checksum) {
            const uint32_t c = uint32_t(hash::detail::xxh64(p, n, 0));
            const uint8_t b[4] = {uint8_t(c), uint8_t(c >> 8), uint8_t(c >> 16), uint8_t(c >> 24)};
            append_bytes(out, b, 4);
        }
    }

    // The encoder's state at the start of a frame made with a dictionary of
    // zstd's format: its offsets, its Huffman table (for literals that use
    // the table before) and its three tables (for the mode "the one before")
    SGCL_API void zstd_state_from_dictionary(const ZstdDictionaryData& d, ZstdEncodeState& st) noexcept;

    // The frame's writer: what is written gathers in a buffer of the
    // dictionary, the history and up to two blocks; a block goes out when a
    // byte past it has come (the last block is marked only at the close),
    // all of it at a flush; when the buffer fills, its last window moves to
    // the front. Until the data passes the window (or a flush), nothing is
    // coded: the buffer grows with it, doubling, and the match finder, the
    // engine and the header's window are made at that point, by the data's
    // size when the close comes first, so that a short stream costs what
    // it holds, not the level's window and tables.
    class ZstdFrameEncoder {
    public:
        static constexpr const char* name = "zstd";

        template<class O>
        explicit ZstdFrameEncoder(const O& o, uint64_t size_hint = UINT64_MAX) noexcept
        : _s(ZstdSettings::of(o))
        , _dictionary(ZstdDictionaryAccess::get(o.dictionary))
        , _hint(size_hint) {
            if (_s.error) {
                return;
            }
            if (_s.window_log > ZstdStreamWindowLogMax) {
                _s.error = "a window_log of 10..30 in a writer or with a dictionary";
                return;
            }
            const int level = _s.level;
            if (level < -131072 || level > 22 || level == 0) {
                _s.error = "a level of -131072..-1 or 1..22";
                return;
            }
            _ds = _dictionary ? _dictionary->content_size() : 0;
            reset();
        }

        SGCL_INLINE_HOT const char* setup_error() const noexcept {
            return _s.error;
        }

        // The frame's header waits for the encoder's window (the first
        // block, a flush or the close): only its content size is taken here
        template<class Out>
        void start(Out&, const uint64_t* content_size = nullptr) noexcept {
            _sized = content_size && _s.content_size;
            _content_size = _sized ? *content_size : 0;
        }

        template<class Out>
        void write(const uint8_t* p, size_t n, Out& out) noexcept {
            if (_s.checksum) {
                _hasher.update(span<const byte>(reinterpret_cast<const byte*>(p), n));
            }
            while (n) {
                // the buffer grows with the data up to its full size (before
                // the engine is made, nothing is coded: it is all gathered);
                // at its full size, the history slides to the front
                if (_end + n + ZstdOutSlack > _capacity && _capacity < _full) {
                    _grow(_end + n + ZstdOutSlack);
                }
                if (_ready && _capacity == _full && _end + _block_max + ZstdOutSlack > _capacity) {
                    _slide();
                }
                const size_t room = _capacity - ZstdOutSlack - _end;
                const size_t k = std::min(n, room);
                sgcl::detail::copy_bytes(_buffer.get() + _end, p, k);
                _end += k;
                _written += k;
                p += k;
                n -= k;
                if (!_ready) {
                    if (_end - _ds <= _window) {
                        continue;
                    }
                    _ready_up(out, UINT64_MAX, false);
                }
                // whole blocks with a byte after them go out
                while (_end - _pending > _block_max) {
                    _block(out, _block_max, false);
                }
            }
        }

        template<class Out>
        void flush(Out& out) noexcept {
            if (!_ready) {
                _ready_up(out, UINT64_MAX, true);
            }
            while (_end > _pending) {
                _block(out, std::min(_block_max, _end - _pending), false);
            }
        }

        template<class Out>
        void finish(Out& out) noexcept {
            if (!_ready) {
                _ready_up(out, _end - _ds, false);
            }
            while (_end - _pending > _block_max) {
                _block(out, _block_max, false);
            }
            _block(out, _end - _pending, true);
            if (_s.checksum) {
                const uint32_t c = uint32_t(_hasher.value());
                const uint8_t b[4] = {uint8_t(c), uint8_t(c >> 8), uint8_t(c >> 16), uint8_t(c >> 24)};
                append_bytes(out, b, 4);
            }
        }

        // A new stream: its data gathered first, as the first stream's
        // (the buffer and the engine kept)
        SGCL_API void reset() noexcept;

        // The plain memory the encoder holds besides its object: its
        // buffer (the dictionary, the windows and the blocks) and its
        // engine
        SGCL_INLINE_HOT size_t held_bytes() const noexcept {
            return (_buffer ? _capacity : 0) + (_engine ? sizeof(ZstdEngine) + _engine->held_bytes() : 0);
        }

    private:
        // The parameters for a stream of `size` bytes (UINT64_MAX: not
        // known); with a dictionary the window covers it too, so that a
        // short input reaches all of it
        SGCL_API ZstdParams _params_for(uint64_t size) const noexcept;

        // The engine's parameters (its window, its blocks)
        SGCL_API void _use(const ZstdParams& p) noexcept;

        SGCL_INLINE_HOT size_t _capacity_for(size_t window, size_t block) const noexcept {
            return _ds + 2 * window + 2 * block + ZstdOutSlack;
        }

        // The buffer grown to hold `need`: twice what it held, at most its
        // full size
        SGCL_API void _grow(size_t need) noexcept;

        // The engine for this stream and the frame's header: at the close
        // (`size` known), both by the data's size; when the data passes the
        // window, both the options'; at a flush before it, the header the
        // options' window (the stream goes on) and the match finder made
        // for twice the data, grown with it (_block)
        template<class Out>
        void _ready_up(Out& out, uint64_t size, bool flushing) noexcept {
            if (size != UINT64_MAX) {
                _use(_params_for(size));
                _header_log = _params.window_log;
            } else if (flushing) {
                _use(_params_for(std::max<uint64_t>(2 * _written, FirstFinder)));
            }
            if (!_buffer) {
                _grow(ZstdOutSlack);   // a stream closed with no data
            }
            if (!_engine) {
                _engine.reset(new ZstdEngine);
            }
            _engine->matcher.configure(_params);   // the tables emptied too
            _engine->raw_literals = _s.level < 0;
            const uint32_t id = _dictionary && _s.write_dictionary_id ? _dictionary->id : 0;
            zstd_frame_header(out, _s, _header_log, _sized ? &_content_size : nullptr, id);
            // the indexes go on from where the last stream left them
            _origin = _engine->room(_full, 0);
            if (_ds) {
                _engine->matcher.load({_buffer.get(), _origin}, _buffer.get() + _ds);
                zstd_state_from_dictionary(*_dictionary, _engine->state);
            } else {
                _engine->state.reset();
            }
            _engine->next = _origin + uint32_t(_ds);
            _ready = true;
        }

        template<class Out>
        void _block(Out& out, size_t k, bool last) noexcept {
            if (_params.window_log < _header_log && _written + _ds > (uint64_t(1) << _params.window_log)) {
                // the match finder made for less than the data now (after a
                // flush): made again for twice it, the history (all of it:
                // the data is within the frame's window) put in it
                _use(_params_for(2 * _written));
                _engine->matcher.configure(_params);
                if (_pending - _low >= 8) {
                    _engine->matcher.load({_buffer.get() + _low, _origin + uint32_t(_low)}, _buffer.get() + _pending);
                }
            }
            uint8_t* const src = _buffer.get() + _pending;
            _engine->compress(out, {_buffer.get() + _low, _origin + uint32_t(_low)}, src, k, last);
            _pending += k;
        }

        // The last window of what went out, and what has not, to the front
        SGCL_API void _slide() noexcept;

        ZstdSettings _s;
        root_ptr<ZstdDictionaryData> _dictionary;   // a root: the encoder lives outside the managed heap
        uint64_t _hint = UINT64_MAX;   // the size the encoder was made for
        size_t _ds = 0;          // the dictionary's content, at the buffer's front
        ZstdParams _params {};
        size_t _window = 0;
        size_t _block_max = 0;
        size_t _capacity = 0;
        size_t _full = 0;        // the buffer's full size: the dictionary, two windows and two blocks
        unsigned _header_log = 10;   // the window the frame's header names
        uint64_t _written = 0;   // the stream's bytes so far
        static constexpr uint64_t FirstFinder = uint64_t(4) << 10;   // a flushed stream's first match finder: for at least this much
        std::unique_ptr<uint8_t[]> _buffer;
        std::unique_ptr<ZstdEngine> _engine;
        uint32_t _origin = 0;    // the index of the buffer's first byte
        size_t _low = 0;         // the history from here
        size_t _pending = 0;     // the bytes not yet in a block from here
        size_t _end = 0;         // the end of what was written
        uint64_t _content_size = 0;
        bool _sized = false;
        bool _ready = false;     // the engine made and the header written for this stream
        hash::xxh64 _hasher;
    };
}
