//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/text_checks.h>
#include <sgcl/core/string.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// The text of a mail's head (RFC 5322, RFC 2045, RFC 2047, RFC 2231, RFC
// 6532): the tokens of a structured field, the encoded words, the
// parameters of Content-Type and Content-Disposition, the folding of a
// line, the choice of a charset's conversion; what email.h builds on.
namespace sgcl::inline v1::encoding::detail {
    using namespace sgcl::detail;

    SGCL_INLINE_HOT constexpr char mail_lower(char c) noexcept {
        return c >= 'A' && c <= 'Z' ? char(c + 32) : c;
    }

    inline constexpr bool mail_iequal(std::string_view a, std::string_view b) noexcept {
        if (a.size() != b.size()) {
            return false;
        }
        for (size_t i = 0; i < a.size(); ++i) {
            if (mail_lower(a[i]) != mail_lower(b[i])) {
                return false;
            }
        }
        return true;
    }

    SGCL_API std::string mail_lowered(std::string_view s);

    SGCL_INLINE_HOT constexpr bool mail_wsp(char c) noexcept {
        return c == ' ' || c == '\t';
    }

    // A control character of a field's value (RFC 5322 §3.2.3's obs-NO-WS-CTL
    // and CR, LF, NUL): every C0 control but HTAB, and DEL
    SGCL_INLINE_HOT constexpr bool mail_ctl(char c) noexcept {
        return (uint8_t(c) < 0x20 && c != '\t') || uint8_t(c) == 0x7F;
    }

    // Whether a program's text holds a control character (CR and LF
    // among them): such a value would end the line it is written into
    SGCL_INLINE_HOT bool mail_has_ctl(std::string_view s) noexcept {
        return sgcl::detail::has_control(s, true);   // mail_ctl's characters: C0 but tab, and DEL
    }

    // An RFC 2045 token: printable ASCII but the tspecials, one at least
    SGCL_API bool mail_token(std::string_view s) noexcept;

    SGCL_API std::string_view mail_trim(std::string_view s) noexcept;

