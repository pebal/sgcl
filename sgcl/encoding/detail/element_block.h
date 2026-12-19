//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/os.h>   // memory_refused

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <new>
#include <type_traits>

namespace sgcl::inline v1::detail {}

namespace sgcl::inline v1::encoding::detail {
    using namespace sgcl::detail;
    // Counted plain memory (DESIGN 1399, 1418; src/core/detail/counted_memory.h)
    // for the blocks of the buffers below in their counted mode: a block of
    // `count` elements of `size` bytes, taken, grown or shrunk (its first
    // min(old, new) elements kept) and given back, each with the bytes it was
    // taken with, the bytes counted into the collector's trigger. The
    // library's (src/encoding/detail/text_buffer.cpp): the header of the
    // counted allocator lies in src/, which no public header includes (core
    // is frozen, DESIGN 1281), so the growth and the release of a buffer in
    // a public header go out of line, a call each, and its appends stay
    // inline. A count past what size_t holds ends the program as refused
    // memory does (os::memory_refused): nothing here throws
    [[nodiscard]] SGCL_API void* counted_block(size_t count, size_t size) noexcept;
    [[nodiscard]] SGCL_API void* counted_block_resize(void* p, size_t old_count, size_t new_count, size_t size) noexcept;
    SGCL_API void counted_block_free(void* p, size_t count, size_t size) noexcept;

    // A holder's blocks as its tests read them (tests/encoding/counted_forms.cpp,
    // counted_holders.cpp): how many are in the counted mode, and the bytes
    // each counted block held now asked for of the counted allocator (the
    // first eight named), from which a test of a holder let go of bounds what
    // the system's allocator gives them (tests/common/let_go_plain.h)
    struct BlockReport {
        uint32_t counted = 0;   // the blocks in the counted mode
        uint32_t taken = 0;     // the counted blocks held now
        size_t bytes[8] = {};

        // a block's mode and, when it holds one, its counted block's bytes
        // (src/encoding/detail/text_buffer.cpp)
        SGCL_API void add(bool in_counted_mode, size_t block) noexcept;
    };

    // A growing array of plain data (no tracked word, nothing to destroy):
    // what a writing of JSON or XML keeps beside its text (JsonOut, XmlOut:
    // the levels open, the names of the elements open, the attributes of the
    // open tag and their index) and the working arrays a reader keeps from
    // call to call (json's keys of the objects open and its levels, csv's
    // ends of a record's fields, xml's places of a tag's attributes). The
    // block doubles, and is held in one of two modes, chosen by its holder
    // before the first element (DESIGN 870 point 5, 1418):
    //   - plain memory of the ordinary allocator, the default: the working
    //     memory of one call (RULES 3.6 d) — the writings json::to_string,
    //     stringify and xml::to_string, whose blocks the thread lends with
    //     the text from a pool of its own (JsonLent, XmlLent: lend,
    //     give_back), and the reader's state a synchronous parse keeps on
    //     its stack;
    //   - counted plain memory (make_counted()): the holder is one the
    //     collector destroys (a json::writer's or xml::writer's state, a
    //     reader's state a handle or a task's frame holds), which keeps the
    //     block from call to call. The collector's trigger counts its bytes
    //     (RULES 3.6 e), so holders let go of with their blocks bring their
    //     cycle, and the holder still frees, shrinks and reuses the block
    //     at once: a growth gives the old block back, as clear_keeping and
    //     shrink_keeping give the room back, and the destructor frees what
    //     is left. Before DESIGN 1418 this mode was a managed block, taken
    //     only so that the trigger would count it, which came back only by a
    //     sweep (DESIGN 1394).
    // The elements are written and read in place through the block's
    // address; only the growth and the release tell the two modes apart.
    // `Inline` elements, when given, lie in the object itself and are used
    // first: a shallow writing (a writer made per document, a value of a few
    // levels) makes no block at all; the block comes past them.
    template<class T, size_t Inline = 0>
        requires(std::is_trivially_copyable_v<T> && std::is_trivially_destructible_v<T>)
    class ElementBlock {   // counted: in the mode make_counted sets, through counted_block, _resize and _free
    public:
        ElementBlock() noexcept {
            if constexpr (Inline > 0) {
                _data = _inline;
                _capacity = Inline;
            }
        }

        ElementBlock(const ElementBlock&) = delete;
        ElementBlock& operator=(const ElementBlock&) = delete;

