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

#include <cassert>
#include <cstddef>
#include <string>
#include <string_view>
#include <utility>

#if !defined(_WIN32)
#include <fcntl.h>
#endif

namespace sgcl::inline v1::io {
    class shared_memory;

    namespace detail {
        struct SharedMemoryAccess;
    }

    // A named region of memory shared between processes (DESIGN 289): a
    // handle of one word, a tracked_ptr to the region inside
    // (detail::MappedRegion, the object io::mapping holds too), whose
    // copies share it. create(name, size) makes the object and maps it,
    // open(name) maps an existing one, remove(name) takes the name away.
    // data() is a slice<byte> (the region is always read and written)
    // holding the region as its owner: a slice kept after the last handle
    // still reads the region, unmapped when nothing holds it any more.
    //
    // The name is a word of the program's: not empty, no '/' or '\\'. On
    // POSIX it is "/name" to shm_open, the object made 0600 (the user's
    // own processes); it lives until remove(name), past the processes,
    // until a reboot. On Windows it is "Local\\name" to
    // CreateFileMappingW (the session's namespace: "Global\\" needs a
    // privilege a program seldom has); the object lives until the last
    // handle to it, a view included, is closed, and remove(name) has
    // nothing to do. A default-constructed one holds no region (`!m`):
    // operator bool and == work on it, every other operation throws
    // std::logic_error at the call (DESIGN 780).
    class shared_memory final {
    public:
        shared_memory() noexcept = default;

        // A new object of `size` bytes (zeros) under the name, mapped for
        // reading and writing: is_exists() when the name is taken,
        // errc::invalid_path for a bad name, EINVAL for a size of 0
        SGCL_API static expected<shared_memory, error> create(const string& name, size_t size) noexcept;

        // The object of the name, mapped for reading and writing:
        // is_not_found() when there is none. Its size is the object's as
        // the system keeps it, which macOS rounds up to a page
        [[nodiscard]] SGCL_API static expected<shared_memory, error> open(const string& name) noexcept;

        // The name taken away (shm_unlink): processes that mapped the
        // object keep it; a create of the name makes a new one.
        // is_not_found() when there is none. Nothing on Windows
        SGCL_API static expected<void, error> remove(string_view name) noexcept;

        // The region's bytes; empty once closed
        SGCL_API slice<byte> data() const;

        // The length, 0 once closed
        SGCL_API size_t size() const;

        // The region given back now, as mapping::close(): the descriptor
        // (the handles on Windows) closed, the range left as zeros for a
        // slice taken before; data() is empty after it. The object and its
        // name are untouched (remove(name)). The destructor unmaps a region
        // nobody closed; a second close does nothing
        SGCL_API expected<void, error> close() const;

        SGCL_API bool is_closed() const;

        // Whether this handle holds a region
        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return (bool)_region;
        }

        // The same region (not the same name: two opens are two regions)
        SGCL_INLINE_HOT friend bool operator==(const shared_memory& a, const shared_memory& b) noexcept {
            return a._region == b._region;
        }

    private:
        friend struct detail::SharedMemoryAccess;

        SGCL_INLINE_HOT explicit shared_memory(tracked_ptr<detail::MappedRegion> region) noexcept
        : _region(std::move(region)) {
        }

        SGCL_API detail::MappedRegion& _get() const;

        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT shared_memory(sgcl::detail::FromWord, const tracked_ptr<detail::MappedRegion>& w) noexcept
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
        struct SharedMemoryAccess {
            SGCL_INLINE_HOT static shared_memory make(tracked_ptr<MappedRegion> region) noexcept {
                return shared_memory(std::move(region));
            }
        };

        // A name the object may have: not empty, no separator, no NUL
        SGCL_API bool valid_shared_name(std::string_view name) noexcept;

        inline unexpected<error> bad_shared_name(const char* op, const string& name) noexcept {
            return fail(error(errc::invalid_path, op, name));
        }

#if defined(_WIN32)
        SGCL_INLINE_HOT std::wstring shared_name(std::string_view name) noexcept {
            std::string n = "Local\\";
            n.append(name.data(), name.size());
            return win::wide<std::wstring>(n.data(), int(n.size()));
        }

        // The object's view mapped, the section kept with it
        SGCL_API expected<shared_memory, error> map_section(win::Handle section, size_t size, const string& name) noexcept;
#else
        SGCL_API std::string shared_name(std::string_view name) noexcept;

        // The object's descriptor mapped (the region's from now on);
        // `created`: removed again on failure
        SGCL_API expected<shared_memory, error> map_shared(int fd, size_t size, const string& name, bool created) noexcept;
#endif
    }






}
