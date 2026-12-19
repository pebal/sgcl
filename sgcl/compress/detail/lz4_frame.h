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
#include <sgcl/compress/detail/match_count.h>
#include <sgcl/compress/error.h>
#include <sgcl/compress/limits.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/vector.h>
#include <sgcl/hash/detail/xxhash.h>
#include <sgcl/hash/xxhash.h>
#include <sgcl/core/detail/bytes.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

// The LZ4 frame format (LZ4 Frame Format Description 1.6): a magic number,
// a descriptor (FLG: version 01, independent blocks, block checksums, the
// content size, a content checksum, a dictionary id; BD: the largest block,
// 64 KB to 4 MB; the fields FLG asks for; a byte of XXH32 over them), the
// blocks — four bytes of size, the high bit set for a block stored as it is
// — each with the XXH32 of its bytes when asked, an end mark of four zero
// bytes, and the XXH32 of the content when asked. Skippable frames
// (0x184D2A5x, a size, bytes) are passed over; the legacy frame of lz4 -l
// (0x184C2102, then blocks of 8 MB, each its compressed size alone, until
// the input ends or another frame begins) is read.
namespace sgcl::inline v1::compress::detail {
    inline constexpr uint32_t Lz4Magic = 0x184D2204u;
    inline constexpr uint32_t Lz4LegacyMagic = 0x184C2102u;
    inline constexpr uint32_t Lz4SkippableMagic = 0x184D2A50u;   // to 0x184D2A5F
    inline constexpr size_t Lz4LegacyBlock = size_t(8) << 20;
    inline constexpr uint32_t Lz4Stored = 0x80000000u;

    SGCL_INLINE_HOT constexpr size_t lz4_block_bytes(unsigned id) noexcept {
        return size_t(1) << (8 + 2 * id);   // 4: 64 KB, 5: 256 KB, 6: 1 MB, 7: 4 MB
    }

    SGCL_INLINE_HOT uint32_t lz4_le32(const uint8_t* p) noexcept {
        return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24;
    }

    SGCL_INLINE_HOT bool lz4_skippable(uint32_t magic) noexcept {
        return (magic & 0xFFFFFFF0u) == Lz4SkippableMagic;
    }

    template<class Out>
    SGCL_INLINE_HOT void lz4_put32(Out& out, uint32_t v) noexcept {
        const uint8_t b[4] = {uint8_t(v), uint8_t(v >> 8), uint8_t(v >> 16), uint8_t(v >> 24)};
        append_bytes(out, b, 4);
    }

    // The compressor of a level, its tables kept from one block (and one
    // call) to the next: indexes only ever grow, so an entry of an earlier
    // block or call is below the start of what may be matched and is never
    // followed, and nothing is cleared between them. `next` is the first
    // index never used; before it would pass 2^31 the tables are shifted
    // down (or cleared, where nothing before is wanted).
    class Lz4Engine {
    public:
        static constexpr uint32_t Rebase = uint32_t(1) << 31;

        SGCL_INLINE_HOT int level() const noexcept {
            return _level;
        }

        // Ready for the level: the tables of its kind made on first need
        SGCL_API void set_level(int level) noexcept;

        // The index a new stretch of n bytes may start at (with `keep`
        // bytes of history before it): the tables shifted when it would
        // pass 2^31
        SGCL_API uint32_t room(size_t n, size_t keep) noexcept;

        // Compresses [src, src + n); matches reach back to o.at, the
        // position o.index
        SGCL_INLINE_HOT uint8_t* compress(MatchOrigin o, const uint8_t* src, size_t n, uint8_t* dst) noexcept {
            const uint32_t end = o.of(src + n);
            if (end > next) {
                next = end;
            }
            if (_level < 2) {
                return _fast.compress(o, src, n, dst, _level < 0 ? -_level : 1);
            }
            if (_level == 2) {
                return _mid->compress(o, src, n, dst);
            }
            return _hc->compress(o, src, n, dst, _level);
        }

        // A dictionary's positions into the tables: [o.at, to), o.at the
        // position o.index
        SGCL_API void load(MatchOrigin o, const uint8_t* to) noexcept;

        // The tables of another engine of the same level (the state after a
        // dictionary, put back before each independent block)
        SGCL_API void copy_from(const Lz4Engine& o) noexcept;

        SGCL_API void clear() noexcept;

