//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/unique_ptr.h>
#include <sgcl/core/vector.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <type_traits>
#include <vector>

namespace sgcl::inline v1::compress::detail {
    // The memory a task's read or write is given. The operation may run on
    // the blocking pool (a stream with no async operation of its own, a
    // file read at an offset) and outlive the frame, or the object, of a
    // task let go of meanwhile: its bytes are managed and the slice it is
    // given holds them, so that the pool never writes into (or reads from)
    // freed memory (io's rule, io/detail/bytes.h). A thread's call is over
    // when it returns: its memory stays plain.

    // A managed block of N bytes, N a divisor of the page (whole pages).
    // A struct of its own rather than sgcl::array<byte, N>, whose type
    // carries an index sequence of N numbers: its name, in the type's
    // RTTI and in every symbol of the functions made for it, is some
    // 200 KB at 32 KB (three such blocks added 3.7 MB of text to a program)
    template<size_t N>
    struct ByteBlock {
        static_assert(config::page_size % N == 0, "a block of whole pages");
        byte bytes[N];

        SGCL_INLINE_HOT byte* data() noexcept {
            return bytes;
        }
    };

    // n managed bytes: up to Block, the smallest block that holds them of
    // 1 KB, 8 KB and Block bytes (a small zip entry's input takes no more);
    // past it, a managed vector's buffer (a gzip header or a pax record
    // past the block, a central directory)
    template<size_t Block>
    slice<byte> managed_bytes(size_t n) noexcept {
        static_assert(Block <= 32768, "a block the largest object holds");
        if constexpr (Block > 1024) {
            if (n <= 1024) {
                return managed_bytes<1024>(n);
            }
        }
        if constexpr (Block > 8192) {
            if (n <= 8192) {
                return managed_bytes<8192>(n);
            }
        }
        if (n <= Block) {
            tracked_ptr<ByteBlock<Block>> b = make_tracked<ByteBlock<Block>>();
            return slice<byte>(b, b->data(), n);
        }
        vector<byte> v(n);
        return v.as_slice();
    }

    // A reader's first input: the 1 KB rung of managed_bytes. A reader
    // made per short stream (a message, a small entry) reads it into the
    // smallest block and makes no more; a longer one grows by the rungs
    // (next_rung), a read that fills its room at a time
    inline constexpr size_t FirstInputBytes = 1024;

    // The size a reader's buffer of n bytes (its input, lzw's output) grows
    // to, below Block: the next block managed_bytes makes (1 KB, 8 KB,
    // Block), the whole of it, so that no rung leaves part of its block
    // unused
    template<size_t Block>
    constexpr size_t next_rung(size_t n) noexcept {
        return n < 1024 ? 1024 : n < 8192 && Block > 8192 ? 8192 : Block;
    }

    // The most capacity an in-memory result keeps (DESIGN 1016): twice its
    // size (the doubling's bound: the result bounds the growth), 8 times
    // the input the call was given (a decoder's guess from it: the input
    // bounds the guess, no DoS) and ResultRoomFloor, whichever is largest,
    // with a sixteenth on top for the allocator's size classes (a block a
    // sixteenth past the bytes asked for)
    inline constexpr size_t ResultRoomFloor = size_t(4) << 10;

    SGCL_INLINE_HOT constexpr size_t result_room(size_t size, size_t input) noexcept {
        const size_t most = std::max({size > SIZE_MAX / 2 ? SIZE_MAX : size * 2, input > SIZE_MAX / 8 ? SIZE_MAX : input * 8, ResultRoomFloor});
        return most > SIZE_MAX - most / 16 ? SIZE_MAX : most + most / 16;
    }

    // A decompression in memory sizes its result by a guess and grows it
    // by doubling; a room sized from a declared or content size, from
    // max_size (an LZ4 block's 257 times its input) or from a doubling far
    // past the result is given back here, cut to its size, past
    // result_room by vector's shrink_to_fit: the bytes copied once into a
    // block of their size. Within it (a size the data stated, the 4n and
    // 8n guesses, the doubling's last step) nothing is copied. One compare
    // a call, never a byte
    SGCL_INLINE_HOT void give_back_room(vector<byte>& v, size_t input) noexcept {
        if (v.capacity() > result_room(v.size(), input)) [[unlikely]] {
            v.shrink_to_fit();
        }
    }

