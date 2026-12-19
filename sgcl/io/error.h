//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API, SGCL_TYPE_VISIBLE

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/family.h>

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <string>
#include <system_error>
#include <type_traits>
#include <utility>

namespace sgcl::inline v1::io {
    // The failures of io that no errno names: the end of a stream part way
    // through what was required (read_full), a stream closed by the program
    // (a read after close()), an invalid path or pattern, a line past
    // the bound a buffered reader was given. They form the io category
    // beside the system one; every error of the module is a
    // std::error_code of either category.
    enum class SGCL_TYPE_VISIBLE errc {
        unexpected_eof = 1,
        closed,
        invalid_path,
        invalid_pattern,
        line_too_long,
        not_found,        // look_path: no executable of the name in PATH
        exit_status,      // a process ended with a failure status: the code in the command's state
        process_done,     // the process was waited for or released already
        wait_delay,       // the wait ended by wait_delay with the child's pipes still open
        unsupported,      // a descriptor the reactor cannot watch: its number past the reactor's table
        insecure_path,    // a name that would leave its directory once joined to it (path::under), as Go's ErrInsecurePath
        invalid_argument, // flags: a command line the flags do not take (the text as Go's flag package writes it, in the path)
        help_requested,   // flags: -h or -help asked for the usage (Go's flag.ErrHelp)
        library,          // open_library, library::symbol: the dynamic loader refused (its text in the error's path)
        unknown_user,     // lookup_user, current_user: no account of the name or the id (Go's UnknownUserError)
        unknown_group,    // lookup_group: no group of the name or the id (Go's UnknownGroupError)
        limit_exceeded    // a limit the program set or the library keeps passed (read_text_files' max_files, max_bytes; DESIGN 1034)
    };

    namespace detail {
        class IoCategory
        : public std::error_category {
        public:
            const char* name() const noexcept override {
                return "io";
            }

            SGCL_API std::string message(int c) const noexcept override;
        };
    }

    SGCL_API const std::error_category& category() noexcept;

    inline error_code make_error_code(errc e) noexcept {
        return error_code(static_cast<int>(e), category());
    }
}

template<>
struct std::is_error_code_enum<sgcl::io::errc> : std::true_type {};

namespace sgcl::inline v1::io {
    // What an operation of io reports when it fails: the code (errno or
    // errc, in its category), the operation ("open", "read", "mkdir") and
    // the path or the description of the stream it was on, so that
    // message() reads "open log.txt: no such file or directory", as
    // Go's *PathError. A value: copied, compared by code, held in an
    // expected. The predicates ask the question that the code answers
    // whatever its category (is_not_found: ENOENT or errc::not_found,
    // look_path's; is_exists: EEXIST;
    // is_permission: EACCES or EPERM; is_closed: errc::closed or EBADF;
    // is_eof: errc::unexpected_eof; is_interrupted: EINTR; is_timeout:
    // ETIMEDOUT or EAGAIN). count() is what the operation had done when it
    // failed: the bytes read_full read before the stream ended (Go's n
    // beside io.ErrUnexpectedEOF); 0 for the others.
    //
    // The code is held as its two parts, the count in the four bytes an
    // error_code leaves free between them: four words, as before the count,
    // so that an expected<T, error> on the paths of every read and write
    // grew by nothing (a fifth word added a store to read_byte's return). A
    // count past 32 bits is held as UINT32_MAX.
    class SGCL_TYPE_VISIBLE error {
    public:
        using families = sgcl::families<sgcl::family::error>;
        error() noexcept = default;

        SGCL_API error(error_code code, const string& op, const string& path = {}, size_t count = 0) noexcept;

        SGCL_INLINE_HOT error(errc e, const string& op, const string& path = {}, size_t count = 0) noexcept
        : error(make_error_code(e), op, path, count) {
        }

        SGCL_INLINE_HOT error_code code() const noexcept {
            return error_code(_value, *_category);
        }

        SGCL_INLINE_HOT const string& op() const noexcept {
            return _op;
        }

        SGCL_INLINE_HOT const string& path() const noexcept {
            return _path;
        }

        SGCL_INLINE_HOT size_t count() const noexcept {
            return _count;
        }

        SGCL_API string message() const noexcept;

        SGCL_INLINE_HOT bool is_not_found() const noexcept {
            return _is(std::errc::no_such_file_or_directory) || code() == errc::not_found;
        }

        SGCL_INLINE_HOT bool is_exists() const noexcept {
            return _is(std::errc::file_exists);
        }

        SGCL_INLINE_HOT bool is_permission() const noexcept {
            return _is(std::errc::permission_denied) || _is(std::errc::operation_not_permitted);
        }

        SGCL_INLINE_HOT bool is_closed() const noexcept {
            return code() == errc::closed || _is(std::errc::bad_file_descriptor);
        }

        SGCL_INLINE_HOT bool is_eof() const noexcept {
            return code() == errc::unexpected_eof;
        }

        SGCL_INLINE_HOT bool is_interrupted() const noexcept {
            return _is(std::errc::interrupted);
        }

        SGCL_INLINE_HOT bool is_timeout() const noexcept {
            return _is(std::errc::timed_out) || _is(std::errc::resource_unavailable_try_again) || _is(std::errc::operation_would_block);
        }

        SGCL_INLINE_HOT bool is_exit_status() const noexcept {
            return code() == errc::exit_status;
        }

        SGCL_INLINE_HOT friend bool operator==(const error& a, const error& b) noexcept {
            return a.code() == b.code();
        }

    private:
        SGCL_INLINE_HOT bool _is(std::errc e) const noexcept {
            return code() == std::make_error_condition(e);
        }

        int _value = 0;
        uint32_t _count = 0;
        const std::error_category* _category = &std::system_category();
        string _op;
        string _path;
    };

    // An error from errno after a failed call: error(errno, op, path)
    inline error last_error(const string& op, const string& path = {}) noexcept {
        return error(error_code(errno, std::system_category()), op, path);
    }

    namespace detail {
        // The error of a failed result, to hand on: `return fail(r);`
        template<class T>
        unexpected<error> fail(const expected<T, error>& r) noexcept {
            return unexpected<error>(r.error());
        }

        inline unexpected<error> fail(error e) noexcept {
            return unexpected<error>(std::move(e));
        }
    }
}