        // A counted block given back; and the inline elements zeroed, word
        // by word, with volatile stores when they may hold an address (no
        // number, aligned as a pointer: an open element's name where a tree
        // holds it), which a dead frame of to_string would keep otherwise
        // (RULES 3.5, DESIGN 879). A block in either mode is plain memory:
        // no address of a managed block is left to zero
        ~ElementBlock() {
            if (_own) {
                counted_block_free(_own, _capacity, sizeof(T));
            }
            if constexpr (Inline > 0 && !std::is_arithmetic_v<T> && alignof(T) >= alignof(uintptr_t)) {
                constexpr size_t Words = sizeof(T) * Inline / sizeof(uintptr_t);
                volatile uintptr_t* w = reinterpret_cast<volatile uintptr_t*>(static_cast<void*>(&_inline));
                for (size_t i = 0; i < Words; ++i) {
                    w[i] = 0;
                }
            }
        }

        // The blocks counted from here on (a holder the collector destroys,
        // before anything is written)
        SGCL_INLINE_HOT void make_counted() noexcept {
            _counted = true;
        }

        // The block's mode and its counted block, if any, into a report (the
        // tests' check of a holder's blocks: BlockReport)
        void report(BlockReport& r) const noexcept {
            r.add(_counted, _own ? _capacity * sizeof(T) : 0);
        }

        SGCL_INLINE_HOT size_t size() const noexcept {
            return _size;
        }

        SGCL_INLINE_HOT bool empty() const noexcept {
            return !_size;
        }

        SGCL_INLINE_HOT size_t capacity() const noexcept {
            return _capacity;
        }

        SGCL_INLINE_HOT T& operator[](size_t i) noexcept {
            return _data[i];
        }

        SGCL_INLINE_HOT const T& operator[](size_t i) const noexcept {
            return _data[i];
        }

        SGCL_INLINE_HOT T* data() noexcept {
            return _data;
        }

        SGCL_INLINE_HOT const T* data() const noexcept {
            return _data;
        }

        SGCL_INLINE_HOT T& back() noexcept {
            return _data[_size - 1];
        }

        SGCL_INLINE_HOT const T& back() const noexcept {
            return _data[_size - 1];
        }

        SGCL_INLINE_HOT void push_back(const T& v) noexcept {
            if (_size == _capacity) [[unlikely]] {
                _grow(_size + 1);
            }
            std::construct_at(_data + _size, v);
            ++_size;
        }

        // n elements at the end, copied (plain data: as vector copies such
        // elements; the names of XML's elements and attributes)
        SGCL_INLINE_HOT void append(const T* p, size_t n) noexcept {
            if (n > _capacity - _size) [[unlikely]] {
                _grow(_size + n);
            }
            copy_bytes(static_cast<void*>(_data + _size), p, n * sizeof(T));
            _size += n;
        }

        SGCL_INLINE_HOT void pop_back() noexcept {
            --_size;
        }

        // Back to the first n elements (n <= size())
        SGCL_INLINE_HOT void truncate(size_t n) noexcept {
            _size = n;
        }

        SGCL_INLINE_HOT void clear() noexcept {
            _size = 0;
        }

        // n elements: the first min(size(), n) kept, the ones past the old
        // size each v (json's tables of keys, zeroed slots)
        void resize(size_t n, const T& v) noexcept {
            if (n > _capacity) {
                _grow(n);
            }
            for (size_t i = _size; i < n; ++i) {
                std::construct_at(_data + i, v);
            }
            _size = n;
        }

        // n elements, each v: the old ones dropped, the room grown if it is
        // less (nothing copied)
        void assign(size_t n, const T& v) noexcept {
            _size = 0;
            if (n > _capacity) {
                _grow(n);
            }
            for (size_t i = 0; i < n; ++i) {
                std::construct_at(_data + i, v);
            }
            _size = n;
        }

        // Emptied, and the block given back when it holds more than `keep`
        // bytes (DESIGN 561 (2), as CharBuffer::clear_keeping and
        // detail::clear_buffer): one compare
        SGCL_INLINE_HOT void clear_keeping(size_t keep) noexcept {
            _size = 0;
            if (_capacity * sizeof(T) > keep) [[unlikely]] {
                _let_go();
            }
        }