    // A reader's input: managed memory of the reader's state, made by its
    // first read (room or managed_room) and grown or shrunk there, the bytes
    // held kept. The state is managed (a stream is a handle, DESIGN 872):
    // a stream let go of keeps its input until the sweep, counted by the
    // collector until then (RULES 3.2, pitfall 34), so the input is never
    // plain. A thread's read takes a span of it, a task's read a slice that
    // holds it while the read may run on the pool. Every byte is written
    // through room() or managed_room(), so the memory is made there;
    // before, data() points at nothing to read. release() lets it go when
    // the stream's work ends (its end, its first error, its close)
    template<size_t Block>
    class InputBuffer {
    public:
        SGCL_INLINE_HOT explicit InputBuffer(size_t n) noexcept
        : _size(n) {
        }

        SGCL_INLINE_HOT uint8_t* data() noexcept {
            return _made() ? reinterpret_cast<uint8_t*>(_block.data()) : &_none;
        }

        SGCL_INLINE_HOT size_t size() const noexcept {
            return _size;
        }

        // n bytes, the first `keep` of them kept
        void resize(size_t n, size_t keep) noexcept {
            if (n != _size && _made()) {
                _replace(n, keep);
            }
            _size = n;
        }

        // The bytes [from, from + n), for a thread's read into them, which
        // keeps nothing of them past the call
        SGCL_INLINE_HOT span<byte> room(size_t from, size_t n) noexcept {
            _make();
            return span<byte>(_block.data() + from, n);
        }

        // The same bytes for a task's read: a slice that holds them while
        // the read may run on the pool
        SGCL_INLINE_HOT slice<byte> managed_room(size_t from, size_t n) noexcept {
            _make();
            return _block.subslice(from, n);
        }

        // The memory let go of (the bytes held dropped); made again, of the
        // same size, by the next room
        SGCL_INLINE_HOT void release() noexcept {
            _block = slice<byte>();
        }

    private:
        SGCL_INLINE_HOT bool _made() const noexcept {
            return _block.owner() != nullptr;
        }

        SGCL_INLINE_HOT void _make() noexcept {
            if (!_made()) [[unlikely]] {
                _block = managed_bytes<Block>(_size);
            }
        }

        void _replace(size_t n, size_t keep) noexcept {
            auto s = managed_bytes<Block>(n);
            if (size_t k = std::min({keep, n, _block.size()})) {
                sgcl::detail::copy_bytes(s.data(), _block.data(), k);
            }
            _block = s;
        }

        slice<byte> _block;   // the managed bytes, and their owner (none before the first room)
        size_t _size;         // the size, made or not
        // lint-rules-grep: ok an address for data() before the memory is made, read and written by nobody (every byte goes through room()): a copy per image and per Block changes nothing
        static inline uint8_t _none = 0;
    };

    // The encoder's output where a task's write takes it from: a managed
    // block the bytes are appended to in place and given to the write as
    // they are, a slice of the block (no copy into a stage); grown by
    // doubling (the bytes so far copied then), kept from one write to the
    // next (1, 8, 32 KB, then doubling). The interface is the part of std::vector<uint8_t> the formats
    // and the encoder use: push_back, insert at the end, size, clear.
    class ManagedOutput {
    public:
        struct End {};

        SGCL_INLINE_HOT End end() const noexcept {
            return {};
        }

        SGCL_INLINE_HOT size_t size() const noexcept {
            return _n;
        }

        SGCL_INLINE_HOT bool empty() const noexcept {
            return _n == 0;
        }

        SGCL_INLINE_HOT void clear() noexcept {
            _n = 0;
        }

        SGCL_INLINE_HOT void push_back(uint8_t b) noexcept {
            _room(_n + 1);
            _block.data()[_n++] = byte(b);
        }

        template<class It>
        SGCL_INLINE_HOT void insert(End, It first, It last) noexcept {
            const size_t n = size_t(std::distance(first, last));
            _room(_n + n);
            std::copy(first, last, reinterpret_cast<uint8_t*>(_block.data()) + _n);
            _n += n;
        }

        SGCL_INLINE_HOT void append(const uint8_t* p, size_t n) noexcept {
            _room(_n + n);
            sgcl::detail::copy_bytes(_block.data() + _n, p, n);
            _n += n;
        }

        // Room for n more bytes written in place, where they begin (the
        // block's own memory, while nothing else is appended); end_at() the
        // output where the writing stopped
        SGCL_INLINE_HOT uint8_t* room(size_t n) noexcept {
            _room(_n + n);
            return reinterpret_cast<uint8_t*>(_block.data()) + _n;
        }

