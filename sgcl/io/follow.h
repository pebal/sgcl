//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/error.h>
#include <sgcl/io/family.h>
#include <sgcl/io/mixin/reader.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/io/reader.h>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <utility>

// A growing file read as it grows, through rotations: tail -F (DESIGN 625).
namespace sgcl::inline v1::io {
    // How a growing file is followed
    struct follow_options {
        bool from_start = false;          // false: from its end now (tail -F -n 0); true: from its first byte
        bool wait_for_file = true;        // a missing path waited for (tail -F); false: ENOENT now (is_not_found())
        duration poll = second;           // the rotation check when no event comes (network file systems, a
                                          // system without io::watch); 0: events only
        // io::watch's coalescing: a reader that caught up with the writer
        // learns of new bytes this late (the poll's period where no event
        // comes), so a writer's burst read as it lands costs up to this
        // much latency, not throughput: once woken, a read takes all there
        // is (a pread of the reader's room), a line of 64 bytes read in
        // ~17 ns through a buffered_reader, as a file's
        duration coalesce = duration(std::chrono::milliseconds(50));
    };

    namespace detail {
        struct FollowState;   // src/io/follow.cpp (the library's alone)
        struct FollowAccess;

        // its table of methods, made by the library where the state is
        // complete (DESIGN 763: a follower is a stream handle, a value made
        // of one binds its state, as one made of an io::file binds the file's)
        template<>
        SGCL_API const ReaderTable& reader_table<FollowState>() noexcept;

        // The test hook of the event-free path: set, follow() watches
        // nothing (the poll alone finds the changes)
        SGCL_API extern std::atomic<bool> follow_without_events;
    }

    // A file read as it grows, through rotations (tail -F): read() gives
    // what is there, and at the end waits for more instead of returning 0.
    // A rotation — a new file at the path (its inode differs: logrotate's
    // rename + create) or the file truncated below what was read
    // (copytruncate) — is followed: the old descriptor read to its end
    // first (the lines written before the rename are never lost), then the
    // new file from its start. On macOS a kqueue note on the file and one
    // on its directory wake the reader beside FSEvents (DESIGN 1051); a
    // change made from another machine on a network file system reaches no
    // note and waits for the poll. An io reader (the mixin: read_all never ends
    // — the stream has no end until close()), so lines come from
    // io::buffered_reader:
    //     auto f = io::follow("/var/log/app.log").value();
    //     io::buffered_reader r(f);
    //     for (auto line : r.lines()) { ... }            // on a thread; async_lines() in a task
    // close() ends a read in progress and every later one with 0 (the end
    // of the stream), and lets go of the file and the watch at once; a
    // follower dropped without close() lets go of them when the collector
    // finds it unreachable (its state requests the stop). A handle of one
    // word; copies are the same follower.
    class follower : public mixin::reader<follower> {
    public:
        using families = sgcl::families<family::reader>;   // close() gives nothing: not a closer (DESIGN 661)

        follower() = delete;   // made by follow() only (the state allocated there)

        // `read(...)` on this thread, `co_await async_read(...)` in a task
        SGCL_API expected<size_t, error> read(span<byte> buffer) const;

        SGCL_API async::task<expected<size_t, error>> async_read(const slice<byte>& buffer) const noexcept;

        SGCL_API void close() const noexcept;

        // The path as given (the string the follower keeps)
        SGCL_API const string& path() const noexcept;

        // The offset read to in the current file
        SGCL_API uint64_t offset() const noexcept;

        // The files followed after the first (rotations and truncations)
        SGCL_API uint64_t rotations() const noexcept;

        friend bool operator==(const follower& a, const follower& b) noexcept {
            return a._s == b._s;
        }

    private:
        friend struct detail::FollowAccess;
        friend struct detail::HandleAccess;

        explicit follower(tracked_ptr<detail::FollowState> s) noexcept
        : _s(std::move(s)) {
        }

        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT follower(sgcl::detail::FromWord, const tracked_ptr<detail::FollowState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::FollowState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::FollowState>& _handle_word() const noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::FollowState>& _stream_state() const noexcept {
            return _s;
        }

        tracked_ptr<detail::FollowState> _s;
    };

    namespace detail {
        template<>
        inline constexpr bool IsStreamHandle<follower> = true;
    }

    // `follow(...)` on any thread (its reads wait on the thread), the
    // follower used in tasks with async_read. The path's directory watched
    // (io::watch, non-recursive), the file looked at on each event and every
    // `poll`. A missing path: ENOENT now unless wait_for_file; poll 0 where
    // no watch can be made: that watch's error (ENOTSUP)
    SGCL_API expected<follower, error> follow(const string& path, const follow_options& o = {}, async::stop_token stop = {});
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::io::follow_options) == 24);
    static_assert(alignof(sgcl::io::follow_options) == 8);
    static_assert(sizeof(sgcl::io::follower) == 8);
    static_assert(alignof(sgcl::io::follower) == 8);
}
#endif
// ABI layout end
