//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/detail/array_base.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/maker.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/family.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/unique_ptr.h>

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::detail {}

namespace sgcl::inline v1::encoding::detail {
    using namespace sgcl::detail;
    // Characters in managed memory that grow: the block a reader of a
    // text format reads its input into, and the buffer a decoded token is
    // laid out in, both handed out as slices that hold them. The first
    // capacity is the io block (8 KB of array<byte, N>, eight to a
    // page, the pool io's buffers use); a text that outgrows it moves to a
    // managed buffer of twice the size, and so on — a token longer than
    // the block is the exception, never the rule. Growing keeps the
    // characters; a slice handed out before still holds the old buffer.
    class TextBuffer {
    public:
        using Block = array<byte, config::io_buffer_size>;

        SGCL_INLINE_HOT char* data() noexcept {
            return _data;
        }

        SGCL_INLINE_HOT const char* data() const noexcept {
            return _data;
        }

        SGCL_INLINE_HOT size_t size() const noexcept {
            return _size;
        }

        SGCL_INLINE_HOT size_t capacity() const noexcept {
            return _capacity;
        }

        SGCL_INLINE_HOT const tracked_ptr<const void>& owner() const noexcept {
            return _owner;
        }

        SGCL_INLINE_HOT void clear() noexcept {
            _size = 0;
        }

        // The size set by the caller that wrote into [size(), capacity())
        SGCL_INLINE_HOT void resize(size_t n) noexcept {
            _size = n;
        }

        SGCL_INLINE_HOT void push_back(char c) noexcept {
            if (_size == _capacity) {
                reserve(_size + 1);
            }
            _data[_size++] = c;
        }

        SGCL_INLINE_HOT void append(const char* p, size_t n) noexcept {
            if (n > _capacity - _size) {
                reserve(_size + n);
            }
            copy_bytes(_data + _size, p, n);
            _size += n;
        }

        SGCL_INLINE_HOT void append(std::string_view s) noexcept {
            append(s.data(), s.size());
        }

        // Room for n characters at least, what is there kept
        void reserve(size_t n) noexcept {
            if (n <= _capacity) {
                return;
            }
            if (_capacity == 0 && n <= config::io_buffer_size) {
                auto block = make_tracked<Block>();
                char* p = reinterpret_cast<char*>(block->data());
                _owner = std::move(block);
                _data = p;
                _capacity = config::io_buffer_size;
                return;
            }
            size_t capacity = std::max({n, _capacity * 2, size_t(config::io_buffer_size)});
            // all the buffer holds, read back from its header: the size
            // class's room, and past a page what its pages hold (a range
            // is whole pages anyway). Doubled from that, the capacities
            // stay on the classes and the pages: 16 KB went to a class of
            // 21.8 KB, 32 KB to one of 64 KB, and 64, 128 and 256 KB took
            // 2, 3 and 5 pages for 1, 2 and 4 pages of characters
            auto buffer = unique_ptr<char>(Maker<char[]>::make_tracked_data_in_whole_pages(capacity));
            char* p = buffer.get();
            copy_bytes(p, _data, _size);
            _owner = std::move(buffer);
            _data = p;
            _capacity = (reinterpret_cast<const ArrayBase*>(p) - 1)->capacity;
        }

        // The characters [from, size()) moved to the front
        SGCL_INLINE_HOT void drop_front(size_t from) noexcept {
            if (from) {
                // move_bytes: the two runs may overlap
                move_bytes(_data, _data + from, _size - from);
                _size -= from;
            }
        }

        SGCL_INLINE_HOT string_slice view(size_t from, size_t n) const noexcept {
            return sgcl::detail::SliceAccess::held(_owner, static_cast<const char*>(_data + from), n);
        }

    private:
        tracked_ptr<const void> _owner;
        char* _data = nullptr;
        size_t _size = 0;
        size_t _capacity = 0;
    };