        SGCL_INLINE_HOT void end_at(const uint8_t* end) noexcept {
            _n = size_t(end - reinterpret_cast<const uint8_t*>(_block.data()));
        }

        // The bytes so far, owned by the block
        SGCL_INLINE_HOT slice<const byte> bytes() const noexcept {
            return slice<const byte>(_block).first(_n);
        }

    private:
        SGCL_INLINE_HOT void _room(size_t need) noexcept {
            if (need > _block.size()) {
                // 1, 8 or 32 KB, then the size doubled: an archive's small
                // entry (an empty deflated one: 2 bytes) took 32 KB each
                const size_t n = std::max(need, 2 * _block.size());
                slice<byte> grown = n <= 1024 ? managed_bytes<1024>(1024) : n <= 8192 ? managed_bytes<8192>(8192) : managed_bytes<32768>(std::max<size_t>(n, 32768));
                sgcl::detail::copy_bytes(grown.data(), _block.data(), _n);
                _block = grown;
            }
        }

        slice<byte> _block;
        size_t _n = 0;
    };

    SGCL_INLINE_HOT void append_bytes(ManagedOutput& out, const uint8_t* p, size_t n) noexcept {
        out.append(p, n);
    }

    SGCL_INLINE_HOT void append_byte(ManagedOutput& out, uint8_t b) noexcept {
        out.push_back(b);
    }

    SGCL_INLINE_HOT uint8_t* append_room(ManagedOutput& out, size_t n) noexcept {
        return out.room(n);
    }

    SGCL_INLINE_HOT void append_end(ManagedOutput& out, const uint8_t* end) noexcept {
        out.end_at(end);
    }

    // A writer's bytes for a task's write: copied into a managed block the
    // writer keeps, made by the first such write and reused by the ones
    // after, each of which is over before the next is staged. The block is
    // 1, 8 or 32 KB, the smallest that holds the write (a small entry of an
    // archive takes no more), and past 32 KB a buffer of the write's size;
    // it grows when a write needs more.
    class OutputStage {
    public:
        SGCL_INLINE_HOT slice<const byte> stage(const uint8_t* p, size_t n) noexcept {
            _room(n);
            sgcl::detail::copy_bytes(_block.data(), p, n);
            return _block.first(n);
        }

        SGCL_INLINE_HOT slice<const byte> stage(const std::vector<uint8_t>& v) noexcept {
            return stage(v.data(), v.size());
        }

        // Two pieces one after another, in one write
        SGCL_INLINE_HOT slice<const byte> stage(const std::vector<uint8_t>& a, span<const byte> b) noexcept {
            _room(a.size() + b.size());
            sgcl::detail::copy_bytes(_block.data(), a.data(), a.size());
            sgcl::detail::copy_bytes(_block.data() + a.size(), b.data(), b.size());
            return _block.first(a.size() + b.size());
        }

    private:
        SGCL_INLINE_HOT void _room(size_t n) noexcept {
            if (_block.size() < n) {
                n = std::max(n, 2 * _block.size());
                _block = n <= 1024 ? managed_bytes<1024>(1024) : n <= 8192 ? managed_bytes<8192>(8192) : managed_bytes<32768>(std::max<size_t>(n, 32768));
            }
        }

        slice<byte> _block;
    };

    // A coder's table, window or buffer in managed memory (DESIGN 885;
    // RULES 3.2: a long-lived block held by an object the collector
    // destroys is managed, so that the collector's trigger counts it — a
    // stream let go of before its work ended kept its coder's plain memory
    // until the sweep, unseen: 400 lz4 readers dropped mid-stream peaked at
    // 170-200 MB, DESIGN 872 point 5). Used where it costs nothing: the
    // Deflater's tables (flate, zlib, gzip), which a thread keeps between
    // its streams and its one-shots, so that a closed stream leaves no
    // garbage for the sweep; the other coders stay plain by measurement
    // (their members say why), counted into the trigger by their holders
    // since DESIGN 1417 (counted_engine.h). The coder
    // itself stays plain memory wherever it lies (a stream's state, a
    // thread's kept coder, a local of a one-shot) and holds the block's
    // vector through a unique_ptr — a root by its state, allowed anywhere
    // (RULES 3.2, 3.4), destroyed at once with the coder, on whichever
    // thread drops it, the buffer freed at the next sweep and counted
    // until then —
    // and reaches the elements by their plain address, as it did through
    // std::unique_ptr<T[]>: the coders' loops change nothing (RULES 3.5:
    // the address is read from the holder, never kept across a call that
    // may replace the block). T is trivial, without tracked words. The
    // buffer is a vector's, so that no size is bound to a page: a window of
    // 4 MB and a table of 12 KB take the same form.
    struct ForOverwrite {};

