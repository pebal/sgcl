//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/pop3/error.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/net/pop3/error.h>

#include <cstddef>
#include <string>
#include <string_view>
#include <system_error>

namespace sgcl::inline v1::net::pop3 {
    const std::error_category& category() noexcept {
        static const detail::Pop3Category instance;
        return instance;
    }
}

namespace sgcl::inline v1::net::pop3::detail {
    errc code_of_reply(std::string_view text, errc fallback) noexcept {
        if (text.size() < 2 || text.front() != '[') {
            return fallback;
        }
        size_t end = text.find(']');
        if (end == std::string_view::npos) {
            return fallback;
        }
        std::string code;
        for (char c : text.substr(1, end - 1)) {
            code += char(c >= 'a' && c <= 'z' ? c - 32 : c);
        }
        if (code == "IN-USE") {
            return errc::in_use;
        }
        if (code == "LOGIN-DELAY") {
            return errc::login_delay;
        }
        if (code == "SYS/TEMP") {
            return errc::sys_temp;
        }
        if (code == "SYS/PERM") {
            return errc::sys_perm;
        }
        if (code == "AUTH") {
            return errc::authentication_failed;
        }
        return fallback;
    }
}

namespace sgcl::inline v1::net::pop3 {
    namespace detail {
        auto Pop3Category::message(int c) const noexcept -> std::string {
            switch (static_cast<errc>(c)) {
                case errc::err: return "the server refused the command";
                case errc::malformed_response: return "malformed POP3 response";
                case errc::authentication_failed: return "authentication failed";
                case errc::starttls_unavailable: return "the server does not offer STLS";
                case errc::not_supported: return "the server does not support the command";
                case errc::in_use: return "the maildrop is in use";
                case errc::login_delay: return "logged in too soon";
                case errc::sys_temp: return "temporary server failure";
                case errc::sys_perm: return "permanent server failure";
                case errc::no_such_message: return "no such message";
            }
            return "unknown pop3 error";
        }
    }
}
