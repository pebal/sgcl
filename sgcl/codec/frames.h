//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/codec/error.h>
#include <sgcl/codec/image.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/tracked_ptr.h>

#include <cstdint>

namespace sgcl::inline v1::codec {
    // A frame of an animation: the whole canvas as it is shown, and how
    // long (as the file says: GIF in hundredths of a second, 0 as often as
    // not, which browsers show as 100 ms)
    struct frame {
        image picture;
        duration delay;
    };

    class frames;
    struct decode_options;  // options.h

    namespace detail {
        // The state of an animation being read: one kind per format (GIF, APNG,
        // animated WebP), behind one interface; a managed object
        struct FramesState {
            uint32_t width = 0;
            uint32_t height = 0;
            uint32_t plays = 1;

            virtual ~FramesState() = default;
            virtual expected<optional<frame>, error> next() = 0;
        };

        struct FramesAccess {
            static frames make(const tracked_ptr<FramesState>& s) noexcept;
        };

        // decode_frames over bytes with their owner (src/codec/decode.cpp):
        // the sniff, then the format's own entry over the same slice (png,
        // gif and webp let it in); the forms of decode.h forward here
        SGCL_API expected<frames, error> decode_frames_from(const slice<const byte>& data, const decode_options& o) noexcept;
    }

    // The frames of an animation (GIF, animated WebP, APNG), read one by one as
    // they are asked for: each a new image of the whole canvas, what came
    // before composed under it as the format says. A handle of one word;
    // copies share the reading. What the file is read from lives while the
    // frames do (bytes of a member of family::bytes: the frames hold its
    // owner; bytes given as a span: the frames hold their copy).
    class frames {
    public:
        // The next frame; nullopt after the last; an error of the data
        // where it is found (and again on every call after)
        SGCL_INLINE_HOT expected<optional<frame>, error> next() {
            return _s->next();
        }

        // The canvas
        SGCL_INLINE_HOT uint32_t width() const noexcept {
            return _s->width;
        }

        SGCL_INLINE_HOT uint32_t height() const noexcept {
            return _s->height;
        }

        // How many times the animation plays: 0 forever, 1 once (a file
        // that says nothing). Known once the file's loop extension is read,
        // which is before the first frame in the files that have one.
        SGCL_INLINE_HOT uint32_t loop_count() const noexcept {
            return _s->plays;
        }

    private:
        friend struct detail::FramesAccess;
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT explicit frames(const tracked_ptr<detail::FramesState>& s) noexcept
        : _s(s) {
        }

        SGCL_INLINE_HOT frames(sgcl::detail::FromWord, const tracked_ptr<detail::FramesState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::FramesState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::FramesState>& _handle_word() const noexcept {
            return _s;
        }

        tracked_ptr<detail::FramesState> _s;
    };

    namespace detail {
        SGCL_INLINE_HOT frames FramesAccess::make(const tracked_ptr<FramesState>& s) noexcept {
            return frames(s);
        }
    }
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::codec::frame) == 16);
    static_assert(alignof(sgcl::codec::frame) == 8);
    static_assert(sizeof(sgcl::codec::frames) == 8);
    static_assert(alignof(sgcl::codec::frames) == 8);
}
#endif
// ABI layout end
