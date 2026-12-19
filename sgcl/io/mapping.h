//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/io/detail/mapped_region.h>
#include <sgcl/io/error.h>
#include <sgcl/io/file.h>

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <utility>

#if !defined(_WIN32)
#include <fcntl.h>
#endif

namespace sgcl::inline v1::io {
    // How a file is mapped (DESIGN 289): read only by default; `writable`
    // with `shared` (the default) writes to the file itself, as Go's mmap
    // packages and Python's ACCESS_WRITE do; `writable` without `shared`
    // is a private copy on write, the file untouched. The range starts at
    // `offset` (any byte: the mapping is aligned down to a page inside)
    // and spans `length` bytes, 0 for the rest of the file; a range past
    // the end of the file is an error, the file never extended (truncate
    // it first).
    struct map_options {
        bool writable = false;
        bool shared = true;
        uint64_t offset = 0;
        uint64_t length = 0;
    };

    class mapping;

    namespace detail {
        struct MappingAccess;
    }

    // A file mapped into memory: a handle of one word, a tracked_ptr to
    // the region inside (detail::MappedRegion), whose copies share it.
    // data() is the file's bytes as a slice<const byte>, writable_data()
    // as a slice<byte> for a writable mapping; the slice holds the region
    // as its owner, so a slice kept after the last handle is gone still
    // reads the mapping, which is unmapped when nothing holds it any more
    // (by the destructor on the collector's thread) or given back by
    // close(). Made by io::map; a default-constructed one holds no
    // mapping (`!m`): operator bool and == work on it, every other
    // operation throws std::logic_error at the call (DESIGN 780).
    class mapping final {
    public:
        mapping() noexcept = default;

        // The mapped bytes, read only; empty once closed
        SGCL_API slice<const byte> data() const;

        // The mapped bytes to write into: a mapping made writable (a
        // contract violation on one read only, an empty slice without the
        // debug check); empty once closed
        SGCL_API slice<byte> writable_data() const;

        // The length of the range, 0 once closed
        SGCL_API size_t size() const;

        // A writable shared mapping's writes given to the file and waited
        // for (msync MS_SYNC); nothing to do for any other mapping
        SGCL_API expected<void, error> flush() const;

        // The file given back now, the mapping's range left as zeros for a
        // slice taken before; data() is empty after it. The destructor
        // unmaps a mapping nobody closed
        SGCL_API expected<void, error> close() const;

        SGCL_API bool is_closed() const;

        // Whether this handle holds a mapping
        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return (bool)_region;
        }

        // The same mapping: the same region
        SGCL_INLINE_HOT friend bool operator==(const mapping& a, const mapping& b) noexcept {
            return a._region == b._region;
        }

    private:
        friend struct detail::MappingAccess;

        SGCL_INLINE_HOT explicit mapping(tracked_ptr<detail::MappedRegion> region) noexcept
        : _region(std::move(region)) {
        }

        SGCL_API detail::MappedRegion& _get() const;

        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT mapping(sgcl::detail::FromWord, const tracked_ptr<detail::MappedRegion>& w) noexcept
        : _region(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::MappedRegion>& _handle_word() noexcept {
            return _region;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::MappedRegion>& _handle_word() const noexcept {
            return _region;
        }

        tracked_ptr<detail::MappedRegion> _region;
    };

    namespace detail {
        // The handle made over a region, for io::map
        struct MappingAccess {
            SGCL_INLINE_HOT static mapping make(tracked_ptr<MappedRegion> region) noexcept {
                return mapping(std::move(region));
            }
        };

        // The range [offset, offset + length) of a file of `file_size`
        // bytes, length 0 for the rest: its length, or an error for a
        // range past the end
        SGCL_API expected<uint64_t, error> map_range(uint64_t file_size, const map_options& o, const string& name) noexcept;

#if defined(_WIN32)
        // The file (owned when `owns`) mapped; the handle closed on failure
        SGCL_API expected<void, error> map_handle(win::Handle file, bool owns, const map_options& o, const string& name, tracked_ptr<MappedRegion>& out) noexcept;
#else
        // The descriptor (the region's from now on, closed on failure) mapped
        SGCL_API expected<tracked_ptr<MappedRegion>, error> map_fd(int fd, const map_options& o, const string& name) noexcept;
#endif
    }

    // The file at `path` mapped: read only by default, the whole file;
    // map_options for a writable mapping, a private one, or a range. The
    // error of the open (is_not_found(), is_permission(): a writable
    // shared mapping of a file the program may not write), of a range past
    // the end (EINVAL), or of the mmap
    SGCL_API expected<mapping, error> map(const string& path, const map_options& options) noexcept;

    // The whole file at `path`, read only
    SGCL_API expected<mapping, error> map(const string& path) noexcept;

    // An open file mapped: the mapping holds a descriptor of its own (a
    // dup), so the file may be closed after; a writable shared mapping
    // needs a file opened for reading and writing (EACCES otherwise)
    SGCL_API expected<mapping, error> map(const file& f, const map_options& options = {});
}
