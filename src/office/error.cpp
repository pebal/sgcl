//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/office/error.h (DESIGN 570: the compiled library)
#include <sgcl/core/string.h>
#include <sgcl/office/error.h>
#include <sgcl/core/detail/text_checks.h>   // escape_controls (RULES 4 "Errors")

#include <string>

namespace sgcl::inline v1::office {
    string error::message() const {
        std::string m;
        // the part's and the cell's names and the detail come from the file
        if (!_part.empty()) {
            sgcl::detail::append_escaped_controls(m, _part.as_string_view());
        }
        if (!_cell.empty()) {
            if (!m.empty()) {
                m += ' ';
            }
            sgcl::detail::append_escaped_controls(m, _cell.as_string_view());
        }
        if (!m.empty()) {
            m += ": ";
        }
        if (!_detail.empty()) {
            sgcl::detail::append_escaped_controls(m, _detail.as_string_view());
        } else {
            switch (_why) {
                case reason::io: m += "input/output error"; break;
                case reason::not_recognized: m += "not a file of the format"; break;
                case reason::corrupt: m += "corrupt data"; break;
                case reason::unsupported: m += "unsupported feature"; break;
                case reason::limit_exceeded: m += "a limit of the reading passed"; break;
                case reason::unsupported_encryption: m += "unsupported encryption"; break;
                case reason::type_mismatch: m += "type mismatch"; break;
                case reason::invalid_argument: m += "invalid argument"; break;
                case reason::password_required: m += "a password is required"; break;
                case reason::wrong_password: m += "wrong password"; break;
                default: m += "no error"; break;
            }
        }
        return string(m);
    }
}
