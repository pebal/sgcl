//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/io/error.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>
#include <sgcl/io/error.h>
#include <sgcl/io/detail/bind.h>
#include <src/core/detail/string_builder.h>
#include <src/core/detail/text_checks.h>   // append_escaped_controls into a StringBuilder

#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>

namespace sgcl::inline v1::io {
    namespace detail {
        void used_empty(const char* type) {
            throw std::logic_error(std::string("sgcl::") + type + ": an operation on an empty handle (default-constructed)");
        }

        void used_empty_value(const char* type) {
            throw std::logic_error(std::string("sgcl::") + type + ": an operation on an empty value (default-constructed)");
        }

        void refused_empty_value(const char* message) {
            throw std::invalid_argument(message);
        }

        void refused_empty(const char* type, const char* what) {
            throw std::invalid_argument(std::string("sgcl::") + type + ": an empty " + what);
        }

        void refused_empty_stream(const char* module, const char* format, const char* kind) {
            throw std::invalid_argument(std::string("sgcl::") + module + "::" + format + "::" + kind + ": an empty " + kind);
        }

        auto IoCategory::message(int c) const noexcept -> std::string {
            switch (static_cast<errc>(c)) {
                case errc::unexpected_eof: return "unexpected end of stream";
                case errc::closed: return "stream closed";
                case errc::invalid_path: return "invalid path";
                case errc::invalid_pattern: return "invalid pattern";
                case errc::line_too_long: return "line too long";
                case errc::not_found: return "executable file not found in PATH";
                case errc::exit_status: return "the process ended with a failure status";
                case errc::process_done: return "process already finished";
                case errc::wait_delay: return "wait delay expired";
                case errc::unsupported: return "descriptor number past the reactor's table";
                case errc::insecure_path: return "insecure path";
                case errc::invalid_argument: return "invalid command line";
                case errc::help_requested: return "help requested";
                case errc::library: return "dynamic library error";
                case errc::unknown_user: return "unknown user";
                case errc::unknown_group: return "unknown group";
                case errc::limit_exceeded: return "limit exceeded";
            }
            return "unknown io error";
        }
    }

    const std::error_category& category() noexcept {
        static const detail::IoCategory instance;
        return instance;
    }

    // The op, the path and the code's text; what a terminal or a log would
    // act on in the op and the path (the controls, the controls of
    // bidirectional text, the line and paragraph separators) and the bytes
    // that are not UTF-8 written as \xHH, valid UTF-8 kept (RULES 4
    // "Errors": a path a peer chose may hold CR, LF or ESC), by core's one
    // escape, in the message alone (path() stays the bytes given)
    auto error::message() const noexcept -> string {
        const std::string text = _category->message(_value);
        sgcl::detail::StringBuilder m;
        m.reserve(_op.size() + _path.size() + text.size() + 3);
        sgcl::detail::append_escaped_controls(m, _op.as_string_view());
        if (!_path.empty()) {
            if (!_op.empty()) {
                m.append(' ');
            }
            sgcl::detail::append_escaped_controls(m, _path.as_string_view());
        }
        if (!_op.empty() || !_path.empty()) {
            m.append(std::string_view(": "));
        }
        m.append(std::string_view(text));
        return m.finish();
    }
}

namespace sgcl::inline v1::io {
    error::error(error_code code, const string& op, const string& path, size_t count) noexcept
    : _value(code.value())
    , _count(count < UINT32_MAX ? static_cast<uint32_t>(count) : UINT32_MAX)
    , _category(&code.category())
    , _op(op)
    , _path(path) {
    }
}
