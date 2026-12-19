//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/expected.h>
#include <sgcl/io/error.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>

#include <string>
#include <string_view>

namespace sgcl::inline v1::io {
    // The words of a POSIX shell both ways, Python's shlex: an argument
    // quoted so that sh reads it back as it was (a command an SSH server
    // runs is text for the user's shell), and a line of text split into
    // arguments as sh splits it, quotes and backslashes taken, nothing
    // expanded.

    namespace detail {
        // The bytes shlex.quote leaves bare: letters and digits of ASCII
        // and @%+=:,./-_
        SGCL_API bool shell_safe(unsigned char c) noexcept;

        SGCL_API void append_quoted(std::string& out, std::string_view arg) noexcept;
    }

    // An argument as sh reads it back: as it is when it holds only
    // letters, digits and @%+=:,./-_ (and is not empty), else in single
    // quotes with a quote in it written '"'"' — shlex.quote's text, byte
    // for byte
    SGCL_API string shell_quote(string_view arg) noexcept;

    // The arguments quoted each and joined by spaces: a command line sh
    // splits back into them (shlex.join)
    SGCL_API string shell_quote(const vector<string>& args) noexcept;

    // A line of text split into arguments as a POSIX shell splits a
    // command (shlex.split): words between blanks (space, tab, new line);
    // outside quotes a backslash takes the next character as it is, a
    // backslash and a new line are nothing; single quotes take everything
    // to the next one; double quotes everything to the next unescaped
    // one, a backslash in them escaping only $ ` " \ and a new line; '' and
    // "" make an empty word. Nothing is expanded ($NAME, globs, ~), and ; |
    // & # are characters of a word. A quote left open or a backslash at
    // the end is errc::invalid_argument, the reason in the error's path
    // and the offset of the quote or the backslash its count
    SGCL_API expected<vector<string>, error> shell_split(string_view text) noexcept;
}
