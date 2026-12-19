//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/imap/error.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/io/error.h>
#include <sgcl/net/imap/error.h>

#include <cstddef>
#include <string>
#include <string_view>
#include <system_error>

namespace sgcl::inline v1::net::imap {
    const std::error_category& category() noexcept {
        static const detail::ImapCategory instance;
        return instance;
    }
}

namespace sgcl::inline v1::net::imap::detail {
    errc code_of(std::string_view rc, bool bad) noexcept {
        auto is = [&](std::string_view s) {
            if (rc.size() != s.size()) {
                return false;
            }
            for (size_t i = 0; i < s.size(); ++i) {
                char c = rc[i];
                if (c >= 'a' && c <= 'z') {
                    c = char(c - 32);
                }
                if (c != s[i]) {
                    return false;
                }
            }
            return true;
        };
        if (is("NONEXISTENT") || is("TRYCREATE")) {
            return errc::nonexistent;
        }
        if (is("ALREADYEXISTS")) {
            return errc::already_exists;
        }
        if (is("OVERQUOTA")) {
            return errc::over_quota;
        }
        if (is("TOOBIG")) {
            return errc::too_big;
        }
        if (is("CANNOT")) {
            return errc::cannot;
        }
        if (is("LIMIT")) {
            return errc::limit;
        }
        if (is("INUSE")) {
            return errc::in_use;
        }
        if (is("NOPERM")) {
            return errc::no_perm;
        }
        if (is("EXPUNGEISSUE")) {
            return errc::expunged;
        }
        if (is("UNAVAILABLE")) {
            return errc::unavailable;
        }
        if (is("AUTHENTICATIONFAILED") || is("AUTHORIZATIONFAILED") || is("EXPIRED")) {
            return errc::authentication_failed;
        }
        if (is("PRIVACYREQUIRED")) {
            return errc::privacy_required;
        }
        return bad ? errc::bad : errc::no;
    }
}

namespace sgcl::inline v1::net::imap {
    namespace detail {
        auto ImapCategory::message(int c) const noexcept -> std::string {
            switch (static_cast<errc>(c)) {
                case errc::no: return "the server refused the command";
                case errc::bad: return "the server rejected the command as invalid";
                case errc::bye: return "the server closed the connection";
                case errc::malformed_response: return "malformed IMAP response";
                case errc::authentication_failed: return "authentication failed";
                case errc::starttls_unavailable: return "the server does not offer STARTTLS";
                case errc::not_supported: return "the server does not support the operation";
                case errc::nonexistent: return "no such mailbox";
                case errc::already_exists: return "the mailbox already exists";
                case errc::over_quota: return "over quota";
                case errc::too_big: return "too big";
                case errc::cannot: return "the operation cannot succeed";
                case errc::limit: return "past a limit of the server";
                case errc::in_use: return "the mailbox is in use";
                case errc::no_perm: return "permission denied";
                case errc::expunged: return "the message was expunged";
                case errc::unavailable: return "the server is unavailable";
                case errc::privacy_required: return "TLS required before the credentials";
                case errc::validity_changed: return "the mailbox's UIDVALIDITY changed";
            }
            return "unknown imap error";
        }
    }
}

namespace sgcl::inline v1::net::imap::detail {
    const char* response_code_of(const io::error& e) noexcept {
        if (e.code().category() != category()) {
            if (e.code() == std::errc::no_space_on_device || e.code() == std::errc::file_too_large) {
                return "OVERQUOTA";
            }
            if (e.is_not_found()) {
                return "NONEXISTENT";
            }
            if (e.is_exists()) {
                return "ALREADYEXISTS";
            }
            if (e.is_permission()) {
                return "NOPERM";
            }
            return "SERVERBUG";
        }
        switch (static_cast<errc>(e.code().value())) {
            case errc::nonexistent: return "NONEXISTENT";
            case errc::already_exists: return "ALREADYEXISTS";
            case errc::over_quota: return "OVERQUOTA";
            case errc::too_big: return "TOOBIG";
            case errc::cannot: return "CANNOT";
            case errc::limit: return "LIMIT";
            case errc::in_use: return "INUSE";
            case errc::no_perm: return "NOPERM";
            case errc::expunged: return "EXPUNGEISSUE";
            case errc::unavailable: return "UNAVAILABLE";
            case errc::authentication_failed: return "AUTHENTICATIONFAILED";
            case errc::privacy_required: return "PRIVACYREQUIRED";
            default: return nullptr;
        }
    }
}
