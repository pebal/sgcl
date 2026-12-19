//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/utf8.h>
#include <sgcl/core/detail/os.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

// Text put into a line of a protocol or onto a terminal (DESIGN 540, the
// audit's group (e)):
//
// - has_line_break_or_nul(s): CR, LF or NUL in a value that a function
//   writes into a line of a protocol (a header of a mail, an argument of an
//   IMAP, POP3 or SMTP command, a field of HTTP/2). Such a byte ends the
//   line and lets the value write one of its own (a Bcc: header, a second
//   command), so the function refuses the value; once per argument, at the
//   entry of the call that builds the line.
// - has_control(s): any C0 control or DEL, for the values where the
//   protocol allows none (a tab allowed on request: an HTTP field value).
// - is_token(s): a token of RFC 9110 §5.6.2 (a method, a field name, a
//   parameter's name): one or more of the tchar bytes.
// - escape_controls(s), append_escaped_controls(out, s): the text with what
//   a terminal or a log would act on written out as \xHH, each byte: the C0
//   controls (ESC starts a sequence that moves the cursor, sets the title,
//   rewrites the screen; CR and LF forge a line of a log), DEL, the C1
//   controls U+0080 to U+009F (CSI, OSC as one character), the line and
//   paragraph separators U+2028 and U+2029, the controls of bidirectional
//   text (U+061C, U+200E, U+200F, U+202A to U+202E, U+2066 to U+2069, which
//   reorder what is shown: a name that reads as another), and the bytes
//   that are not UTF-8 (a lone 0x9B is CSI to a terminal reading 8-bit
//   controls). For text from outside on its way to a terminal, a log, a
//   syslog line or an error's message. A backslash is kept as it is: the
//   escape is for the eye, not to be read back. needs_escape(s) says
//   whether it would change s.
//
// Lengths written into fields of fixed width are checked with fits<T>
// (checked.h): fits<uint16_t>(n).
namespace sgcl::inline v1::detail {
    // Whether s holds CR, LF or NUL. The loop has no branch on the bytes:
    // the values it checks are short, and a branch costs more than the
    // bytes (the library's rule for byte loops)
    SGCL_API bool has_line_break_or_nul(std::string_view s) noexcept;

    // Whether s holds a C0 control (0x00-0x1F) or DEL (0x7F); with
    // allow_tab, HT (0x09) is not counted
    SGCL_API bool has_control(std::string_view s, bool allow_tab = false) noexcept;

    // tchar of RFC 9110 §5.6.2 as a set of 256 bits: a letter, a digit, or
    // one of !#$%&'*+-.^_`|~
    inline constexpr uint64_t TokenBits[4] = {
        0x03FF6CFA00000000ull,      // 0x00-0x3F: ! # $ % & ' * + - . and the digits
        0x57FFFFFFC7FFFFFEull,      // 0x40-0x7F: the letters, ^ _ ` | ~
        0, 0,
    };

    SGCL_INLINE_HOT constexpr bool token_byte(unsigned char c) noexcept {
        return (TokenBits[c >> 6] >> (c & 63)) & 1;
    }

    // Whether s is a token: not empty, every byte a tchar (no branch on
    // the bytes)
    constexpr bool is_token(std::string_view s) noexcept {
        uint64_t all = 1;
        for (char c : s) {
            all &= TokenBits[static_cast<unsigned char>(c) >> 6] >> (static_cast<unsigned char>(c) & 63);
        }
        return !s.empty() && (all & 1);
    }

    // Whether a code point past ASCII is escaped: a C1 control, a line or
    // paragraph separator, a control of bidirectional text
    SGCL_INLINE_HOT constexpr bool escaped_code_point(char32_t cp) noexcept {
        return cp < 0xA0 || cp == 0x061C || cp == 0x200E || cp == 0x200F || (cp >= 0x2028 && cp <= 0x202E)
            || (cp >= 0x2066 && cp <= 0x2069);
    }

    // Whether escape_controls would change s
    constexpr bool needs_escape(std::string_view s) noexcept {
        for (size_t i = 0; i < s.size();) {
            const auto c = static_cast<unsigned char>(s[i]);
            if (c >= 0x20 && c < 0x7F) {
                ++i;
                continue;
            }
            if (c < 0x80) {
                return true;
            }
            auto [cp, n] = utf8::decode(s, i);
            if (n == 1 || escaped_code_point(cp)) {    // not UTF-8, or a code point escaped
                return true;
            }
            i += n;
        }
        return false;
    }

    // s appended to `out` with what escape_controls escapes written as
    // \xHH; the runs of bytes kept go in one append each
    SGCL_API void append_escaped_controls(std::string& out, std::string_view s);

    // s with the C0 controls, DEL, the C1 controls, the separators and the
    // controls of bidirectional text, and the bytes that are not UTF-8,
    // written as \xHH (each byte of a code point's encoding: CSI is
    // \xC2\x9B, U+202E is \xE2\x80\xAE)
    SGCL_API std::string escape_controls(std::string_view s);
}
