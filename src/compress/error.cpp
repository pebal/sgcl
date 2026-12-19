//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/compress/error.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/compress/error.h>
#include <sgcl/core/detail/text_checks.h>
#include <sgcl/core/string.h>
#include <sgcl/io/error.h>

#include <string>
#include <system_error>
#include <utility>

namespace sgcl::inline v1::compress {
    namespace detail {
        auto CompressCategory::message(int c) const noexcept -> std::string {
            switch (static_cast<errc>(c)) {
                case errc::corrupt: return "corrupt data";
                case errc::checksum: return "checksum mismatch";
                case errc::unexpected_end: return "unexpected end of data";
                case errc::unsupported: return "unsupported feature";
                case errc::too_large: return "size limit exceeded";
                case errc::invalid_header: return "invalid header";
                case errc::invalid_argument: return "invalid argument";
                case errc::dictionary_required: return "preset dictionary required";
                case errc::io: return "input/output error";
                case errc::password_required: return "password required";
                case errc::wrong_password: return "wrong password";
                case errc::insecure_path: return "insecure path";
            }
            return "unknown compress error";
        }
    }

    const std::error_category& compress_category() noexcept {
        static const detail::CompressCategory instance;
        return instance;
    }

    // The detail holds text from outside — an entry's name from the
    // archive's data, a name the caller asked for — so it goes in through
    // core's escape (RULES 4 "Errors"; DESIGN 1050): valid UTF-8 kept, what
    // a terminal or a log would act on (an ESC, a CR or LF, the C1 and the
    // bidirectional controls) and bytes that are not UTF-8 written as \xHH.
    // The one place the module's messages are escaped (DESIGN 1016); the
    // io error's text, after it, is io's own message, which escapes its path
    auto error::message() const noexcept -> string {
        std::string m;
        if (!_no_place) {
            m += "offset ";
            m += std::to_string(_offset);
            m += ": ";
        }
        if (!_detail.empty()) {
            sgcl::detail::append_escaped_controls(m, _detail.as_string_view());
        } else {
            m += compress_category().message(static_cast<int>(_code));
        }
        if (_io) {
            m += ": ";
            auto t = _io->message();
            m.append(t.data(), t.size());
        }
        return string(m);
    }

    namespace detail {
        io::error to_io_error(const error& e, const char* format) noexcept {
            if (e.io_error()) {
                return *e.io_error();
            }
            return io::error(make_error_code(e.code()), "read", format);
        }
    }
}

namespace sgcl::inline v1::compress {
    namespace detail {
        error no_place(errc code, const string& detail) noexcept {
            error e(code, 0, detail);
            return std::move(ErrorAccess::without_place(e));
        }

        error no_place(const io::error& e) noexcept {
            error f(e, 0);
            return std::move(ErrorAccess::without_place(f));
        }

        error no_place(error e) noexcept {
            return std::move(ErrorAccess::without_place(e));
        }
    }
}