        // The plain memory the engine holds besides its object: the tables
        // of the middle level and the chains, made on first need
        SGCL_INLINE_HOT size_t held_bytes() const noexcept {
            return (_mid ? sizeof(Lz4Mid) + _mid->held_bytes() : 0) + (_hc ? sizeof(Lz4Hc) + _hc->held_bytes() : 0);
        }

        uint32_t next = 0;

    private:
        int _level = 1;
        Lz4Fast _fast;
        std::unique_ptr<Lz4Mid> _mid;
        std::unique_ptr<Lz4Hc> _hc;
    };

    // The engine of a whole compress in memory, lent by the thread as
    // LentDeflater's is (stream.h): kept from one call to the next, so that
    // a small compress neither allocates nor clears its tables. A call made
    // while it is out gets one of its own.
    class LentLz4Engine {
    public:
        SGCL_API explicit LentLz4Engine(int level) noexcept;

        LentLz4Engine(const LentLz4Engine&) = delete;
        LentLz4Engine& operator=(const LentLz4Engine&) = delete;

        SGCL_INLINE_HOT ~LentLz4Engine() {
            if (_kept_by) {
                _kept_by->lent = false;
            }
        }

        SGCL_INLINE_HOT Lz4Engine* operator->() const noexcept {
            return _engine;
        }

        SGCL_INLINE_HOT Lz4Engine& operator*() const noexcept {
            return *_engine;
        }

        // Room for a block compressed: the thread's, kept from call to
        // call up to 8 MB (a block of 4 MB and its bound), so that a call
        // neither allocates it nor faults its pages in again
        SGCL_API uint8_t* scratch(size_t n) noexcept;

    private:
        static constexpr size_t KeepBytes = size_t(8) << 20;

        struct Kept {
            std::unique_ptr<Lz4Engine> engine;
            std::unique_ptr<uint8_t[]> scratch;
            size_t scratch_size = 0;
            bool lent = false;
        };

        SGCL_API static Kept& _kept() noexcept;

        Lz4Engine* _engine = nullptr;
        std::unique_ptr<Lz4Engine> _own;
        std::unique_ptr<uint8_t[]> _own_scratch;
        Kept* _kept_by = nullptr;
    };

    // What the frame's writer takes from the options, checked
    struct Lz4Settings {
        int level = 1;
        unsigned block_id = 7;
        bool linked = false;
        bool block_checksum = false;
        bool content_checksum = true;
        uint32_t dictionary_id = 0;
        std::vector<uint8_t> dictionary;   // its last 64 KB
        const char* error = nullptr;

        template<class O>
        static Lz4Settings of(const O& o) noexcept {
            Lz4Settings s;
            s.level = o.level.value();
            s.block_id = unsigned(o.block_size);
            s.linked = o.linked_blocks;
            s.block_checksum = o.block_checksum;
            s.content_checksum = o.content_checksum;
            s.dictionary_id = o.dictionary_id;
            if (s.block_id < 4 || s.block_id > 7) {
                s.error = "a block size of kb64, kb256, mb1 or mb4";
            }
            const size_t n = o.dictionary.size();
            const size_t keep = std::min(n, Lz4Window);
            auto p = reinterpret_cast<const uint8_t*>(o.dictionary.data());
            s.dictionary.assign(p + (n - keep), p + n);
            return s;
        }
    };

    // The frame's header: FLG, BD, the content size when given, the
    // dictionary's id when not 0, the header's checksum
    template<class Out>
    void lz4_frame_header(Out& out, const Lz4Settings& s, const uint64_t* content_size) noexcept {
        uint8_t h[4 + 2 + 8 + 4 + 1];
        size_t k = 0;
        h[k++] = uint8_t(Lz4Magic);
        h[k++] = uint8_t(Lz4Magic >> 8);
        h[k++] = uint8_t(Lz4Magic >> 16);
        h[k++] = uint8_t(Lz4Magic >> 24);
        const size_t descriptor = k;
        h[k++] = uint8_t(0x40 | (s.linked ? 0 : 0x20) | (s.block_checksum ? 0x10 : 0) | (content_size ? 0x08 : 0) |
                         (s.content_checksum ? 0x04 : 0) | (s.dictionary_id ? 0x01 : 0));
        h[k++] = uint8_t(s.block_id << 4);
        if (content_size) {
            for (int i = 0; i < 8; ++i) {
                h[k++] = uint8_t(*content_size >> (8 * i));
            }
        }
        if (s.dictionary_id) {
            for (int i = 0; i < 4; ++i) {
                h[k++] = uint8_t(s.dictionary_id >> (8 * i));
            }
        }
        h[k] = uint8_t(hash::detail::xxh32(h + descriptor, k - descriptor, 0) >> 8);
        ++k;
        append_bytes(out, h, k);
    }

