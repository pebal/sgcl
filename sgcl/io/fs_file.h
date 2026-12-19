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
#include <sgcl/io/error.h>
#include <sgcl/io/family.h>
#include <sgcl/io/fs.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/tracked_ptr.h>

#include <cstddef>
#include <cstdint>
#include <utility>

// A file of an io::fs opened by handle (open_file): read and written at
// positions, its attributes read and set, synced, closed — what a file server
// (SFTP, WebDAV) does with the files of the tree it serves.
namespace sgcl::inline v1::io {
    // How a file is opened by handle
    struct open_mode {
        bool read = true;
        bool write = false;
        bool create = false;       // made when absent
        bool exclusive = false;    // with create: EEXIST when present
        bool truncate = false;
        bool append = false;       // every write at the end, the offset aside
        permissions mode = permissions(0666);   // for a file made (the process umask applies on the disk)
    };

    // What set_info changes: only the fields given
    struct info_change {
        optional<uint64_t> size;              // truncated or extended
        optional<permissions> mode;
        optional<uint32_t> uid;               // with gid: both
        optional<uint32_t> gid;
        optional<file_time> accessed;
        optional<file_time> modified;
    };

    // The operation a name is taken for (mapped_fs's hook, sftp::access)
    enum class fs_op : uint8_t { stat, read_dir, read, write, create, mkdir, remove, rename_from, rename_to,
                                 set_info, symlink, read_link, link };

    class fs_file;

    namespace detail {
        struct FsFileState;   // src/io/fs_file_state.h (the library's alone)
        struct FsFileAccess;
    }

    // An open file of a file system, by position: a handle of one word,
    // copies the same open file; closed when the last copy goes or by
    // close(). A write writes all its bytes or fails
    class fs_file {
    public:
        using families = sgcl::families<family::closer, family::reader_at, family::writer_at>;

        // None, and so is one made of a null word (an atomic<fs_file>
        // holding none): operator bool and == work on it, and every other
        // operation throws std::logic_error at the call, an async form
        // before its task is made, as io::file's (DESIGN 1100)
        fs_file() noexcept = default;

        // `read_at(...)` on this thread, `co_await async_read_at(...)` in a
        // task: at most buffer.size() bytes from offset, 0 at the end
        SGCL_API expected<size_t, error> read_at(span<byte> buffer, uint64_t offset) const;

        // `write_at(...)` on this thread, `co_await async_write_at(...)` in a
        // task: all of data at offset (at the end for a file opened to append)
        SGCL_API expected<size_t, error> write_at(span<const byte> data, uint64_t offset) const;

        SGCL_API async::task<expected<size_t, error>> async_read_at(const slice<byte>& buffer, uint64_t offset) const;

        SGCL_API async::task<expected<size_t, error>> async_write_at(const slice<const byte>& data, uint64_t offset) const;

        // The open file's attributes (fstat)
        SGCL_API expected<file_info, error> stat() const;

        // The size, from stat: the family's stream_size (DESIGN 732 point 2)
        SGCL_API expected<uint64_t, error> stream_size() const;

        // The fields given changed
        SGCL_API expected<void, error> set_info(const info_change& c) const;

        // What was written, on the medium
        SGCL_API expected<void, error> sync() const;

        // Closed: every call after it EBADF; a second close is a no-op
        SGCL_API expected<void, error> close() const;

        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return bool(_s);
        }

        SGCL_INLINE_HOT friend bool operator==(const fs_file& a, const fs_file& b) noexcept {
            return a._s == b._s;
        }

    private:
        friend struct detail::FsFileAccess;

        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT fs_file(sgcl::detail::FromWord, const tracked_ptr<detail::FsFileState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::FsFileState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::FsFileState>& _handle_word() const noexcept {
            return _s;
        }

        SGCL_INLINE_HOT explicit fs_file(tracked_ptr<detail::FsFileState> s) noexcept
        : _s(std::move(s)) {
        }

        // The state, or the logic_error of an empty handle: the one test
        // of every operation (DESIGN 1100)
        SGCL_API const tracked_ptr<detail::FsFileState>& _held() const;

        tracked_ptr<detail::FsFileState> _s;
    };

    namespace detail {
        struct FsFileAccess {
            SGCL_INLINE_HOT static fs_file make(tracked_ptr<FsFileState> s) noexcept {
                return fs_file(std::move(s));
            }

            SGCL_INLINE_HOT static const tracked_ptr<FsFileState>& state(const fs_file& f) noexcept {
                return f._s;
            }
        };
    }
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::io::open_mode) == 12);
    static_assert(alignof(sgcl::io::open_mode) == 4);
    static_assert(sizeof(sgcl::io::info_change) == 72);
    static_assert(alignof(sgcl::io::info_change) == 8);
    static_assert(sizeof(sgcl::io::fs_file) == 8);
    static_assert(alignof(sgcl::io::fs_file) == 8);
}
#endif
// ABI layout end