    // atext of RFC 5322 §3.2.3, with the bytes of UTF-8 past ASCII that
    // RFC 6532 §3.2 adds
    SGCL_INLINE_HOT constexpr bool mail_atext(uint8_t c) noexcept {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c >= 0x80) {
            return true;
        }
        switch (c) {
            case '!': case '#': case '$': case '%': case '&': case '\'': case '*': case '+': case '-': case '/':
            case '=': case '?': case '^': case '_': case '`': case '{': case '|': case '}': case '~':
                return true;
            default:
                return false;
        }
    }

    // A token's character of RFC 2045 §5.1: printable ASCII but the
    // tspecials
    SGCL_INLINE_HOT constexpr bool mime_token_char(uint8_t c) noexcept {
        if (c <= 32 || c >= 127) {
            return false;
        }
        switch (c) {
            case '(': case ')': case '<': case '>': case '@': case ',': case ';': case ':': case '\\': case '"':
            case '/': case '[': case ']': case '?': case '=':
                return false;
            default:
                return true;
        }
    }

    SGCL_API bool mail_token(std::string_view s) noexcept;

    // ftext of RFC 5322 §3.6.8: the characters of a field's name
    SGCL_INLINE_HOT constexpr bool mail_ftext(uint8_t c) noexcept {
        return c >= 33 && c <= 126 && c != ':';
    }

    SGCL_API bool mail_field_name_ok(std::string_view s) noexcept;

    SGCL_API bool mail_ascii(std::string_view s) noexcept;

    // The folded lines of a field's value joined (RFC 5322 §2.2.3: a CRLF
    // before white space taken out; a bare LF the same)
    SGCL_API std::string mail_unfold(std::string_view s);

    // Random letters and digits, for a boundary and a Message-ID: drawn
    // from a generator of the thread seeded once from std::random_device
    // (the module sits below crypto; uniqueness is what is wanted, and
    // the boundary is checked against the content anyway)
    SGCL_API void mail_random(std::string& out, size_t n);

    // Bytes in a charset as UTF-8: the charsets txt converts, UTF-8 and
    // ASCII as they are; false for a charset nobody here knows (the bytes
    // then are the caller's to keep)
    SGCL_API bool mail_charset_to_utf8(std::string_view bytes, std::string_view charset, std::string& out);

    // The same where the bytes need converting, into a string of its own;
    // nullopt where they are UTF-8 already (UTF-8, ASCII, ASCII in a single
    // byte encoding) or the charset is one nobody here knows: the caller
    // reads them where they lie
    SGCL_API optional<string> mail_charset_converted(std::string_view bytes, std::string_view charset);

    // A base64 text of a mail decoded the way the readers of mail do: the
    // line breaks skipped, and when the text holds anything else (white
    // space, characters outside the alphabet, padding in the middle, a
    // group cut short) only the characters of the alphabet taken, up to
    // the first padding
    SGCL_API void mail_base64(std::string_view text, std::string& out);

    // RFC 2047 §4.2: the Q encoding's text decoded ('_' a space)
    SGCL_API void mail_q_decode(std::string_view text, std::string& out);

    // One encoded word at the start of s ("=?charset?Q?text?=", with an
    // RFC 2231 language after a '*'): its charset and its bytes, and how
    // much of s it took; false when s does not begin with one
    struct MailWord {
        std::string_view charset;
        std::string bytes;
        size_t size = 0;
    };

    // The places mail_word_at looks for, each found once for a run of
    // words: the first '?', "?=" and CR or LF at or after a place, kept
    // while the places asked for do not pass them. A text of many openers
    // ("=?a?q?x" repeated, no "?=" anywhere) searched to its end for each
    // was quadratic; with the places kept, every byte is passed once
    struct MailWordScan {
        struct Found {
            size_t from = std::string_view::npos;   // the place searched from; npos: nothing searched yet
            size_t at = std::string_view::npos;     // what was found there, npos for nothing
        };
        Found question, close, line;

        template<class Find>
        SGCL_INLINE_HOT static size_t cached(Found& f, size_t from, Find find) noexcept {
            if (f.from != std::string_view::npos && from >= f.from && (f.at == std::string_view::npos || from <= f.at)) {
                return f.at;   // nothing between f.from and f.at: the same answer
            }
            f.from = from;
            f.at = find(from);
            return f.at;
        }
    };

    // An encoded word at s[i] (RFC 2047 §2): =?charset?q-or-b?text?=,
    // the charset's language (*lang) dropped; its bytes, its charset and how
    // much of s it took; false when s[i] does not begin one
    SGCL_API bool mail_word_at(std::string_view s, size_t i, MailWord& w, MailWordScan& scan);

    // Unstructured text with its encoded words decoded (RFC 2047 §6): the
    // white space between two encoded words dropped, the bytes of adjacent
    // words of one charset converted together (a character split between
    // two is whole again), a word of a charset nobody here knows left as
    // it was written. As the readers of mail do, a word is found anywhere,
    // a quoted string's inside included.
    SGCL_API std::string mail_decode_words(std::string_view s);

    // The tokens of a structured field (RFC 5322 §3.2): comments, quoted
    // strings, atoms, domain literals, the specials. Lenient as the
    // obsolete syntax of §4 is: white space and comments anywhere between
    // tokens, a quoted pair of any character.
    struct MailLexer {
        std::string_view s;
        size_t i = 0;
        std::string last_comment;   // the text of the last comment skipped

        SGCL_INLINE_HOT bool done() const noexcept {
            return i >= s.size();
        }

        SGCL_INLINE_HOT char peek() const noexcept {
            return i < s.size() ? s[i] : '\0';
        }

        // White space and comments; false for a comment never closed
        SGCL_API bool skip_cfws();

        // A quoted string's content, the quoted pairs taken; false when
        // it is not closed
        SGCL_API bool quoted(std::string& out);

        // A run of atext; with dots too for a dot-atom (or obs-phrase)
        SGCL_API std::string_view atom(bool dots) noexcept;

        // A domain literal, "[...]" as written, its line breaks (a fold
        // inside it, a quoted one) dropped (kept, a CR LF in a program's
        // "a@[x\r\nBcc: ...]" was a line of the head); false when not closed
        SGCL_API bool literal(std::string& out);
    };

    // A mailbox as parsed: the display name (decoded) and the addr-spec
    struct MailMailbox {
        std::string name;
        std::string addr;
    };

    // A phrase (display name): words of atoms (with dots, obs-phrase) and
    // quoted strings, joined by one space, each word's encoded words
    // decoded. Stops before a special that is not a word.
    SGCL_API bool mail_phrase(MailLexer& lx, std::string& out, bool& any);

    // local-part "@" domain, the obsolete forms (words joined by dots,
    // CFWS between them) taken and written back in the plain form
    SGCL_API bool mail_addr_spec(MailLexer& lx, std::string& out);

    // An angle-addr after its '<': an obsolete route ("@a,@b:") skipped,
    // the addr-spec, the '>'
    SGCL_API bool mail_angle_addr(MailLexer& lx, std::string& addr);

    // One mailbox: name-addr or addr-spec; an addr-spec's comment is its
    // name when it has no other (Appendix A.5's "(John Doe)")
    SGCL_API bool mail_mailbox(MailLexer& lx, MailMailbox& m);

    // An address list (RFC 5322 §3.4, §4.4): mailboxes and groups, a
    // group's members in its place, empty elements (",,") skipped; false
    // for text that is not one
    SGCL_API bool mail_address_list_in(MailLexer& lx, std::vector<MailMailbox>& out);

    // The same over a whole text; fail_at, when given, is where the text
    // stops being a list
    SGCL_API bool mail_address_list(std::string_view text, std::vector<MailMailbox>& out, size_t* fail_at);

    // RFC 2047 §5 (3): the characters an encoded word in a phrase may
    // hold as themselves in the Q encoding
    SGCL_INLINE_HOT constexpr bool mail_q_plain(uint8_t c) noexcept {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '!' || c == '*' || c == '+'
               || c == '-' || c == '/';
    }

    // The length of a UTF-8 sequence starting with c (1 for a byte that
    // does not start one: it is a unit of its own)
    SGCL_INLINE_HOT constexpr size_t mail_utf8_len(uint8_t c) noexcept {
        return c < 0xC0 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : c < 0xF8 ? 4 : 1;
    }

    // Text as encoded words of UTF-8 (RFC 2047 §4, §5), each at most 75
    // characters, never a character split between two; Q or B, the
    // shorter. The words are separated by one space.
    SGCL_API void mail_encode_words(std::string_view text, std::string& out);

    // Whether a word of unstructured text must go as an encoded word: a
    // byte past ASCII (without RFC 6532), a control, or what a reader
    // would take for an encoded word
    SGCL_API bool mail_word_needs_encoding(std::string_view w, bool utf8) noexcept;

    // The longest line of a mail's head (RFC 5322 §2.1.1), its CRLF not
    // counted
    inline constexpr size_t MailMaxLine = 998;

    // The longest word of unstructured text a field of the name may hold
    // as it is: the rest of a line after "Name: ", never less than an
    // encoded word's 75
    SGCL_INLINE_HOT size_t mail_word_room(std::string_view name) noexcept {
        const size_t used = name.size() + 2;
        return used + 75 < MailMaxLine ? MailMaxLine - used : 75;
    }

    // Unstructured text (a Subject) as a field's value: the words that
    // need it as encoded words, a run of such words together with the
    // spaces between them, the others as they are; line breaks and
    // controls of the text are spaces (a value never ends its line). A
    // word longer than max_word, which no fold could put on a line of 998
    // (RFC 5322 §2.1.1), goes as encoded words too: they are at most 75
    // characters each, a space between them, and a reader joins them back
    // into the word
    SGCL_API std::string mail_encode_unstructured(std::string_view text, bool utf8, size_t max_word = MailMaxLine - 2);

    // A display name as a phrase: atoms as they are, a quoted string when
    // it holds specials, encoded words when it holds what neither can
    SGCL_API void mail_write_phrase(std::string_view name, bool utf8, std::string& out);

    // An addr-spec as written: the local part a dot-atom when it is one
    // (a quoted one written by the parser stays quoted), the domain in
    // ASCII by IDNA when the head may not hold UTF-8
    SGCL_API void mail_write_addr(std::string_view whole, bool utf8, std::string& out);

    SGCL_API void mail_write_mailbox(std::string_view name, std::string_view addr, bool utf8, std::string& out);

    // A field's line written and folded (RFC 5322 §2.2.3): "Name: value",
    // broken before white space so that a line takes at most 78
    // characters where the value lets it (a word longer than that stays
    // whole); white space inside a quoted string is not a place to break
    // when quoted says so. A word that would make a line longer than the
    // 998 of §2.1.1 is invalid_argument: no fold can write it, and a line
    // past it is refused or broken by the servers on the way (a signature
    // over it broken with it). Unstructured text never has one: its long
    // words are encoded words (mail_encode_unstructured).
    SGCL_API void mail_fold_field(std::string& out, std::string_view name, std::string_view value, bool quoted = true);

    // A parameter of Content-Type or Content-Disposition (RFC 2045 §5.1,
    // RFC 2183, RFC 2231): its name lower case, its value decoded
    struct MailParam {
        std::string name;
        std::string value;
    };

    // "type/subtype; a=b; c*=utf-8''%C5%BC" read: the value before the
    // first ';' (lower case, trimmed), and the parameters with the
    // continuations of RFC 2231 joined and their charset converted, a
    // quoted value's encoded words decoded (what Outlook writes for a
    // file's name), appended to params. Lenient: a parameter without '='
    // or a value that is not a token is taken as far as it goes. A control
    // character (CR, LF among them) ends the type and a parameter's name:
    // what follows it is passed over to the next ';', never a part of a
    // type or a name that a writer would put into a line (a parameter's
    // value keeps its controls: mail_write_param encodes them). Linear: the
    // pieces of one name found together once, not by a scan of all of
    // them for each.
    SGCL_API std::string mail_parse_params(std::string_view text, std::vector<MailParam>& params);

    // A parameter written: a token as it is, printable ASCII as a quoted
    // string, anything else by RFC 2231 in UTF-8 (name*=utf-8''...), in
    // sections of at most 60 characters when long, each on its own line
    SGCL_API void mail_write_param(std::string& out, std::string_view name, std::string_view value);
}