    // One block out: compressed into scratch, or stored when that is no
    // smaller; its size, its bytes, and its checksum when asked
    template<class Out>
    void lz4_put_block(Out& out, Lz4Engine& engine, uint8_t* scratch, MatchOrigin o, const uint8_t* src, size_t n,
                       bool checksum) noexcept {
        const uint8_t* end = engine.compress(o, src, n, scratch);
        size_t size = size_t(end - scratch);
        const uint8_t* data = scratch;
        uint32_t header = uint32_t(size);
        if (size >= n) {
            data = src;
            size = n;
            header = uint32_t(n) | Lz4Stored;
        }
        lz4_put32(out, header);
        append_bytes(out, data, size);
        if (checksum) {
            lz4_put32(out, hash::detail::xxh32(data, size, 0));
        }
    }

    // The frame's writer: what is written gathers in a window of the
    // history (64 KB) and a block, and goes out a block at a time; with a
    // dictionary, its last 64 KB stay before every independent block, and
    // the tables as they were after it are put back before each
    class Lz4FrameEncoder {
    public:
        static constexpr const char* name = "lz4";

        template<class O>
        explicit Lz4FrameEncoder(const O& o) noexcept
        : _s(Lz4Settings::of(o)) {
            if (_s.error) {
                return;
            }
            if (_s.level < -65537 || _s.level > 12) {
                _s.error = "a level of -65537..12";
                return;
            }
            _block = lz4_block_bytes(_s.block_id);
            _engine.set_level(_s.level);
            reset();
        }

        SGCL_INLINE_HOT const char* setup_error() const noexcept {
            return _s.error;
        }

        template<class Out>
        void start(Out& out, const uint64_t* content_size = nullptr) noexcept {
            lz4_frame_header(out, _s, content_size);
        }

        template<class Out>
        void write(const uint8_t* p, size_t n, Out& out) noexcept {
            if (_s.content_checksum) {
                _content.update(span<const byte>(reinterpret_cast<const byte*>(p), n));
            }
            while (n) {
                if (_fill + n > _room && _room < _block) {
                    _grow(_fill + n);
                }
                const size_t k = std::min(n, _room - _fill);
                sgcl::detail::copy_bytes(_window.get() + Lz4Window + _fill, p, k);
                _fill += k;
                p += k;
                n -= k;
                if (_fill == _block) {
                    _emit(out);
                }
            }
        }

        template<class Out>
        void flush(Out& out) noexcept {
            if (_fill) {
                _emit(out);
            }
        }

        template<class Out>
        void finish(Out& out) noexcept {
            flush(out);
            lz4_put32(out, 0);
            if (_s.content_checksum) {
                lz4_put32(out, _content.value());
            }
        }

        SGCL_API void reset() noexcept;

        // The plain memory the encoder holds besides its object: the window
        // and the block's compressed room, its engine's tables and the
        // engine kept with the dictionary
        SGCL_INLINE_HOT size_t held_bytes() const noexcept {
            return (_room ? Lz4Window + _room + lz4_bound(_room) + Lz4OutSlack : 0) + _s.dictionary.capacity()
                   + _engine.held_bytes() + (_with_dictionary ? sizeof(Lz4Engine) + _with_dictionary->held_bytes() : 0);
        }

    private:
        // The block's room grown to hold `need` bytes: twice what it held,
        // at least 16 KB, at most the block's size (the history and the
        // bytes so far kept); its compressed room with it
        SGCL_API void _grow(size_t need) noexcept;

