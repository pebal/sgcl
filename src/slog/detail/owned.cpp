//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/slog/detail/owned.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/detail/os.h>
#include <sgcl/core/string.h>
#include <sgcl/slog/detail/owned.h>
#include <sgcl/core/detail/array_base.h>
#include <sgcl/core/detail/maker.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/unique_ptr.h>
#include <sgcl/slog/detail/render.h>
#include <sgcl/slog/detail/text.h>
#include <sgcl/slog/detail/value.h>
#include <src/core/detail/stack_guard.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <new>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::slog::detail {
    void copy_cycle(Arena& ar, Value& to) {
        static constexpr char Both[] = "\"!ERROR:json: unsupported value: encountered a cycle\"...";
        static constexpr size_t Text = 3;
        to.kind = Kind::Owned;
        to.s.p = ar.copy(Both, sizeof Both - 1);
        to.s.n = sizeof Both - 1 - Text;
        to.count = uint32_t(Text);
    }

    SGCL_NOINLINE void copy_children(Arena& ar, Lines& w, const Value& from, Value& to, const Tail& t, int depth,
                                            const RecordPath* path) {
        const int d = child_depth(from, depth);
        // past the limit, or where the stack the thread has left is under the
        // library's reserve (DESIGN 1622, the writers' net): the described
        // types among the children left out
        const bool cut = d > MaxDepth || sgcl::detail::stack_low();
        RecordPath here;
        const RecordPath* below = path_below(from, path, here);
        size_t n = 0;
        for_each_child(from, t, below, [&](const Attr&) {
            ++n;
        });
        if (n > UINT32_MAX) {   // the count is 32 bits: the attributes past it are left out
            n = UINT32_MAX;
        }
        Attr* a = ar.attrs(n);
        size_t i = 0;
        bool changed = false;
        for_each_child(from, t, below, [&](const Attr& c) {
            if (changed_mark(c)) [[unlikely]] {
                changed = true;
                return;
            }
            if (i < n && on_path(c.value, below)) {
                a[i].key = ar.copy(c.key, c.key_n);
                a[i].key_n = c.key_n;
                copy_cycle(ar, a[i].value);
                ++i;
            } else if (i < n && !(cut && c.value.kind == Kind::Record)) {
                copy_attr(ar, w, c, a[i], t, d, below);
                ++i;
            }
        });
        if (changed) [[unlikely]] {   // the program's code changed the group while it was copied: its value the error's text
            changed_value(to);
            return;
        }
        to.kind = Kind::Group;
        to.g = a;
        to.count = uint32_t(i);
    }
}

namespace sgcl::inline v1::slog::detail {
    auto Arena::attrs(size_t n) noexcept -> Attr* {
        if (!n) {
            return nullptr;
        }
        Attr* a = static_cast<Attr*>(alloc(n * sizeof(Attr), alignof(Attr)));
        for (size_t i = 0; i < n; ++i) {
            new (a + i) Attr();
        }
        return a;
    }

    namespace {
        // A block and the ones before it, held by one word of the arena:
        // a link for the second block on (the first one past the owner's
        // is held by the word itself)
        struct BlockLink {
            tracked_ptr<const void> older;
            tracked_ptr<const void> block;
        };

        // The smallest block past the owner's, and the largest the
        // doubling makes: a block is as large as all before it, so the
        // blocks hold at most about twice what was handed out of them
        constexpr size_t MinBlock = 256;
        constexpr size_t MaxBlock = size_t(64) << 10;
    }

    // A managed buffer of characters for at least `n` bytes, linked to the
    // blocks before it: no tracked word in it, not zeroed (maker.h:
    // Maker<T[]>); its room, the size class's whole capacity, read back
    // from its header
    static char* add_block(tracked_ptr<const void>& blocks, size_t n, size_t& room) noexcept {
        auto buffer = unique_ptr<char>(sgcl::detail::Maker<char[]>::make_tracked_data(n));
        char* p = buffer.get();
        room = (reinterpret_cast<const sgcl::detail::ArrayBase*>(p) - 1)->capacity;
        tracked_ptr<const void> block(std::move(buffer));
        if (blocks) {
            tracked_ptr<BlockLink> link = make_tracked<BlockLink>();
            link->older = std::move(blocks);
            link->block = std::move(block);
            blocks = link;
        } else {
            blocks = std::move(block);
        }
        return p;
    }

