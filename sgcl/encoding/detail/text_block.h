//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/encoding/detail/element_block.h>   // BlockReport

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::detail {}

namespace sgcl::inline v1::encoding::detail {
    using namespace sgcl::detail;
    // counted: in the mode make_counted sets, through counted_block, _resize and _free (text_block.cpp)
    // The characters a writing of JSON or XML makes (JsonOut, XmlOut): a
    // block that doubles, every append one comparison and a copy the
    // compiler writes in place. A std::string took a call into the library
    // for each of the few characters a value is made of (a quote, a comma,
    // a colon) and zeroed what it grew by; stringify of ten thousand
    // records spent a fifth of its time there.
    //
    // The block is held in one of two modes, chosen by its holder before the
    // first character (DESIGN 870 point 5, 1418):
    //   - plain memory of the ordinary allocator, the default: the writings
    //     of one call (json::to_string, stringify, xml::to_string), whose
    //     blocks the thread lends from a pool of its own (JsonLent, XmlLent:
    //     lend, give_back), a thread_local the collector never sees, and
    //     whose text is copied into the string they return before the block
    //     goes back (RULES 3.6 d);
    //   - counted plain memory (make_counted()): a json::writer's or
    //     xml::writer's text, kept from call to call in the writer's state,
    //     which the collector destroys. The collector's trigger counts its
    //     bytes (RULES 3.6 e, DESIGN 1399), so writers let go of before
    //     their flush bring their cycle with what they gathered, and the
    //     block is still the text's alone: a growth grows it in place where
    //     the system's allocator can (the old block given back at once
    //     otherwise), clear_keeping gives it back, and the destructor frees
    //     what is left. Before DESIGN 1418 this mode was a managed block,
    //     taken only so that the trigger would count it, which came back
    //     only by a sweep (DESIGN 1394). The levels, names and attributes a
    //     writing keeps beside its text are ElementBlocks held in the same
    //     two modes (element_block.h).
    // The appends are the same in both: they write through data(), and only
    // the growth and the release (in the library) tell the two apart.
    //
    // A limit on the length (json::to_string and stringify: a string's)
    // is weighed where the block grows, the only place the text can pass
    // it: a growth past it lets the text go and stops the writing
    // (stopped(), over()), so the appends themselves weigh nothing. The
    // writing's own mistakes stop it through the same flag (JsonOut::fail).
    class TextBlock {
        // ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
        static void _abi_layout() noexcept {
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
            static_assert(sizeof(TextBlock) == 56);
            static_assert(alignof(TextBlock) == 8);
            static_assert(offsetof(TextBlock, _data) == 0);
            static_assert(offsetof(TextBlock, _size) == 8);
            static_assert(offsetof(TextBlock, _capacity) == 16);
            static_assert(offsetof(TextBlock, _limit) == 24);
            static_assert(offsetof(TextBlock, _lent) == 32);
            static_assert(offsetof(TextBlock, _own) == 40);
            static_assert(offsetof(TextBlock, _stopped) == 48);
            static_assert(offsetof(TextBlock, _over) == 49);
            static_assert(offsetof(TextBlock, _counted) == 50);
#pragma GCC diagnostic pop
        }
#endif
        // ABI layout end
    public:
        TextBlock() noexcept = default;
        TextBlock(const TextBlock&) = delete;
        TextBlock& operator=(const TextBlock&) = delete;

        // A counted block given back (a plain block goes with _lent)
        ~TextBlock() {
            if (_own) _let_go();
        }

        // The blocks counted from here on (a holder the collector destroys:
        // a writer's state, before anything is written)
        SGCL_INLINE_HOT void make_counted() noexcept {
            _counted = true;
        }

        // The block's mode and its counted block, if any, into a report (the
        // tests' check of a holder's blocks: BlockReport, element_block.h)
        void report(BlockReport& r) const noexcept {
            r.add(_counted, _own ? _capacity : 0);
        }

        SGCL_INLINE_HOT const char* data() const noexcept {
            return _data;
        }

        // The characters to change in place (protobuf's lengths, written
        // after what they measure)
        SGCL_INLINE_HOT char* mutable_data() noexcept {
            return _data;
        }

        SGCL_INLINE_HOT size_t size() const noexcept {
            return _size;
        }

        // The room of the block: what the text may grow to before the next
        // growth
        SGCL_INLINE_HOT size_t capacity() const noexcept {
            return _capacity;
        }

        SGCL_INLINE_HOT bool empty() const noexcept {
            return !_size;
        }

        SGCL_INLINE_HOT void clear() noexcept {
            _size = 0;
        }

        // Emptied, and the block given back when its room is past `keep`
        // bytes (DESIGN 561 (2), 870): one compare
        SGCL_INLINE_HOT void clear_keeping(size_t keep) noexcept {
            _size = 0;
            if (_capacity > keep) [[unlikely]] {
                _let_go();
            }
        }

        // Back to the first n characters (n <= size())
        SGCL_INLINE_HOT void truncate(size_t n) noexcept {
            _size = n;
        }

        SGCL_INLINE_HOT std::string_view view() const noexcept {
            return std::string_view(_data, _size);
        }