        template<class Out>
        void _emit(Out& out) noexcept {
            uint8_t* const block = _window.get() + Lz4Window;
            if (!_s.linked && _with_dictionary) {
                _engine.copy_from(*_with_dictionary);
            } else if (_s.linked || !_s.dictionary.empty()) {
                _start = _engine.room(_fill, _history);
            } else {
                _start = _engine.room(_fill, 0);
            }
            // the history before the block, at the indexes before _start
            // (room keeps them: _start >= _history)
            const size_t back = _s.linked || !_s.dictionary.empty() ? _history : 0;
            const MatchOrigin o{block - back, _start - uint32_t(back)};
            lz4_put_block(out, _engine, _scratch.get(), o, block, _fill, _s.block_checksum);
            if (_s.linked) {
                // the last 64 KB of history and block before the next block
                // (the indexes go on from the block's end: the engine's next)
                const size_t keep = std::min(Lz4Window, _history + _fill);
                // move_bytes: a block shorter than the window lies inside
                // what is kept, so the two runs overlap
                sgcl::detail::move_bytes(_window.get() + Lz4Window - keep, block + _fill - keep, keep);
                _history = keep;
            }
            _fill = 0;
        }

        Lz4Settings _s;
        size_t _block = 0;
        size_t _room = 0;                       // the block's room so far (grown with the data, up to _block)
        std::unique_ptr<uint8_t[]> _window;    // [history of up to 64 KB | the block]
        std::unique_ptr<uint8_t[]> _scratch;   // a block compressed
        size_t _fill = 0;                       // the block's bytes so far
        size_t _history = 0;                    // the history's bytes before the block
        uint32_t _start = 0;                    // the block's first index
        Lz4Engine _engine;
        std::unique_ptr<Lz4Engine> _with_dictionary;
        hash::xxh32 _content;
    };

    // A whole compress in memory with no dictionary: the blocks straight
    // from the input, its history the input itself
    template<class Out>
    void lz4_compress_frame(Out& out, const Lz4Settings& s, const uint8_t* p, size_t n) noexcept {
        const uint64_t size = n;
        lz4_frame_header(out, s, &size);
        const size_t block = lz4_block_bytes(s.block_id);
        LentLz4Engine engine(s.level);
        uint8_t* const scratch = engine.scratch(lz4_bound(std::min(block, n)) + Lz4OutSlack);
        size_t at = 0;
        while (at < n) {
            const size_t k = std::min(block, n - at);
            const size_t keep = s.linked ? std::min(at, Lz4Window) : 0;
            const uint32_t start = engine->room(k, keep);
            const uint8_t* src = p + at;
            // room keeps the history's indexes: start >= keep
            const MatchOrigin o{src - keep, start - uint32_t(keep)};
            lz4_put_block(out, *engine, scratch, o, src, k, s.block_checksum);
            at += k;
        }
        lz4_put32(out, 0);
        if (s.content_checksum) {
            lz4_put32(out, hash::detail::xxh32(p, n, 0));
        }
    }

    // The most a block of the raw format takes (LZ4_MAX_INPUT_SIZE): its
    // 32-bit positions from the block's start reach no farther
    inline constexpr size_t Lz4BlockInputMax = 0x7E000000;

    // The raw block format in memory: one block, no frame (n at most
    // Lz4BlockInputMax, checked by the caller)
    SGCL_API vector<byte> lz4_compress_raw(const uint8_t* p, size_t n, int level, const std::vector<uint8_t>& dictionary) noexcept;

    // The frame's descriptor read from p (FLG onwards, `have` bytes there):
    // its size when whole, 0 when more is needed, or a failure
    struct Lz4Descriptor {
        bool linked = false;
        bool block_checksum = false;
        bool content_checksum = false;
        bool has_size = false;
        bool has_dictionary = false;
        unsigned block_id = 7;
        uint64_t content_size = 0;
        uint32_t dictionary_id = 0;
        size_t size = 0;   // FLG to the header's checksum

        // nullptr: read (size set, or 0 for more); else what is wrong
        SGCL_API const char* read(const uint8_t* p, size_t have, errc& code) noexcept;
    };

    // Whether a frame's dictionary id and the dictionary given agree: a
    // frame that names one needs one, and the id given, when not 0, must
    // be the frame's
    SGCL_INLINE_HOT const char* lz4_dictionary_check(const Lz4Descriptor& d, bool have_dictionary, uint32_t given_id) noexcept {
        if (d.has_dictionary && !have_dictionary) {
            return "lz4: the frame was made with a dictionary";
        }
        if (d.has_dictionary && given_id && given_id != d.dictionary_id) {
            return "lz4: the frame was made with another dictionary";
        }
        return nullptr;
    }