    // The first base of a thread_local that keeps a coder with managed
    // tables (the one-shots' and the streams' kept Deflater): its constructor makes
    // the thread's first contact with the library, so that the thread_local
    // is constructed after the thread's registration with the collector and
    // destroyed before it, while its coder's managed tables may still be
    // let go of (unique_ptr/README.md: a thread_local constructed before
    // the first contact outlives the registration)
    struct AfterRegistration {
        AfterRegistration() noexcept { (void)tracked_ptr<const void>(); }   // a constructor registers the thread
    };

    template<class T>
    class ManagedTable {
    public:
        static_assert(std::is_trivially_default_constructible_v<T> && std::is_trivially_destructible_v<T>, "a table of plain elements");

        ManagedTable() noexcept = default;

        // n elements, zeroed (as std::make_unique<T[]>(n) made them)
        SGCL_INLINE_HOT explicit ManagedTable(size_t n) noexcept {
            make(n);
        }

        // n elements, not zeroed (as new T[n] made them)
        SGCL_INLINE_HOT ManagedTable(ForOverwrite, size_t n) noexcept {
            make_for_overwrite(n);
        }

        ManagedTable(ManagedTable&& o) noexcept
        : _block(std::move(o._block))
        , _data(o._data)
        , _size(o._size) {
            o._data = nullptr;
            o._size = 0;
        }

        ManagedTable& operator=(ManagedTable&& o) noexcept {
            _block = std::move(o._block);
            _data = o._data;
            _size = o._size;
            o._data = nullptr;
            o._size = 0;
            return *this;
        }

        ManagedTable(const ManagedTable&) = delete;
        ManagedTable& operator=(const ManagedTable&) = delete;

        // The raw address zeroed, so that a dead slot or frame roots
        // nothing (RULES 3.5); the block goes with the unique_ptr
        ~ManagedTable() noexcept {
            *(T* volatile*)&_data = nullptr;
        }

        // n elements, zeroed; the old block let go of
        void make(size_t n) noexcept {
            _block = make_tracked<vector<T>>(n);
            _data = _block->data();
            _size = n;
        }

        // n elements, not zeroed (as new T[n] made them): every element is
        // written before it is read
        void make_for_overwrite(size_t n) noexcept {
            _block = make_tracked<vector<T>>();
            sgcl::detail::VectorOverwrite::resize(*_block, n);
            _data = _block->data();
            _size = n;
        }

        // n elements, the first min(n, size()) kept and the rest zeroed
        // (as std::vector<T>::resize(n) left them); the old block let go of
        void resize(size_t n) noexcept {
            if (n == _size) {
                return;
            }
            ManagedTable g(n);
            if (size_t k = std::min(n, _size)) {
                sgcl::detail::copy_bytes(g._data, _data, k * sizeof(T));
            }
            *this = std::move(g);
        }

        // The block let go of
        SGCL_INLINE_HOT void reset() noexcept {
            _block.reset();
            _data = nullptr;
            _size = 0;
        }

        SGCL_INLINE_HOT T* get() const noexcept {
            return _data;
        }

        SGCL_INLINE_HOT T* data() const noexcept {
            return _data;
        }

        SGCL_INLINE_HOT T* begin() const noexcept {
            return _data;
        }

        SGCL_INLINE_HOT T* end() const noexcept {
            return _data + _size;
        }

        SGCL_INLINE_HOT T& operator[](size_t i) const noexcept {
            return _data[i];
        }

        SGCL_INLINE_HOT size_t size() const noexcept {
            return _size;
        }

        SGCL_INLINE_HOT bool empty() const noexcept {
            return _size == 0;
        }

        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return _data != nullptr;
        }

    private:
        unique_ptr<vector<T>> _block;   // the managed block: a root by its state (RULES 3.2), its buffer counted by the collector
        T* _data = nullptr;             // the elements' address, read from the block when it is made
        size_t _size = 0;
    };
}