    void* Arena::_overflow(size_t n, size_t align) noexcept {
        const size_t need = n + align;   // the alignment's room, wherever the block starts
        const size_t next = std::min(std::max(_room, MinBlock), MaxBlock);
        size_t room = 0;
        if (need > next / 2) {
            // a large value: a block of its own, sized to it, and the
            // current block kept for what comes after
            char* p = add_block(_blocks, need, room);
            return reinterpret_cast<void*>((uintptr_t(p) + align - 1) & ~(uintptr_t(align) - 1));
        }
        char* p = add_block(_blocks, next, room);
        _end = p + room;
        _room += room;
        const uintptr_t at = (uintptr_t(p) + align - 1) & ~(uintptr_t(align) - 1);
        _at = reinterpret_cast<char*>(at + n);
        return reinterpret_cast<void*>(at);
    }

    size_t cut_text(const char* p, size_t n, size_t most) noexcept {
        if (n <= most) {
            return n;
        }
        size_t k = most;
        for (int back = 0; back < 3 && k > 0 && (uint8_t(p[k]) & 0xC0) == 0x80; ++back) {
            --k;
        }
        return k;
    }

    void copy_value(Arena& ar, Lines& w, const Value& from, Value& to, const Tail& t, int depth, const RecordPath* path) {
        switch (from.kind) {
            case Kind::String: {
                to.kind = Kind::String;
                to.s.p = ar.copy(from.s.p, from.s.n);
                to.s.n = from.s.n;
                return;
            }
            case Kind::Group:
            case Kind::Record:
                copy_children(ar, w, from, to, t, depth, path);
                return;
            case Kind::Formatted: {
                auto s = formatted(w.tmp, from);
                to.kind = Kind::String;
                to.s.p = ar.copy(s.data(), s.size());
                to.s.n = s.size();
                return;
            }
            case Kind::Document: {   // its text, the look done: the copy keeps nothing of the program's
                string s = document_text(from, w.redact);
                to.kind = Kind::String;
                to.s.p = ar.copy(s.data(), s.size());
                to.s.n = s.size();
                return;
            }
            case Kind::Any: {
                // both texts, one after the other: JSON, then %+v
                Buf& b = w.tmp;
                b.clear();
                JsonFail fail;
                if (!json_any(b, from.obj.p, from.obj.ops, nullptr, nullptr, 0, fail, nullptr, from.view, w.redact)) {
                    b.clear();
                    json_error(b, fail);
                }
                size_t json_n = b.size();
                Value changed;
                changed_value(changed);
                const std::string_view text(changed.s.p, changed.s.n);
                if (fail.changed) [[unlikely]] {   // changed while copied: both forms the error's text (DESIGN 1522)
                    b.put(text);
                } else {
                    go_text(b, from.obj.p, from.obj.ops, nullptr, nullptr, 0, nullptr, from.view, w.redact);
                    if (b.size() - json_n == text.size() && std::string_view(b.data() + json_n, text.size()) == text) [[unlikely]] {
                        // the text form's walk found it changed (or a string of exactly this text, whose JSON is the same):
                        // the JSON form the same text
                        b.clear();
                        json_string(b, text.data(), text.size());
                        json_n = b.size();
                        b.put(text);
                    }
                }
                const size_t text_n = cut_text(b.data() + json_n, b.size() - json_n, UINT32_MAX);
                to.kind = Kind::Owned;
                to.s.p = ar.copy(b.data(), json_n + text_n);
                to.s.n = json_n;
                to.count = uint32_t(text_n);
                return;
            }
            case Kind::Owned: {
                to = from;
                to.s.p = ar.copy(from.s.p, from.s.n + from.count);
                return;
            }
            case Kind::Splice:
                to.kind = Kind::Null;
                return;
            default:
                to = from;
                return;
        }
    }

    Attr* copy_list(Arena& ar, Lines& w, const Attr* a, size_t n) {
        const WalkChains chains;   // a log call inside another's walk looks at none of its optionals (DESIGN 1522, N2)
        Attr* out = ar.attrs(n);
        for (size_t i = 0; i < n; ++i) {
            if (a[i].value.kind == Kind::Splice) {
                out[i] = a[i];
            } else {
                copy_attr(ar, w, a[i], out[i], Tail{}, 0);
            }
        }
        return out;
    }
}