    // A whole decompress in memory with no dictionary: every frame, each
    // block decoded straight into the result, its history the result
    // itself. The result grows by doubling, up to the limit; a frame's
    // content size, when it gives one, sizes it at once
    SGCL_API expected<vector<byte>, error> lz4_decompress_all(const uint8_t* p, size_t n, const limits& l) noexcept;

    // The raw block format in memory: one block into at most max_size
    // bytes, its history the dictionary (put right before it)
    SGCL_API expected<vector<byte>, error> lz4_decompress_raw(const uint8_t* p, size_t n, size_t max_size, const std::vector<uint8_t>& dictionary) noexcept;

    // The streaming decoder: the frames one after another, a block decoded
    // into a window of the history (the dictionary, or the 64 KB before a
    // linked block) and the block, then handed out from there
    class Lz4FrameDecoder {
    public:
        static constexpr const char* name = "lz4";

        errc error = errc::corrupt;
        const char* error_text = nullptr;

        template<class O>
        Lz4FrameDecoder(const O& o, const limits& l) noexcept
        : _max_memory(l.max_memory)
        , _dictionary_id(o.dictionary_id) {
            const size_t n = o.dictionary.size();
            const size_t keep = std::min(n, Lz4Window);
            auto p = reinterpret_cast<const uint8_t*>(o.dictionary.data());
            _dictionary.assign(p + (n - keep), p + n);
            reset();
        }

        SGCL_API void reset() noexcept;

        SGCL_INLINE_HOT uint64_t offset() const noexcept {
            return _taken;
        }

        // The plain memory the decoder holds besides its object: the
        // window, a block gathered over the input and the dictionary
        SGCL_INLINE_HOT size_t held_bytes() const noexcept {
            return (_window ? Lz4Window + _room + Lz4OutSlack : 0) + _gathered + _dictionary.capacity();
        }

        SGCL_API CodecStatus decode(const uint8_t*& in, const uint8_t* end, bool final, uint8_t* out, size_t& pos, size_t cap) noexcept;

    private:
        enum class Stage : uint8_t {
            magic,
            skip_size,
            skip,
            descriptor,
            block_size,
            block_data,
            content_checksum,
            frame_end
        };

        // Up to n bytes of a header gathered in _head; true when there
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

        // The window for blocks of up to n bytes: [64 KB | n | slack]
        SGCL_API optional<CodecStatus> _make_window(size_t n) noexcept;

        // The window's block room for `need` bytes: the frame's block size
        // is believed only as far as the blocks reach (DESIGN 548 a, 560),
        // so it grows, doubling, up to it (never past it: `need` is at most
        // the block size); the history before it kept, and the `made`
        // bytes of a block decoded so far
        SGCL_API void _make_room(size_t need, size_t made = 0) noexcept;

        // Room for `want` bytes of a block gathered from the input: grown
        // with what arrived, doubling, never past the block (DESIGN 548 a)
        SGCL_API void _gather_room(size_t have, size_t want) noexcept;

        // The history a frame's first block sees: the dictionary
        SGCL_INLINE_HOT void _start_history() noexcept {
            const size_t d = _dictionary.size();
            if (d) {
                sgcl::detail::copy_bytes(_window.get() + Lz4Window - d, _dictionary.data(), d);
            }
            _history = d;
        }

        SGCL_API optional<CodecStatus> _decode_block(const uint8_t* data) noexcept;

        // After a block went out: the history the next block sees
        SGCL_API void _after_block() noexcept;

        uint64_t _max_memory;
        uint32_t _dictionary_id;
        std::vector<uint8_t> _dictionary;
        Stage _stage = Stage::magic;
        uint8_t _head[20];
        size_t _have = 0;
        Lz4Descriptor _desc;
        bool _legacy = false;
        bool _stored = false;
        uint64_t _skip = 0;
        uint64_t _frames = 0;
        uint64_t _taken = 0;
        uint64_t _produced = 0;
        size_t _block_size = 0;
        size_t _block_have = 0;
        uint64_t _block_at = 0;   // the block's first byte in the input
        size_t _block_capacity = 0;   // the frame's block size: no block makes more
        size_t _room = 0;             // the window's room for a block so far
        size_t _gathered = 0;         // _block's size so far
        std::unique_ptr<uint8_t[]> _window;
        std::unique_ptr<uint8_t[]> _block;
        size_t _history = 0;
        size_t _out_begin = 0;
        size_t _out_end = 0;
        hash::xxh32 _content;
    };
}
