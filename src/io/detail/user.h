//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own side of sgcl/io/user.h: the lookups of the system's
// database through the C library's reentrant calls, which need the platform's
// headers (<pwd.h>, <grp.h>, <unistd.h>), and so stand here, never in the
// public header (RULES 5, "Platform headers"; DESIGN 1585)
#include <sgcl/core/detail/api.h>   // SGCL_API
#include <sgcl/core/detail/os.h>    // SGCL_INLINE_HOT
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/io/error.h>
#include <sgcl/io/user.h>

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>
#if !defined(_WIN32)
#include <grp.h>
#include <pwd.h>
#include <unistd.h>
#endif

namespace sgcl::inline v1::io {
    namespace detail {
#if !defined(_WIN32)
        // A reentrant lookup of the database: the call made with a buffer
        // the system suggests, again with a larger one on ERANGE (a group of
        // many members); the entry's fields copied out before the buffer goes;
        // what was looked up copied into the error on a failure only
        template<class Entry, class Call, class Make>
        auto lookup_entry(int size_name, const char* op, std::string_view what, errc unknown, Call&& call, Make&& make) noexcept
            -> expected<decltype(make(std::declval<const Entry&>())), error> {
            long hint = ::sysconf(size_name);
            size_t size = hint > 0 ? static_cast<size_t>(hint) : 1024;
            std::vector<char> buffer;
            for (;;) {
                buffer.resize(size);
                Entry entry;
                Entry* found = nullptr;
                int rc = call(&entry, buffer.data(), buffer.size(), &found);
                if (rc == ERANGE && size < (size_t(1) << 24)) {
                    size *= 2;
                    continue;
                }
                if (rc == 0 && found) {
                    return make(*found);
                }
                // no entry: 0 with no result, or one of the codes POSIX
                // lists for "not found" (ENOENT, ESRCH, EBADF, EPERM)
                if (rc == 0 || rc == ENOENT || rc == ESRCH || rc == EBADF || rc == EPERM) {
                    return fail(error(unknown, op, string(what)));
                }
                return fail(error(error_code(rc, std::system_category()), op, string(what)));
            }
        }

        SGCL_API string full_name_of(const char* gecos) noexcept;

        SGCL_API user user_of(const passwd& p) noexcept;

        SGCL_API group group_of(const struct ::group& g) noexcept;

        SGCL_INLINE_HOT string number_text(uint32_t n) noexcept {
            return string(std::to_string(n));
        }
#endif

        SGCL_INLINE_HOT unexpected<error> users_unsupported(const char* op) noexcept {
            return fail(error(std::make_error_code(std::errc::not_supported), op));
        }
    }

    namespace detail {
#if !defined(_WIN32)
        SGCL_API expected<user, error> lookup_user_entry(std::string_view name) noexcept;

        SGCL_API expected<user, error> lookup_user_entry(uint32_t uid) noexcept;

        // The process's own user, looked up once and kept for the process,
        // as Go's os/user keeps user.Current and answers LookupId and Lookup
        // of that user from it: the entry of the real id at the first
        // lookup of any user (a call to the database costs ~250 ns on
        // macOS); null when the database had none then
        struct OwnUser {
            user u;
        };

        SGCL_API const tracked_ptr<OwnUser>& own_user() noexcept;
#endif
    }

}
