//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/bytes.h>
#include <sgcl/slog/detail/render.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/slog/detail/value.h>

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>

// Attributes copied out of the call into memory of their own: what a
// logger's with() keeps, and a record's clone(). Everything a value
// pointed at is copied — a key, a text, the attributes of a group — and
// what is read through the program's operations is made data once: a
// type described by its fields becomes a group of them, a value that
// writes itself a string, any other value of the program (Any) its two
// texts, JSON and %+v (Owned). The copy points at nothing it does not
// own, so it may outlive the call and the objects the call named.
namespace sgcl::inline v1::slog::detail {
    // Memory handed out in order, all of it managed: a first block inside
    // the managed object that holds the arena (start()), sized to what
    // that object's copies usually hold, then managed blocks sized to
    // need (owned.cpp: _overflow), held by the arena's one tracked word. The
    // collector counts every byte and frees it with the owner; nothing is
    // plain memory (review fix-g1-handles 2026-10-19: a 4 KB malloc block
    // a copy held gigabytes under a burst of copied records).
    class Arena {
    public:
        Arena() noexcept = default;
        Arena(const Arena&) = delete;
        Arena& operator=(const Arena&) = delete;

        // The first block: n bytes at p, inside the managed object that
        // holds this arena (so it lives exactly as long as the arena)
        SGCL_INLINE_HOT void start(char* p, size_t n) noexcept {
            _at = p;
            _end = p + n;
            _room = n;
        }

        SGCL_INLINE_HOT void* alloc(size_t n, size_t align = alignof(std::max_align_t)) noexcept {
            const uintptr_t at = (uintptr_t(_at) + align - 1) & ~(uintptr_t(align) - 1);
            if (!_at || at + n > uintptr_t(_end)) [[unlikely]] {
                return _overflow(n, align);
            }
            _at = reinterpret_cast<char*>(at + n);
            return reinterpret_cast<void*>(at);
        }

        SGCL_INLINE_HOT const char* copy(const char* p, size_t n) noexcept {
            if (!n) {
                return "";
            }
            char* q = static_cast<char*>(alloc(n, 1));
            sgcl::detail::copy_bytes(q, p, n);
            return q;
        }

        SGCL_API Attr* attrs(size_t n) noexcept;

    private:
        // n bytes past the current block: from a new managed block (managed
        // memory refused ends the program, so alloc cannot throw)
        SGCL_API void* _overflow(size_t n, size_t align) noexcept;

        tracked_ptr<const void> _blocks;   // the newest block, or the link to it and the ones before (owned.cpp: BlockLink)
        char* _at = nullptr;
        char* _end = nullptr;
        size_t _room = 0;                  // the blocks' bytes so far, the first's included: the next block's size
    };

    inline void copy_attr(Arena& ar, Lines& w, const Attr& from, Attr& to, const Tail& t, int depth, const RecordPath* path = nullptr);

    // A described value on the way down to itself (a cycle of pointers,
    // render.h's RecordPath) as its copy: both texts of a value written
    // once, the JSON handler's cycle error and the text handler's "...",
    // as the handlers write a cycle (audit io-rest 2: a node with prev and
    // next was copied along 2^64 paths)
    SGCL_API void copy_cycle(Arena& ar, Value& to);

    // The length of a text cut to at most `most` bytes, back to the start
    // of a code point when the cut falls inside one: the text form of a
    // value of the program kept in a copy has its length in 32 bits
    // (Value::count), so a longer one is cut there rather than its length
    // wrapped
    SGCL_API size_t cut_text(const char* p, size_t n, size_t most) noexcept;

    // The attributes of a group at depth, the call's in place of a
    // Splice, into an array of their own; a described type past the limit
    // left out, as the handlers leave it out. The depth is weighed once
    // per group; the array is counted for every child, so the few slots
    // of children left out stay unused. Out of line: inlined, the group's
    // loops made copy_value save every register for each plain value it
    // copies (with() of two values 5% slower). A group the program's code
    // changed while it was copied is copied as the error's text, its
    // value's whole (DESIGN 1522, 1529)
    SGCL_API SGCL_NOINLINE void copy_children(Arena& ar, Lines& w, const Value& from, Value& to, const Tail& t, int depth,
                                            const RecordPath* path = nullptr);

    SGCL_API void copy_value(Arena& ar, Lines& w, const Value& from, Value& to, const Tail& t, int depth, const RecordPath* path = nullptr);

    SGCL_INLINE_HOT void copy_attr(Arena& ar, Lines& w, const Attr& from, Attr& to, const Tail& t, int depth, const RecordPath* path) {
        to.key = ar.copy(from.key, from.key_n);
        to.key_n = from.key_n;
        copy_value(ar, w, from.value, to.value, t, depth, path);
        if (!from.key_n && from.value.kind == Kind::Record && to.value.kind == Kind::String) [[unlikely]] {
            to.key = "!ERROR";   // an inline group the program's code changed while it was copied (DESIGN 1522)
            to.key_n = 6;
        }
    }

    // A list of attributes, the Splices kept as they are (a logger's own
    // are copied before any call gives its)
    SGCL_API Attr* copy_list(Arena& ar, Lines& w, const Attr* a, size_t n);
}