        SGCL_INLINE_HOT void push_back(char c) noexcept {
            if (_size == _capacity) [[unlikely]] {
                _grow(1);
            }
            _data[_size++] = c;
        }

        // A few bytes (a number, a key, a word of a string) copied by words
        // that overlap (copy_bytes), not by a call of memcpy
        SGCL_INLINE_HOT void append(const char* p, size_t n) noexcept {
            if (n > _capacity - _size) [[unlikely]] {
                _grow(n);
            }
            copy_bytes(_data + _size, p, n);
            _size += n;
        }

        // A string of up to 64 bytes quoted as JSON in one pass when none of
        // its bytes is to be escaped (nor, with escape_html, is < > or &):
        // copied and tested together, with no branch per byte; false, and
        // nothing written, otherwise — json's write_string loop takes it
        // then. The keys and most values of a record are such strings.
        bool quoted_plain(std::string_view s, bool escape_html) noexcept {
            const size_t n = s.size();
            if (n > 64) {
                return false;
            }
            if (n + 2 > _capacity - _size) [[unlikely]] {
                _grow(n + 2);
            }
            char* d = _data + _size;
            const auto* p = reinterpret_cast<const unsigned char*>(s.data());
            uint8_t odd = 0;   // a byte and not a bool: a bool's | keeps the loop from being vectorized
            if (escape_html) {
                for (size_t i = 0; i < n; ++i) {
                    unsigned char c = p[i];
                    d[i + 1] = char(c);
                    odd |= uint8_t(c == '"') | uint8_t(c == '\\') | uint8_t(c < 0x20) | uint8_t(c >> 7) | uint8_t(c == '<')
                        | uint8_t(c == '>') | uint8_t(c == '&');
                }
            } else {
                for (size_t i = 0; i < n; ++i) {
                    unsigned char c = p[i];
                    d[i + 1] = char(c);
                    odd |= uint8_t(c == '"') | uint8_t(c == '\\') | uint8_t(c < 0x20) | uint8_t(c >> 7);
                }
            }
            if (odd) {
                return false;
            }
            d[0] = '"';
            d[n + 1] = '"';
            _size += n + 2;
            return true;
        }

        SGCL_INLINE_HOT void append(std::string_view s) noexcept {
            append(s.data(), s.size());
        }

        SGCL_INLINE_HOT void append(size_t n, char c) noexcept {
            if (n > _capacity - _size) [[unlikely]] {
                _grow(n);
            }
            sgcl::detail::fill_bytes(_data + _size, (unsigned char)c, n);
            _size += n;
        }

        SGCL_INLINE_HOT TextBlock& operator+=(char c) noexcept {
            push_back(c);
            return *this;
        }

        SGCL_INLINE_HOT TextBlock& operator+=(std::string_view s) noexcept {
            append(s);
            return *this;
        }

        // A plain block lent to the text (JsonLent, XmlLent), empty; and the
        // plain block given back out of it, with its capacity. A text of
        // plain blocks only: a counted one is never lent nor given back
        SGCL_INLINE_HOT void lend(std::unique_ptr<char[]> block, size_t capacity) noexcept {
            _lent = std::move(block);
            _data = _lent.get();
            _capacity = capacity;
            _size = 0;
        }

        SGCL_INLINE_HOT std::unique_ptr<char[]> give_back(size_t& capacity) noexcept {
            capacity = _capacity;
            _capacity = 0;
            _size = 0;
            _data = nullptr;
            return std::move(_lent);
        }

        // The longest the text may grow; past it the text is let go and
        // the writing stops
        SGCL_INLINE_HOT void limit(size_t n) noexcept {
            _limit = n;
        }

        // Whether the writing stopped: at a mistake of its own (stop()) or
        // at a growth past the limit (then over() too)
        SGCL_INLINE_HOT bool stopped() const noexcept {
            return _stopped;
        }

        SGCL_INLINE_HOT void stop() noexcept {
            _stopped = true;
        }

        SGCL_INLINE_HOT bool over() const noexcept {
            return _over;
        }

    private:
        // A block of room for n more characters at least, twice the old one
        // at least, plain or counted as the text is: the characters kept,
        // the old block given back (src/encoding/detail/text_block.cpp)
        SGCL_API void _grow(size_t n) noexcept;

        // The block given back, the text empty (the room of clear_keeping,
        // the destructor's counted block)
        SGCL_API void _let_go() noexcept;

        // A write of n past the limit: the text is let go and the writing
        // stops; true when the block holds the write in hand from its start
        SGCL_API SGCL_COLD bool _past_limit(size_t n) noexcept;

        char* _data = nullptr;           // the block's characters: _lent's or _own's
        size_t _size = 0;
        size_t _capacity = 0;
        size_t _limit = SIZE_MAX;
        // plain: the one-shot writings' block (to_string, stringify), which
        // the thread lends and takes back before they return (RULES 3.6 d);
        // a writer's state makes its text counted before its first write
        // (make_counted), so this stays empty there
        std::unique_ptr<char[]> _lent;   // the block, plain (the default)
        char* _own = nullptr;            // or the block, counted (make_counted): _capacity bytes
        bool _stopped = false;
        bool _over = false;
        bool _counted = false;
    };
}
