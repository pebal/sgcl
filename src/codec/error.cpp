//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/codec/error.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/codec/error.h>
#include <sgcl/core/detail/text_checks.h>   // escape_controls (RULES 4 "Errors")
#include <sgcl/core/string.h>
#include <sgcl/io/error.h>

#include <string>
#include <system_error>

namespace sgcl::inline v1::codec {
    namespace detail {
        auto CodecCategory::message(int c) const noexcept -> std::string {
            switch (static_cast<errc>(c)) {
                case errc::corrupt: return "corrupt image data";
                case errc::checksum: return "checksum mismatch";
                case errc::unexpected_end: return "unexpected end of data";
                case errc::unsupported: return "unsupported feature";
                case errc::too_large: return "size limit exceeded";
                case errc::invalid_argument: return "invalid argument";
                case errc::io: return "input/output error";
                case errc::not_found: return "no symbol found";
            }
            return "unknown codec error";
        }
    }

    auto error::message() const noexcept -> string {
        if (_code == errc{}) {
            return string("no error");
        }
        std::string m = "offset ";
        m += std::to_string(_offset);
        m += ": ";
        if (!_detail.empty()) {
            sgcl::detail::append_escaped_controls(m, _detail.as_string_view());
        } else {
            m += codec_category().message(static_cast<int>(_code));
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

namespace sgcl::inline v1::codec {
    const std::error_category& codec_category() noexcept {
        static const detail::CodecCategory instance;
        return instance;
    }
}