    // counted: counted_block_resize and counted_block_free with _capacity (text_buffer.cpp)
    // Characters that grow, never handed out, in counted plain memory: a
    // working buffer kept from one call to the next by a holder the
    // collector destroys — the text a csv::writer gathers (CsvWriterCore),
    // the pieces of quoted-printable's encoder and decoder. The collector's
    // trigger counts the bytes (RULES 3.6 e, DESIGN 1399), so a holder let
    // go of with a large text brings its cycle, and the holder still frees
    // the block at once: a growth grows it in place where the system's
    // allocator can (the count moves by the difference alone), clear_keeping
    // gives the room back, the destructor frees what is left. Only in such
    // a holder: one call's working memory is never counted (RULES 3.6 d;
    // the buffers a reader's state keeps both on a synchronous parse's stack
    // and in a handle's state are ElementBlocks, whose holder chooses the
    // mode). Before DESIGN 1418 this was a managed block, taken only so that
    // the trigger would count it, which came back only by a sweep (DESIGN
    // 1394, 870 point 5). The first block is 256 bytes, then twice the size;
    // the appends are inline: one compare and a copy.
    class CharBuffer {
        // ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
        static void _abi_layout() noexcept {
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
            static_assert(sizeof(CharBuffer) == 24);
            static_assert(alignof(CharBuffer) == 8);
            static_assert(offsetof(CharBuffer, _data) == 0);
            static_assert(offsetof(CharBuffer, _size) == 8);
            static_assert(offsetof(CharBuffer, _capacity) == 16);
#pragma GCC diagnostic pop
        }
#endif
        // ABI layout end
    public:
        CharBuffer() noexcept = default;
        CharBuffer(const CharBuffer&) = delete;
        CharBuffer& operator=(const CharBuffer&) = delete;

        // The block goes with the move; the moved-from buffer is empty
        // (src/encoding/detail/text_buffer.cpp)
        SGCL_API CharBuffer(CharBuffer&& o) noexcept;
        SGCL_API CharBuffer& operator=(CharBuffer&& o) noexcept;

        ~CharBuffer() {
            if (_data) _let_go();
        }

        SGCL_INLINE_HOT void clear() noexcept {
            _size = 0;
        }

        // Emptied, and the room past `keep` bytes given back (DESIGN 561
        // (2)): one compare
        SGCL_INLINE_HOT void clear_keeping(size_t keep) noexcept {
            _size = 0;
            if (_capacity > keep) [[unlikely]] {
                _let_go();
            }
        }

        // The first n characters kept, the rest dropped (n <= size())
        SGCL_INLINE_HOT void truncate(size_t n) noexcept {
            _size = n;
        }

        SGCL_INLINE_HOT size_t size() const noexcept {
            return _size;
        }

        SGCL_INLINE_HOT size_t capacity() const noexcept {
            return _capacity;
        }

        SGCL_INLINE_HOT bool empty() const noexcept {
            return !_size;
        }

        SGCL_INLINE_HOT const char* data() const noexcept {
            return _data;
        }

        SGCL_INLINE_HOT std::string_view view() const noexcept {
            return std::string_view(_data, _size);
        }

        // Room for n characters at least, what is there kept
        SGCL_INLINE_HOT void reserve(size_t n) noexcept {
            if (n > _capacity) [[unlikely]] {
                _grow(n);
            }
        }

        SGCL_INLINE_HOT void push_back(char c) noexcept {
            if (_size == _capacity) [[unlikely]] {
                _grow(_size + 1);
            }
            _data[_size++] = c;
        }

        SGCL_INLINE_HOT void append(const char* p, size_t n) noexcept {
            if (n > _capacity - _size) [[unlikely]] {
                _grow(_size + n);
            }
            copy_bytes(_data + _size, p, n);
            _size += n;
        }

        SGCL_INLINE_HOT void append(std::string_view s) noexcept {
            append(s.data(), s.size());
        }

        SGCL_INLINE_HOT CharBuffer& operator+=(char c) noexcept {
            push_back(c);
            return *this;
        }

        SGCL_INLINE_HOT CharBuffer& operator+=(std::string_view s) noexcept {
            append(s.data(), s.size());
            return *this;
        }

    private:
        // A block of at least `need`, twice the old one at least: the
        // characters kept, grown in place where the system's allocator can
        // (src/encoding/detail/text_buffer.cpp)
        SGCL_API void _grow(size_t need) noexcept;

        // The block given back, the buffer empty
        SGCL_API void _let_go() noexcept;

        char* _data = nullptr;
        size_t _size = 0;
        size_t _capacity = 0;
    };
}