        // The room past `keep` bytes given back, the elements kept (a
        // writer's flush, as its text gives its room past an io block back,
        // DESIGN 561 (2), 879): a block of more than twice what they need —
        // their size, or keep bytes of elements when they are fewer — goes
        // back to the inline elements or to a block of that need. Rare: out
        // of line
        SGCL_NOINLINE void shrink_keeping(size_t keep) noexcept {
            if (_data == _first()) {
                return;
            }
            const size_t need = std::max(_size, keep / sizeof(T));
            if (_capacity <= 2 * need) {
                return;
            }
            if (need <= Inline) {
                if constexpr (Inline > 0) {
                    if (_size) {
                        copy_bytes(static_cast<void*>(_inline), _data, _size * sizeof(T));
                    }
                }
                _let_go_block();
                return;
            }
            _grow_to(need);
        }

        // A plain block lent to the stack (JsonLent, XmlLent), empty; and
        // the plain block given back out of it, with its capacity (none, 0,
        // while the inline elements serve). A stack of plain blocks only: a
        // counted one is never lent nor given back
        SGCL_INLINE_HOT void lend(std::unique_ptr<T[]> block, size_t capacity) noexcept {
            _size = 0;
            if (block) {
                _lent = std::move(block);
                _data = _lent.get();
                _capacity = capacity;
            }
        }

        SGCL_INLINE_HOT std::unique_ptr<T[]> give_back(size_t& capacity) noexcept {
            capacity = _lent ? _capacity : 0;
            _size = 0;
            _data = _first();
            _capacity = Inline;
            return std::move(_lent);
        }

    private:
        SGCL_INLINE_HOT T* _first() noexcept {
            if constexpr (Inline > 0) {
                return _inline;
            } else {
                return nullptr;
            }
        }

        // Empty, and back to the inline elements, the block given back
        SGCL_NOINLINE void _let_go() noexcept {
            _size = 0;
            _let_go_block();
        }

        // The block given back, the elements (if any) in the inline ones
        // already: back to them
        void _let_go_block() noexcept {
            if (_own) {
                counted_block_free(_own, _capacity, sizeof(T));
                _own = nullptr;
            }
            _lent.reset();
            _data = _first();
            _capacity = Inline;
        }

        // A block of room for `need` elements at least, twice the old one
        // at least, in the stack's mode (_grow_to). Rare: out of line
        SGCL_NOINLINE void _grow(size_t need) noexcept {
            _grow_to(std::max({need, _capacity * 2, MinCapacity}));
        }

        // A block of `capacity` elements, in the stack's mode, the elements
        // kept (plain data: copied as vector copies such elements) and the
        // old block given back at once: counted, grown or shrunk in place
        // where the system's allocator can (counted_block_resize counts the
        // difference alone, so a doubling never makes the count dip below
        // what the holder holds); plain, a block of new[] (the blocks the
        // thread lends are new[]'s). Refused memory ends the program with a
        // diagnostic (RULES §5: detail::os::memory_refused, never bad_alloc)
        void _grow_to(size_t capacity) noexcept {
            if (_counted) {
                if (_own) {
                    _own = static_cast<T*>(counted_block_resize(_own, _capacity, capacity, sizeof(T)));
                } else {
                    _own = static_cast<T*>(counted_block(capacity, sizeof(T)));
                    if (_size) {
                        copy_bytes(static_cast<void*>(_own), _data, _size * sizeof(T));
                    }
                }
                _data = _own;
                _capacity = capacity;
                return;
            }
            std::unique_ptr<T[]> more(new (std::nothrow) T[capacity]);
            if (!more) [[unlikely]] {
                sgcl::detail::os::memory_refused("a writing's levels or names", capacity * sizeof(T));
            }
            if (_size) {
                copy_bytes(static_cast<void*>(more.get()), _data, _size * sizeof(T));
            }
            _data = more.get();
            _lent = std::move(more);
            _capacity = capacity;
        }

        // The first block: 64 bytes of elements, at least 4
        static constexpr size_t MinCapacity = sizeof(T) >= 16 ? 4 : 64 / sizeof(T);

        // An empty member when Inline is 0
        struct None {};

        T* _data = nullptr;          // the elements: _inline's, _lent's or _own's
        size_t _size = 0;
        size_t _capacity = 0;
        // plain: the block of one call's writing or reading (RULES 3.6 d):
        // to_string's and stringify's, lent by the thread and taken back
        // before they return, or a synchronous parse's reader on its stack,
        // freed with it; a holder the collector destroys makes its blocks
        // counted before its first write (make_counted), so this stays
        // empty there
        std::unique_ptr<T[]> _lent;  // the block, plain (the default)
        T* _own = nullptr;           // or the block, counted (make_counted): _capacity elements
        bool _counted = false;
        [[no_unique_address]] std::conditional_t<(Inline > 0), T[(Inline > 0 ? Inline : 1)], None> _inline;
    };
}
