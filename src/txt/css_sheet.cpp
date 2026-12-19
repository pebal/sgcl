//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The stylesheet half of sgcl/txt/css.h (DESIGN 615): CSS Syntax Level 3's
// tokenizer and "parse a stylesheet" (with CSS Nesting's rules in a style
// rule's block), the sheet written out, minify_css and inline_css. Written
// from the standards (CSS Syntax 3, CSS Cascade 4, CSS Color 4's named
// colours); never from another implementation.
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/txt/css.h>
#include <sgcl/txt/html.h>
#include <sgcl/txt/number.h>
#include <src/txt/css_state.h>
#include <src/txt/detail/html_tree.h>
#include <src/txt/detail/string_out.h>
#include <src/txt/detail/text_out.h>
#include <src/txt/html_state.h>
#include <sgcl/core/detail/keyed_hash.h>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

// The tokenizer's scans of white space, identifiers and strings sixteen
// bytes at a time (src/core/detail/text_simd.h), or byte by byte: one switch,
// the scalar form kept beside the vector one for the A/B (ab-pairs.md, c1-g2-fix2)
#if !defined(SGCL_CSS_SCAN_SIMD)
// The scalar scans are the default: the performance audit of 2026-10-18 measured the NEON scans slower
// (css parse 2.38 -> 2.89 ms, +10..21 %; minify +1.6..7.9 %, 2 series); the SIMD form stays for a later A/B
#define SGCL_CSS_SCAN_SIMD 0
#endif

namespace sgcl::inline v1::txt {
    namespace detail {
        //----------------------------------------------------------------
        // The tokenizer (CSS Syntax 3, 4)
        //----------------------------------------------------------------
        // The text is read where it lies: its preprocessing (3.3) is a
        // reading of it — CR LF, CR and FF are a line feed, NUL and every
        // byte of UTF-8 past ASCII (an invalid one read as U+FFFD) a code
        // point past ASCII, which is all the tokenizer asks of them — so a
        // token's offsets are the text's own
        class CssLexer {
        public:
            explicit CssLexer(std::string_view s) noexcept
            : _s(s) {
            }

            // the next token; false at the end of the text
            bool next(css_token& t) {
                if (_i >= _s.size()) {
                    return false;
                }
                const size_t start = _i;
                t = css_token();
                t.kind = _consume(t);
                t.begin = uint32_t(start);
                t.end = uint32_t(_i);
                return true;
            }

            static bool newline(int c) noexcept {
                return c == '\n' || c == '\r' || c == '\f';
            }

            static bool white(int c) noexcept {
                return newline(c) || c == ' ' || c == '\t';
            }

            static bool digit(int c) noexcept {
                return c >= '0' && c <= '9';
            }

            static bool hex(int c) noexcept {
                return digit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
            }

            // a letter, _, past ASCII; NUL is U+FFFD after the preprocessing
            static bool ident_start(int c) noexcept {
                return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c >= 0x80 || c == 0;
            }

            static bool ident_char(int c) noexcept {
                return ident_start(c) || digit(c) || c == '-';
            }

            static bool non_printable(int c) noexcept {
                return (c >= 0 && c <= 8 && c != 0) || c == 0x0B || (c >= 0x0E && c <= 0x1F) || c == 0x7F;
            }

        private:
            static constexpr int Eof = -1;

            std::string_view _s;
            size_t _i = 0;

            int _at(size_t k = 0) const noexcept {
                return _i + k < _s.size() ? int(uint8_t(_s[_i + k])) : Eof;
            }

            // a line feed of the preprocessed text: CR LF one
            void _newline() noexcept {
                if (_at() == '\r' && _at(1) == '\n') {
                    _i += 2;
                } else {
                    ++_i;
                }
            }

            bool _valid_escape(size_t k) const noexcept {
                return _at(k) == '\\' && !newline(_at(k + 1));
            }

            bool _starts_ident(size_t k) const noexcept {
                int c = _at(k);
                if (c == '-') {
                    int d = _at(k + 1);
                    return ident_start(d) || d == '-' || _valid_escape(k + 1);
                }
                if (ident_start(c) && c != Eof) {
                    return true;
                }
                return c == '\\' && _valid_escape(k);
            }

            bool _starts_number(size_t k) const noexcept {
                int c = _at(k);
                if (c == '+' || c == '-') {
                    return digit(_at(k + 1)) || (_at(k + 1) == '.' && digit(_at(k + 2)));
                }
                if (c == '.') {
                    return digit(_at(k + 1));
                }
                return digit(c);
            }

            // after the backslash (4.3.7)
            void _escape() noexcept {
                if (hex(_at())) {
                    for (int n = 0; n < 6 && hex(_at()); ++n) {
                        ++_i;
                    }
                    if (white(_at())) {
                        if (newline(_at())) {
                            _newline();
                        } else {
                            ++_i;
                        }
                    }
                    return;
                }
                if (_at() == Eof) {
                    return;
                }
                _code_point();
            }

            void _code_point() noexcept {
                int c = _at();
                size_t n = c < 0x80 ? 1 : c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1;
                size_t k = 1;
                while (k < n && _i + k < _s.size() && (uint8_t(_s[_i + k]) & 0xC0) == 0x80) {
                    ++k;
                }
                _i += k;
            }

#if SGCL_CSS_SCAN_SIMD
            using Bytes16 = sgcl::detail::text_simd::Bytes16;

            // the lanes of a byte of an identifier (ident_char)
            static Bytes16 ident_lanes(Bytes16 v) noexcept {
                return v.in_range('a', 'z') | v.in_range('A', 'Z') | v.in_range('0', '9') | v.eq('_') | v.eq('-')
                     | v.high() | v.eq(0);
            }

            // the first place at or after _i where the vector and the byte forms hold, or the end
            template<class Vector, class Scalar>
            size_t _find(Vector vector, Scalar scalar) const noexcept {
                const char* end = _s.data() + _s.size();
                return size_t(sgcl::detail::text_simd::find_if(_s.data() + _i, end, vector, scalar) - _s.data());
            }
#endif

            // a run of white space (CR LF, CR, LF, FF, space, tab: each white)
            void _white_run() noexcept {
#if SGCL_CSS_SCAN_SIMD
                _i = _find([](Bytes16 v) {
                    return Bytes16::splat(0xFF).but_not(v.in_range('\t', '\n') | v.in_range('\f', '\r') | v.eq(' '));
                }, [](uint8_t b) { return !white(b); });
#else
                while (white(_at())) {
                    newline(_at()) ? _newline() : void(++_i);
                }
#endif
            }

            void _ident_sequence() noexcept {
                for (;;) {
#if SGCL_CSS_SCAN_SIMD
                    _i = _find([](Bytes16 v) { return Bytes16::splat(0xFF).but_not(ident_lanes(v)); },
                               [](uint8_t b) { return !ident_char(b); });
                    if (_valid_escape(0)) {
#else
                    if (_at() != Eof && ident_char(_at())) {
                        ++_i;
                    } else if (_valid_escape(0)) {
#endif
                        ++_i;
                        _escape();
                    } else {
                        return;
                    }
                }
            }

            // 4.3.12: the number's value and its type
            void _number(css_token& t) {
                const size_t from = _i;
                bool integer = true;
                if (_at() == '+' || _at() == '-') {
                    ++_i;
                }
                while (digit(_at())) {
                    ++_i;
                }
                if (_at() == '.' && digit(_at(1))) {
                    integer = false;
                    _i += 2;
                    while (digit(_at())) {
                        ++_i;
                    }
                }
                if ((_at() == 'e' || _at() == 'E')
                    && (digit(_at(1)) || ((_at(1) == '+' || _at(1) == '-') && digit(_at(2))))) {
                    integer = false;
                    _i += digit(_at(1)) ? 1 : 2;
                    while (digit(_at())) {
                        ++_i;
                    }
                }
                // whatever the C locale's LC_NUMERIC: strtod read 0.5 as 0
                // under de_DE (from_chars; past a double's range the
                // infinity or the zero the digits say)
                t.number = cldr::double_of_text(_s.substr(from, _i - from));
                t.integer = integer;
            }

            css_token_kind _numeric(css_token& t) {
                _number(t);
                if (_starts_ident(0)) {
                    _ident_sequence();
                    return css_token_kind::dimension;
                }
                if (_at() == '%') {
                    ++_i;
                    return css_token_kind::percentage;
                }
                return css_token_kind::number;
            }

            // whether the identifier at [from, to) is "url", its escapes read
            bool _is_url(size_t from, size_t to) const noexcept {
                char made[3];
                size_t n = 0;
                size_t i = from;
                while (i < to) {
                    if (n == 3) {
                        return false;
                    }
                    char c = _s[i];
                    if (c == '\\') {
                        // an escape spelling a letter: a hex escape of up to
                        // six digits, or the character itself
                        size_t j = i + 1;
                        unsigned v = 0;
                        size_t digits = 0;
                        while (j < to && digits < 6 && hex(uint8_t(_s[j]))) {
                            char h = _s[j];
                            v = v * 16 + unsigned(h <= '9' ? h - '0' : (h | 0x20) - 'a' + 10);
                            ++j;
                            ++digits;
                        }
                        if (digits) {
                            if (j < to && white(uint8_t(_s[j]))) {
                                ++j;
                            }
                            if (v > 0x7F) {
                                return false;
                            }
                            c = char(v);
                        } else if (j < to) {
                            c = _s[j];
                            ++j;
                        } else {
                            return false;
                        }
                        i = j;
                    } else {
                        ++i;
                    }
                    made[n++] = char(c >= 'A' && c <= 'Z' ? c + 32 : c);
                }
                return n == 3 && made[0] == 'u' && made[1] == 'r' && made[2] == 'l';
            }

            void _bad_url_remnants() noexcept {
                for (;;) {
                    int c = _at();
                    if (c == Eof) {
                        return;
                    }
                    if (c == ')') {
                        ++_i;
                        return;
                    }
                    if (_valid_escape(0)) {
                        ++_i;
                        _escape();
                        continue;
                    }
                    _code_point();
                }
            }

            // 4.3.6, after url( and its white space
            css_token_kind _url() {
                while (white(_at())) {
                    newline(_at()) ? _newline() : void(++_i);
                }
                for (;;) {
                    int c = _at();
                    if (c == ')') {
                        ++_i;
                        return css_token_kind::url;
                    }
                    if (c == Eof) {
                        return css_token_kind::url;
                    }
                    if (white(c)) {
                        while (white(_at())) {
                            newline(_at()) ? _newline() : void(++_i);
                        }
                        if (_at() == ')') {
                            ++_i;
                            return css_token_kind::url;
                        }
                        if (_at() == Eof) {
                            return css_token_kind::url;
                        }
                        _bad_url_remnants();
                        return css_token_kind::bad_url;
                    }
                    if (c == '"' || c == '\'' || c == '(' || non_printable(c)) {
                        _bad_url_remnants();
                        return css_token_kind::bad_url;
                    }
                    if (c == '\\') {
                        if (_valid_escape(0)) {
                            ++_i;
                            _escape();
                            continue;
                        }
                        _bad_url_remnants();
                        return css_token_kind::bad_url;
                    }
                    _code_point();
                }
            }

            css_token_kind _ident_like() {
                const size_t from = _i;
                _ident_sequence();
                if (_at() == '(' && _is_url(from, _i)) {
                    ++_i;
                    while (white(_at()) && white(_at(1))) {
                        newline(_at()) ? _newline() : void(++_i);
                    }
                    int c = _at();
                    if (c == '"' || c == '\'' || (white(c) && (_at(1) == '"' || _at(1) == '\''))) {
                        return css_token_kind::function;
                    }
                    return _url();
                }
                if (_at() == '(') {
                    ++_i;
                    return css_token_kind::function;
                }
                return css_token_kind::ident;
            }

            // 4.3.5, after the quote
            css_token_kind _string(int quote) {
                for (;;) {
                    int c = _at();
                    if (c == Eof) {
                        return css_token_kind::string;
                    }
                    if (c == quote) {
                        ++_i;
                        return css_token_kind::string;
                    }
                    if (newline(c)) {
                        return css_token_kind::bad_string;
                    }
                    if (c == '\\') {
                        ++_i;
                        if (_at() == Eof) {
                            continue;
                        }
                        if (newline(_at())) {
                            _newline();
                            continue;
                        }
                        _escape();
                        continue;
                    }
#if SGCL_CSS_SCAN_SIMD
                    // up to the next quote, backslash or line feed: what
                    // _code_point steps over (a code point's continuation
                    // bytes are none of them), sixteen bytes at a time
                    const auto stops = sgcl::detail::text_simd::small_set(quote, '\\', '\n', '\r', '\f');
                    _i = _find([&](Bytes16 v) { return stops.match(v); },
                               [&](uint8_t b) { return stops.contains(b); });
#else
                    _code_point();
#endif
                }
            }

            css_token_kind _consume(css_token& t) {
                int c = _at();
                if (c == '/' && _at(1) == '*') {
                    size_t end = _s.find("*/", _i + 2);
                    _i = end == std::string_view::npos ? _s.size() : end + 2;
                    return css_token_kind::comment;
                }
                if (white(c)) {
                    _white_run();
                    return css_token_kind::whitespace;
                }
                switch (c) {
                    case '"':
                    case '\'':
                        ++_i;
                        return _string(c);
                    case '#':
                        if (ident_char(_at(1)) || _valid_escape(1)) {
                            ++_i;
                            t.id = _starts_ident(0);
                            _ident_sequence();
                            return css_token_kind::hash;
                        }
                        ++_i;
                        return css_token_kind::delim;
                    case '(': ++_i; return css_token_kind::open_paren;
                    case ')': ++_i; return css_token_kind::close_paren;
                    case '[': ++_i; return css_token_kind::open_square;
                    case ']': ++_i; return css_token_kind::close_square;
                    case '{': ++_i; return css_token_kind::open_curly;
                    case '}': ++_i; return css_token_kind::close_curly;
                    case ',': ++_i; return css_token_kind::comma;
                    case ':': ++_i; return css_token_kind::colon;
                    case ';': ++_i; return css_token_kind::semicolon;
                    case '+':
                    case '.':
                        if (_starts_number(0)) {
                            return _numeric(t);
                        }
                        ++_i;
                        return css_token_kind::delim;
                    case '-':
                        if (_starts_number(0)) {
                            return _numeric(t);
                        }
                        if (_at(1) == '-' && _at(2) == '>') {
                            _i += 3;
                            return css_token_kind::cdc;
                        }
                        if (_starts_ident(0)) {
                            return _ident_like();
                        }
                        ++_i;
                        return css_token_kind::delim;
                    case '<':
                        if (_at(1) == '!' && _at(2) == '-' && _at(3) == '-') {
                            _i += 4;
                            return css_token_kind::cdo;
                        }
                        ++_i;
                        return css_token_kind::delim;
                    case '@':
                        if (_starts_ident(1)) {
                            ++_i;
                            _ident_sequence();
                            return css_token_kind::at_keyword;
                        }
                        ++_i;
                        return css_token_kind::delim;
                    case '\\':
                        if (_valid_escape(0)) {
                            return _ident_like();
                        }
                        ++_i;
                        return css_token_kind::delim;
                    default:
                        break;
                }
                if (digit(c)) {
                    return _numeric(t);
                }
                if (ident_start(c)) {
                    return _ident_like();
                }
                _code_point();
                return css_token_kind::delim;
            }
        };

        // The tokens of a text, at most `most`; `cut` set where more were left
        void css_lex(std::string_view text, size_t most, std::vector<css_token>& out, bool& cut) {
            CssLexer lexer(text);
            css_token t;
            cut = false;
            while (lexer.next(t)) {
                if (out.size() == most) {
                    cut = true;
                    return;
                }
                out.push_back(t);
            }
        }

        bool css_ascii_ci(std::string_view a, std::string_view b) noexcept {
            if (a.size() != b.size()) {
                return false;
            }
            for (size_t i = 0; i < a.size(); ++i) {
                char x = a[i] >= 'A' && a[i] <= 'Z' ? char(a[i] + 32) : a[i];
                if (x != b[i]) {
                    return false;
                }
            }
            return true;
        }

        std::string css_lower(std::string_view s) {
            std::string out(s);
            for (char& c : out) {
                if (c >= 'A' && c <= 'Z') {
                    c = char(c + 32);
                }
            }
            return out;
        }

        // A name's text as kept: the white space a hex escape at its end took
        // as its own taken off (`\\b ` is `\\b`), so one written back reads the same
        // How many bytes at the end of a token's text are the white space a hex
        // escape took as its own (`\\1 `: one; CR LF: two), 0 where none: an
        // escaped space (`\\ `) is the name's own and stays
        size_t css_escape_space(std::string_view v) noexcept {
            if (v.empty() || !CssLexer::white(uint8_t(v.back()))) {
                return 0;
            }
            size_t ws = v.size() >= 2 && v[v.size() - 2] == '\r' && v.back() == '\n' ? 2 : 1;
            size_t k = v.size() - ws;
            size_t digits = 0;
            while (k > 0 && digits < 6 && CssLexer::hex(uint8_t(v[k - 1]))) {
                --k;
                ++digits;
            }
            if (!digits) {
                return 0;
            }
            size_t slashes = 0;
            for (size_t i = k; i > 0 && v[i - 1] == '\\'; --i) {
                ++slashes;
            }
            return slashes % 2 == 1 ? ws : 0;
        }

        std::string css_name_of(std::string_view raw) {
            raw.remove_suffix(css_escape_space(raw));
            std::string out(raw);
            size_t slashes = 0;
            for (size_t i = raw.size(); i > 0 && raw[i - 1] == '\\'; --i) {
                ++slashes;
            }
            if (slashes % 2 == 1) {
                out.append("FFFD");   // an escape the end of the text cut: U+FFFD, written so
            }
            return out;
        }

        // A name written back: a hex escape at its end given the white space that
        // ends it, an escape the end of the text cut (U+FFFD) written whole
        // (a template over the text written: a std::string piece or the
        // sheet's StringOut, DESIGN 1028)
        template<class Out>
        void css_write_name(Out& out, std::string_view name) {
            out.append(name);
            size_t slashes = 0;
            for (size_t i = name.size(); i > 0 && name[i - 1] == '\\'; --i) {
                ++slashes;
            }
            if (slashes % 2 == 1) {
                out.append("FFFD ");
                return;
            }
            size_t k = name.size();
            size_t digits = 0;
            while (k > 0 && digits < 6 && CssLexer::hex(uint8_t(name[k - 1]))) {
                --k;
                ++digits;
            }
            if (digits) {
                size_t back = 0;
                for (size_t i = k; i > 0 && name[i - 1] == '\\'; --i) {
                    ++back;
                }
                if (back % 2 == 1) {
                    out.push_back(' ');   // the escape's own white space
                }
            }
        }

        //----------------------------------------------------------------
        // The stylesheet (CSS Syntax 3, 5)
        //----------------------------------------------------------------
        // The rules the parse gathered, their vector's buffer taken over
        // (detail::VectorRelease, DESIGN 1069): they die with the buffer, so
        // a slice rules() gave reads them intact after the sheet is gone.
        // The faults are plain data (an offset, a static sentence), kept
        // in a vector
        struct CssSheetState {
            slice<const css_rule> rules;
            vector<css_parse_error> errors;
            size_t top = 0;
        };

        // What the reading fills as it goes: the rules grow and are written
        // in place (a block's text, the descendants), so a vector, moved into
        // the state's buffer once the sheet is read
        struct CssSheetParts {
            vector<css_rule> rules;
            vector<css_parse_error> errors;
            size_t top = 0;
        };

        namespace {
            using K = css_token_kind;

            // what a block holds
            enum class Holds : uint8_t {
                rules,          // a stylesheet's, @media's: rules
                style,          // a style rule's: declarations, at-rules, nested style rules
                declarations,   // @font-face's, a keyframe's: declarations, at-rules
                keyframes,      // @keyframes': keyframes (rules of declarations)
            };

            Holds holds_of(std::string_view name, Holds around) noexcept {
                static constexpr std::string_view groups[] = {"media", "supports", "layer", "container", "scope",
                                                              "document", "-moz-document", "starting-style"};
                static constexpr std::string_view declarations[] = {"font-face", "page", "property", "counter-style",
                                                                    "font-palette-values", "viewport", "-ms-viewport",
                                                                    "top-left", "top-center", "top-right",
                                                                    "bottom-left", "bottom-center", "bottom-right",
                                                                    "left-top", "left-middle", "left-bottom",
                                                                    "right-top", "right-middle", "right-bottom",
                                                                    "top-left-corner", "top-right-corner",
                                                                    "bottom-left-corner", "bottom-right-corner",
                                                                    "position-try", "view-transition"};
                std::string lower = css_lower(name);
                for (auto g : groups) {
                    if (lower == g) {
                        return around == Holds::style || around == Holds::declarations ? Holds::style : Holds::rules;
                    }
                }
                for (auto d : declarations) {
                    if (lower == d) {
                        return Holds::declarations;
                    }
                }
                if (lower == "keyframes" || lower == "-webkit-keyframes" || lower == "-moz-keyframes"
                    || lower == "-o-keyframes") {
                    return Holds::keyframes;
                }
                return Holds(255);   // raw
            }

            constexpr Holds Raw = Holds(255);

            struct SheetReader {
                std::string_view text;
                const std::vector<css_token>& tokens;
                const css_parse_options& options;
                CssSheetParts& out;
                size_t at = 0;   // the next token

                struct Open {
                    Holds holds;
                    size_t rule;     // the rule whose block this is (npos: the sheet)
                };
                std::vector<Open> open;

                bool significant(size_t k) const noexcept {
                    return tokens[k].kind != K::comment;
                }

                K kind(size_t k) const noexcept {
                    return tokens[k].kind;
                }

                void error(size_t token, const char* why) {
                    size_t offset = token < tokens.size() ? tokens[token].begin : text.size();
                    out.errors.push_back(css_parse_error{offset, why});
                }

                // the source text of tokens [from, to), white space at its ends taken off
                string text_of(size_t from, size_t to) const {
                    while (from < to && (kind(from) == K::whitespace)) {
                        ++from;
                    }
                    while (to > from && (kind(to - 1) == K::whitespace)) {
                        --to;
                    }
                    if (from >= to) {
                        return string();
                    }
                    size_t end = tokens[to - 1].end;
                    // a bad string and a backslash alone are what they are by the line end
                    // after them: kept with it, so the text read alone reads the same
                    if ((kind(to - 1) == K::bad_string
                         || (kind(to - 1) == K::delim && text[tokens[to - 1].begin] == '\\'))
                        && to < tokens.size() && kind(to) == K::whitespace) {
                        end += text.substr(end, 2) == "\r\n" ? 2 : 1;
                    }
                    std::string_view v = text.substr(tokens[from].begin, end - tokens[from].begin);
                    // a hex escape's own white space at the end of the last token (`\\1 `): off,
                    // as written back it is given one again (css_closed)
                    K last = kind(to - 1);
                    if (last == K::ident || last == K::hash || last == K::at_keyword || last == K::dimension) {
                        v.remove_suffix(css_escape_space(v));
                    }
                    return string(v);
                }

                // past a block, a function or a bracket that opens at k: the
                // index after its close (or the end). A close of another
                // kind than the one open is a token of it (5.4.8)
                mutable std::vector<K> closers;

                static K closer_of(K x) noexcept {
                    return x == K::open_curly ? K::close_curly : x == K::open_square ? K::close_square : K::close_paren;
                }

                size_t past_block(size_t k) const {
                    closers.clear();
                    for (; k < tokens.size(); ++k) {
                        K x = kind(k);
                        if (x == K::open_curly || x == K::open_paren || x == K::open_square || x == K::function) {
                            closers.push_back(closer_of(x));
                        } else if (!closers.empty() && x == closers.back()) {
                            closers.pop_back();
                            if (closers.empty()) {
                                return k + 1;
                            }
                        }
                    }
                    return k;
                }

                // From k, the first token at the top level of these that is one of
                // the stops: ;, {, } (each by a flag); tokens.size() at the end
                size_t find_stop(size_t k, bool semicolon, bool curly_open, bool curly_close) const noexcept {
                    while (k < tokens.size()) {
                        K x = kind(k);
                        if ((semicolon && x == K::semicolon) || (curly_open && x == K::open_curly)
                            || (curly_close && x == K::close_curly)) {
                            return k;
                        }
                        if (x == K::open_paren || x == K::open_square || x == K::function
                            || (x == K::open_curly && !curly_open)) {
                            size_t after = past_block(k);
                            k = after > k ? after : k + 1;
                            continue;
                        }
                        ++k;   // a token, a close that closes nothing here among them
                    }
                    return k;
                }

                size_t add_rule(css_rule r) {
                    r.parent = open.empty() ? css_rule::npos : open.back().rule;
                    out.rules.push_back(std::move(r));
                    if (out.rules.back().parent == css_rule::npos) {
                        ++out.top;
                    }
                    return out.rules.size() - 1;
                }

                // A block opened at the token `curly` for the rule just added
                void open_block(size_t rule, Holds holds, size_t curly) {
                    if (holds == Raw || open.size() >= options.max_depth) {
                        if (holds != Raw) {
                            error(curly, "a block nested deeper than max_depth: kept as its text");
                        }
                        size_t end = past_block(curly);
                        bool closed = end > curly + 1 && end <= tokens.size() && kind(end - 1) == K::close_curly;
                        size_t inner_end = closed ? end - 1 : end;
                        if (!closed) {
                            error(end, "a block not closed at the end of the sheet");
                        }
                        size_t from = tokens[curly].end;
                        size_t to = inner_end < tokens.size() ? tokens[inner_end].begin : text.size();
                        out.rules[rule].block = string(text.substr(from, to - from));
                        at = end;
                        return;
                    }
                    open.push_back({holds, rule});
                    at = curly + 1;
                }

                void at_rule() {
                    const size_t start = at;
                    std::string_view name = text.substr(tokens[at].begin + 1, tokens[at].end - tokens[at].begin - 1);
                    const Holds around = open.empty() ? Holds::rules : open.back().holds;
                    const bool nested = !open.empty();
                    size_t stop = find_stop(at + 1, true, true, nested);
                    css_rule r;
                    r.kind = css_rule_kind::at;
                    r.name = string(std::string_view(css_name_of(name)));
                    r.prelude = text_of(start + 1, stop);
                    size_t rule = add_rule(std::move(r));
                    if (stop >= tokens.size()) {
                        error(start, "an at-rule runs to the end of the sheet");
                        at = stop;
                        return;
                    }
                    if (kind(stop) == K::semicolon) {
                        at = stop + 1;
                        return;
                    }
                    if (kind(stop) == K::close_curly) {
                        at = stop;   // the block around ends it
                        return;
                    }
                    out.rules[rule].has_block = true;
                    open_block(rule, holds_of(name, around), stop);
                }

                // A rule whose prelude runs to { (a style rule, a keyframe):
                // nested in a block, a ; or a } before the { drops it
                void qualified_rule(Holds block_holds) {
                    const size_t start = at;
                    const bool nested = !open.empty() && open.back().holds != Holds::rules
                                        && open.back().holds != Holds::keyframes;
                    size_t stop = find_stop(at, nested, true, !open.empty());
                    if (stop >= tokens.size()) {
                        error(start, "a rule's prelude runs to the end of the sheet: dropped");
                        at = stop;
                        return;
                    }
                    if (kind(stop) != K::open_curly) {
                        error(start, "a rule without a block: dropped");
                        at = kind(stop) == K::semicolon ? stop + 1 : stop;
                        return;
                    }
                    css_rule r;
                    r.kind = css_rule_kind::style;
                    r.prelude = text_of(start, stop);
                    r.has_block = true;
                    size_t rule = add_rule(std::move(r));
                    open_block(rule, block_holds, stop);
                }

                // An item of a block of declarations from at, an identifier:
                // a declaration (the identifier, a colon, a value), or in a
                // style rule's block a nested style rule. A value with a {}
                // block among other values is a rule's prelude and block (CSS
                // Syntax ED, consume a declaration), decided at the { — a
                // custom property's value may hold blocks; any other value
                // that meets a { at its top level is taken for a rule there
                // (`a:hover { … }`), so no block is read twice
                void declaration_or_rule(bool rules_allowed) {
                    const size_t start = at;
                    size_t k = at + 1;
                    while (k < tokens.size() && (kind(k) == K::whitespace || kind(k) == K::comment)) {
                        ++k;
                    }
                    auto drop = [&](size_t from) {
                        size_t end = find_stop(from, true, false, true);
                        error(start, "an item of a block of declarations that is not a declaration: dropped");
                        at = end < tokens.size() && kind(end) == K::semicolon ? end + 1 : end;
                    };
                    if (k >= tokens.size() || kind(k) != K::colon) {
                        if (rules_allowed) {
                            qualified_rule(Holds::style);
                        } else {
                            drop(k);
                        }
                        return;
                    }
                    const bool custom = tokens[start].end - tokens[start].begin >= 2
                                        && text.substr(tokens[start].begin, 2) == "--";
                    size_t end = k + 1;
                    while (end < tokens.size()) {
                        K x = kind(end);
                        if (x == K::semicolon || x == K::close_curly) {
                            break;
                        }
                        if (x == K::open_curly && !custom && rules_allowed) {
                            qualified_rule(Holds::style);
                            return;
                        }
                        if (x == K::open_curly || x == K::open_paren || x == K::open_square || x == K::function) {
                            size_t after = past_block(end);
                            end = after > end ? after : end + 1;
                            continue;
                        }
                        ++end;
                    }
                    css_declaration d;
                    d.name = string(std::string_view(
                        css_name_of(text.substr(tokens[start].begin, tokens[start].end - tokens[start].begin))));
                    size_t value_end = end;
                    // !important at the end: ! and the identifier, white space and comments between
                    auto back = [&](size_t j) {
                        while (j > k + 1 && (kind(j - 1) == K::whitespace || kind(j - 1) == K::comment)) {
                            --j;
                        }
                        return j;
                    };
                    size_t last = back(value_end);
                    if (last > k + 1 && kind(last - 1) == K::ident
                        && css_ascii_ci(text.substr(tokens[last - 1].begin, tokens[last - 1].end - tokens[last - 1].begin),
                                        "important")) {
                        size_t bang = back(last - 1);
                        if (bang > k + 1 && kind(bang - 1) == K::delim && text[tokens[bang - 1].begin] == '!') {
                            d.important = true;
                            value_end = bang - 1;
                        }
                    }
                    d.value = text_of(k + 1, value_end);
                    if (!open.empty()) {
                        out.rules[open.back().rule].declarations.push_back(std::move(d));
                    }
                    at = end < tokens.size() && kind(end) == K::semicolon ? end + 1 : end;
                }

                void run() {
                    while (at < tokens.size()) {
                        K x = kind(at);
                        Holds holds = open.empty() ? Holds::rules : open.back().holds;
                        if (x == K::whitespace || x == K::comment) {
                            ++at;
                            continue;
                        }
                        if (x == K::close_curly) {
                            if (!open.empty()) {
                                // the descendants of the rule whose block ends
                                size_t rule = open.back().rule;
                                out.rules[rule].descendants = out.rules.size() - rule - 1;
                                open.pop_back();
                            } else {
                                // at the top level a } is a token like another,
                                // the start of a rule's prelude (5.4.1)
                                qualified_rule(Holds::style);
                                continue;
                            }
                            ++at;
                            continue;
                        }
                        if (holds == Holds::rules || holds == Holds::keyframes) {
                            if ((x == K::cdo || x == K::cdc) && open.empty()) {
                                ++at;
                                continue;
                            }
                            if (x == K::at_keyword) {
                                at_rule();
                                continue;
                            }
                            qualified_rule(holds == Holds::keyframes ? Holds::declarations : Holds::style);
                            continue;
                        }
                        // a block of declarations
                        if (x == K::semicolon) {
                            ++at;
                            continue;
                        }
                        if (x == K::at_keyword) {
                            at_rule();
                            continue;
                        }
                        if (x == K::ident) {
                            declaration_or_rule(holds == Holds::style);
                            continue;
                        }
                        if (holds == Holds::style) {
                            qualified_rule(Holds::style);
                            continue;
                        }
                        const size_t end = find_stop(at, true, false, true);
                        error(at, "an item of a block of declarations that is not a declaration: dropped");
                        at = end < tokens.size() && kind(end) == K::semicolon ? end + 1 : end;
                    }
                    while (!open.empty()) {
                        size_t rule = open.back().rule;
                        out.rules[rule].descendants = out.rules.size() - rule - 1;
                        error(tokens.size(), "a block not closed at the end of the sheet");
                        open.pop_back();
                    }
                }
            };
        }

        tracked_ptr<CssSheetState> css_parse_sheet(std::string_view text, const css_parse_options& o) {
            tracked_ptr<CssSheetState> st = make_tracked<CssSheetState>();
            std::vector<css_token> tokens;
            bool cut = false;
            if (text.size() >= (size_t(1) << 32)) {
                st->errors.push_back(css_parse_error{0, "a sheet of 4 GiB or more is not read"});
                return st;
            }
            css_lex(text, o.max_tokens, tokens, cut);
            CssSheetParts parts;
            SheetReader r{text, tokens, o, parts, 0, {}, {}};
            r.run();
            if (cut) {
                parts.errors.push_back(css_parse_error{size_t(tokens.empty() ? 0 : tokens.back().end),
                                                       "more than max_tokens tokens: the rest of the sheet is not read"});
            }
            st->rules = sgcl::detail::VectorRelease::release(parts.rules);
            st->errors = std::move(parts.errors);
            st->top = parts.top;
            return st;
        }

        // A text written where a token of it could run on past it (an
        // unclosed string, url( or comment, a string a line ended, an
        // escape at the end): closed, so that what follows it is read as
        // it was read where it stood
        template<class Out>
        void css_closed(Out& out, std::string_view text) {
            if (text.empty()) {
                return;
            }
            std::vector<css_token> tokens;
            bool cut = false;
            css_lex(text, size_t(-1), tokens, cut);
            if (tokens.empty()) {
                return;
            }
            // the brackets left open, closed after the last token's own closing
            // (a ( the end closed would hold what is written after it)
            std::string closers;
            for (const css_token& t : tokens) {
                switch (t.kind) {
                    case K::function:
                    case K::open_paren: closers.push_back(')'); break;
                    case K::open_square: closers.push_back(']'); break;
                    case K::open_curly: closers.push_back('}'); break;
                    case K::close_paren:
                    case K::close_square:
                    case K::close_curly: {
                        char c = t.kind == K::close_paren ? ')' : t.kind == K::close_square ? ']' : '}';
                        if (!closers.empty() && closers.back() == c) {
                            closers.pop_back();
                        }
                        break;
                    }
                    default: break;
                }
            }
            struct Closers {
                Out& out;
                const std::string& c;
                ~Closers() {
                    for (auto it = c.rbegin(); it != c.rend(); ++it) {
                        out.push_back(*it);
                    }
                }
            } close_them{out, closers};
            const css_token& t = tokens.back();
            std::string_view s = text.substr(t.begin, t.end - t.begin);
            switch (t.kind) {
                case K::string: {
                    char quote = s[0];
                    // closed: its quote at the end, not escaped
                    size_t slashes = 0;
                    for (size_t i = s.size() - 1; i > 0 && s[i - 1] == '\\'; --i) {
                        ++slashes;
                    }
                    bool closed = s.size() >= 2 && s.back() == quote && slashes % 2 == 0;
                    if (closed) {
                        out.append(text);
                        break;
                    }
                    // the end of the text closed it: a backslash there escapes nothing
                    // and is dropped (4.3.5), and the quote written
                    size_t trailing = 0;
                    for (size_t i = s.size(); i > 1 && s[i - 1] == '\\'; --i) {
                        ++trailing;
                    }
                    out.append(text.substr(0, text.size() - (trailing % 2)));
                    out.push_back(quote);
                    break;
                }
                case K::bad_string:
                    out.append(text);
                    out.push_back('\n');
                    break;
                case K::url:
                case K::bad_url:
                    out.append(text);
                    if (s.back() != ')' || (s.size() >= 2 && s[s.size() - 2] == '\\')) {
                        if (s.back() == '\\') {
                            out.append("FFFD ");
                        }
                        out.push_back(')');
                    }
                    break;
                case K::comment:
                    out.append(text);
                    if (s.size() < 4 || s.substr(s.size() - 2) != "*/") {
                        out.append("*/");
                    }
                    break;
                case K::delim:
                    out.append(text);
                    if (s == "\\") {
                        out.push_back('\n');   // a line end made it a backslash alone: one keeps it so
                    }
                    break;
                default:
                    out.append(text);
                    if (t.kind == K::ident || t.kind == K::hash || t.kind == K::at_keyword
                        || t.kind == K::dimension) {
                        // an escape at the end: one the text cut is U+FFFD, a hex one
                        // is given the white space that ends it
                        std::string tail;
                        css_write_name(tail, s);
                        out.append(std::string_view(tail).substr(s.size()));
                    }
                    break;
            }
        }
    }

    //--------------------------------------------------------------------
    // css_tokens, css_stylesheet
    //--------------------------------------------------------------------
    string css_token_error::message() const noexcept {
        return _reason == reason::too_large ? string("css_tokens: a text of 4 GiB or more") : string("css_tokens: more than max_tokens tokens");
    }

    expected<vector<css_token>, css_token_error> css_tokens(string_view text, size_t max_tokens) {
        if (text.size() >= (size_t(1) << 32)) {
            return unexpected(css_token_error(css_token_error::reason::too_large, 0));
        }
        std::vector<css_token> tokens;
        bool cut = false;
        detail::css_lex(text, max_tokens, tokens, cut);
        if (cut) {
            return unexpected(css_token_error(css_token_error::reason::too_many_tokens, tokens.empty() ? 0 : tokens.back().end));
        }
        vector<css_token> out;
        out.reserve(tokens.size());
        for (const auto& t : tokens) {
            out.push_back(t);
        }
        return out;
    }

    css_stylesheet::css_stylesheet() noexcept
    : _s(make_tracked<detail::CssSheetState>()) {
    }

    css_stylesheet css_stylesheet::parse(string_view text, const css_parse_options& options) {
        css_stylesheet s;
        s._s = detail::css_parse_sheet(text, options);
        return s;
    }

    size_t css_stylesheet::size() const noexcept {
        return _s->top;
    }

    slice<const css_rule> css_stylesheet::rules() const noexcept {
        return _s->rules;   // the buffer's: the rules live as long as the slice
    }

    slice<const css_parse_error> css_stylesheet::errors() const noexcept {
        return _s->errors.as_slice();
    }

    string css_stylesheet::to_string() const {
        // A rule a line, nested rules indented in their parent's block. The
        // rules are in document order, a rule's nested ones right after it:
        // a stack of the blocks open, closed as a rule past them is reached.
        // The text straight into its string (DESIGN 1028)
        detail::StringOut out;
        struct Open {
            size_t end;      // the index past its descendants
            size_t depth;
        };
        std::vector<Open> open;
        const auto& rules = _s->rules;
        // Two spaces a level, at most 16 levels' worth: past them the depth
        // would make each line cost its depth (1 000 nested blocks of 2
        // bytes each were 2 MB of spaces)
        static constexpr size_t MostIndent = 32;
        auto indent_of = [](size_t depth) { return std::min(2 * depth, MostIndent); };
        auto close_to = [&](size_t k) {
            while (!open.empty() && open.back().end <= k) {
                out.append(indent_of(open.size() - 1), ' ');
                out.append("}\n");
                open.pop_back();
            }
        };
        for (size_t k = 0; k < rules.size(); ++k) {
            close_to(k);
            const css_rule& r = rules[k];
            const std::string indent(indent_of(open.size()), ' ');
            out += indent;
            if (r.kind == css_rule_kind::at) {
                out.push_back('@');
                detail::css_write_name(out, r.name.as_string_view());
                if (!r.prelude.empty()) {
                    out.push_back(' ');
                    detail::css_closed(out, r.prelude.as_string_view());
                }
            } else {
                detail::css_closed(out, r.prelude.as_string_view());
            }
            if (!r.has_block) {
                out.append(";\n");
                continue;
            }
            if (!r.block.empty()) {
                out.append(" {");
                detail::css_closed(out, r.block.as_string_view());
                out.append("}\n");
                continue;
            }
            out.append(" {\n");
            for (const auto& d : r.declarations) {
                out += indent;
                out.append("  ");
                detail::css_write_name(out, d.name.as_string_view());
                out.append(": ");
                detail::css_closed(out, d.value.as_string_view());
                if (d.important) {
                    out.append(" !important");
                }
                out.append(";\n");
            }
            open.push_back({k + 1 + r.descendants, open.size()});
            close_to(k + 1);
        }
        close_to(rules.size());
        return out.finish();
    }
}

//------------------------------------------------------------------------------
// minify_css
//------------------------------------------------------------------------------
namespace sgcl::inline v1::txt {
    namespace detail {
        // CSS Color 4's named colours (6.1), as 0xRRGGBB
        struct CssNamedColor {
            const char* name;
            uint32_t rgb;
        };

        inline constexpr CssNamedColor CssNamedColors[] = {
            {"aliceblue", 0xf0f8ff}, {"antiquewhite", 0xfaebd7}, {"aqua", 0x00ffff}, {"aquamarine", 0x7fffd4},
            {"azure", 0xf0ffff}, {"beige", 0xf5f5dc}, {"bisque", 0xffe4c4}, {"black", 0x000000},
            {"blanchedalmond", 0xffebcd}, {"blue", 0x0000ff}, {"blueviolet", 0x8a2be2}, {"brown", 0xa52a2a},
            {"burlywood", 0xdeb887}, {"cadetblue", 0x5f9ea0}, {"chartreuse", 0x7fff00}, {"chocolate", 0xd2691e},
            {"coral", 0xff7f50}, {"cornflowerblue", 0x6495ed}, {"cornsilk", 0xfff8dc}, {"crimson", 0xdc143c},
            {"cyan", 0x00ffff}, {"darkblue", 0x00008b}, {"darkcyan", 0x008b8b}, {"darkgoldenrod", 0xb8860b},
            {"darkgray", 0xa9a9a9}, {"darkgreen", 0x006400}, {"darkgrey", 0xa9a9a9}, {"darkkhaki", 0xbdb76b},
            {"darkmagenta", 0x8b008b}, {"darkolivegreen", 0x556b2f}, {"darkorange", 0xff8c00},
            {"darkorchid", 0x9932cc}, {"darkred", 0x8b0000}, {"darksalmon", 0xe9967a}, {"darkseagreen", 0x8fbc8f},
            {"darkslateblue", 0x483d8b}, {"darkslategray", 0x2f4f4f}, {"darkslategrey", 0x2f4f4f},
            {"darkturquoise", 0x00ced1}, {"darkviolet", 0x9400d3}, {"deeppink", 0xff1493},
            {"deepskyblue", 0x00bfff}, {"dimgray", 0x696969}, {"dimgrey", 0x696969}, {"dodgerblue", 0x1e90ff},
            {"firebrick", 0xb22222}, {"floralwhite", 0xfffaf0}, {"forestgreen", 0x228b22}, {"fuchsia", 0xff00ff},
            {"gainsboro", 0xdcdcdc}, {"ghostwhite", 0xf8f8ff}, {"gold", 0xffd700}, {"goldenrod", 0xdaa520},
            {"gray", 0x808080}, {"green", 0x008000}, {"greenyellow", 0xadff2f}, {"grey", 0x808080},
            {"honeydew", 0xf0fff0}, {"hotpink", 0xff69b4}, {"indianred", 0xcd5c5c}, {"indigo", 0x4b0082},
            {"ivory", 0xfffff0}, {"khaki", 0xf0e68c}, {"lavender", 0xe6e6fa}, {"lavenderblush", 0xfff0f5},
            {"lawngreen", 0x7cfc00}, {"lemonchiffon", 0xfffacd}, {"lightblue", 0xadd8e6}, {"lightcoral", 0xf08080},
            {"lightcyan", 0xe0ffff}, {"lightgoldenrodyellow", 0xfafad2}, {"lightgray", 0xd3d3d3},
            {"lightgreen", 0x90ee90}, {"lightgrey", 0xd3d3d3}, {"lightpink", 0xffb6c1}, {"lightsalmon", 0xffa07a},
            {"lightseagreen", 0x20b2aa}, {"lightskyblue", 0x87cefa}, {"lightslategray", 0x778899},
            {"lightslategrey", 0x778899}, {"lightsteelblue", 0xb0c4de}, {"lightyellow", 0xffffe0},
            {"lime", 0x00ff00}, {"limegreen", 0x32cd32}, {"linen", 0xfaf0e6}, {"magenta", 0xff00ff},
            {"maroon", 0x800000}, {"mediumaquamarine", 0x66cdaa}, {"mediumblue", 0x0000cd},
            {"mediumorchid", 0xba55d3}, {"mediumpurple", 0x9370db}, {"mediumseagreen", 0x3cb371},
            {"mediumslateblue", 0x7b68ee}, {"mediumspringgreen", 0x00fa9a}, {"mediumturquoise", 0x48d1cc},
            {"mediumvioletred", 0xc71585}, {"midnightblue", 0x191970}, {"mintcream", 0xf5fffa},
            {"mistyrose", 0xffe4e1}, {"moccasin", 0xffe4b5}, {"navajowhite", 0xffdead}, {"navy", 0x000080},
            {"oldlace", 0xfdf5e6}, {"olive", 0x808000}, {"olivedrab", 0x6b8e23}, {"orange", 0xffa500},
            {"orangered", 0xff4500}, {"orchid", 0xda70d6}, {"palegoldenrod", 0xeee8aa}, {"palegreen", 0x98fb98},
            {"paleturquoise", 0xafeeee}, {"palevioletred", 0xdb7093}, {"papayawhip", 0xffefd5},
            {"peachpuff", 0xffdab9}, {"peru", 0xcd853f}, {"pink", 0xffc0cb}, {"plum", 0xdda0dd},
            {"powderblue", 0xb0e0e6}, {"purple", 0x800080}, {"rebeccapurple", 0x663399}, {"red", 0xff0000},
            {"rosybrown", 0xbc8f8f}, {"royalblue", 0x4169e1}, {"saddlebrown", 0x8b4513}, {"salmon", 0xfa8072},
            {"sandybrown", 0xf4a460}, {"seagreen", 0x2e8b57}, {"seashell", 0xfff5ee}, {"sienna", 0xa0522d},
            {"silver", 0xc0c0c0}, {"skyblue", 0x87ceeb}, {"slateblue", 0x6a5acd}, {"slategray", 0x708090},
            {"slategrey", 0x708090}, {"snow", 0xfffafa}, {"springgreen", 0x00ff7f}, {"steelblue", 0x4682b4},
            {"tan", 0xd2b48c}, {"teal", 0x008080}, {"thistle", 0xd8bfd8}, {"tomato", 0xff6347},
            {"turquoise", 0x40e0d0}, {"violet", 0xee82ee}, {"wheat", 0xf5deb3}, {"white", 0xffffff},
            {"whitesmoke", 0xf5f5f5}, {"yellow", 0xffff00}, {"yellowgreen", 0x9acd32},
        };

        // the shortest name of a colour, empty when it has none
        std::string_view css_color_name(uint32_t rgb) noexcept {
            std::string_view best;
            for (const auto& c : CssNamedColors) {
                if (c.rgb == rgb && (best.empty() || std::string_view(c.name).size() < best.size())) {
                    best = c.name;
                }
            }
            return best;
        }

        bool css_color_of(std::string_view name, uint32_t& rgb) noexcept {
            for (const auto& c : CssNamedColors) {
                if (css_ascii_ci(name, c.name)) {
                    rgb = c.rgb;
                    return true;
                }
            }
            return false;
        }

        namespace {
            using K = css_token_kind;

            constexpr std::string_view LengthUnits[] = {
                "em", "rem", "ex", "rex", "cap", "rcap", "ch", "rch", "ic", "ric", "lh", "rlh", "vw", "svw", "lvw",
                "dvw", "vh", "svh", "lvh", "dvh", "vi", "svi", "lvi", "dvi", "vb", "svb", "lvb", "dvb", "vmin",
                "svmin", "lvmin", "dvmin", "vmax", "svmax", "lvmax", "dvmax", "cqw", "cqh", "cqi", "cqb", "cqmin",
                "cqmax", "cm", "mm", "q", "in", "pt", "pc", "px",
            };

            // properties whose 0% is 0 whatever the box: margins and padding
            // (a percentage of the containing block's inline size); a width's,
            // a height's or an inset's 0% is not 0 against an indefinite or
            // cyclic size (it behaves as auto), so it stays
            bool percent_is_length(std::string_view p) noexcept {
                static constexpr std::string_view names[] = {
                    "margin", "margin-top", "margin-right", "margin-bottom", "margin-left", "margin-block",
                    "margin-block-start", "margin-block-end", "margin-inline", "margin-inline-start",
                    "margin-inline-end", "padding", "padding-top", "padding-right", "padding-bottom", "padding-left",
                    "padding-block", "padding-block-start", "padding-block-end", "padding-inline",
                    "padding-inline-start", "padding-inline-end",
                };
                for (auto n : names) {
                    if (css_ascii_ci(p, n)) {
                        return true;
                    }
                }
                return false;
            }

            // properties whose value is lengths, where a zero length is
            // written 0 (CSS Values 4: a unitless 0 is a <length> where the
            // grammar has no <number> in that place): 0px of z-index or
            // opacity is invalid and 0 valid, flex's 0px a basis and its 0 a
            // grow factor, so only these
            bool zero_is_length(std::string_view p) noexcept {
                static constexpr std::string_view names[] = {
                    "margin", "margin-top", "margin-right", "margin-bottom", "margin-left", "margin-block",
                    "margin-block-start", "margin-block-end", "margin-inline", "margin-inline-start",
                    "margin-inline-end", "padding", "padding-top", "padding-right", "padding-bottom", "padding-left",
                    "padding-block", "padding-block-start", "padding-block-end", "padding-inline",
                    "padding-inline-start", "padding-inline-end", "top", "right", "bottom", "left", "inset",
                    "inset-block", "inset-block-start", "inset-block-end", "inset-inline", "inset-inline-start",
                    "inset-inline-end", "width", "height", "min-width", "min-height", "max-width", "max-height",
                    "block-size", "inline-size", "min-block-size", "min-inline-size", "max-block-size",
                    "max-inline-size", "border-width", "border-top-width", "border-right-width",
                    "border-bottom-width", "border-left-width", "border-radius", "border-top-left-radius",
                    "border-top-right-radius", "border-bottom-right-radius", "border-bottom-left-radius",
                    "border-spacing", "outline-width", "outline-offset", "letter-spacing", "word-spacing",
                    "text-indent", "font-size", "gap", "row-gap", "column-gap", "grid-gap", "grid-row-gap",
                    "grid-column-gap", "background-position", "background-size", "box-shadow", "text-shadow",
                    "column-width", "column-rule-width", "scroll-margin", "scroll-padding",
                };
                for (auto n : names) {
                    if (css_ascii_ci(p, n)) {
                        return true;
                    }
                }
                return false;
            }

            // properties holding a colour alone, where a colour's name may become #rgb
            bool color_only(std::string_view p) noexcept {
                static constexpr std::string_view names[] = {
                    "color", "background-color", "border-color", "border-top-color", "border-right-color",
                    "border-bottom-color", "border-left-color", "outline-color", "text-decoration-color",
                    "column-rule-color", "caret-color", "accent-color", "fill", "stroke", "stop-color",
                    "flood-color", "lighting-color", "text-emphasis-color",
                };
                for (auto n : names) {
                    if (css_ascii_ci(p, n)) {
                        return true;
                    }
                }
                return false;
            }

            std::string hex_of(uint32_t rgb) {
                char h[8];
                static constexpr char digits[] = "0123456789abcdef";
                for (int k = 0; k < 6; ++k) {
                    h[k] = digits[(rgb >> (20 - 4 * k)) & 15];
                }
                if (h[0] == h[1] && h[2] == h[3] && h[4] == h[5]) {
                    return std::string("#") + h[0] + h[2] + h[4];
                }
                return std::string("#") + std::string(h, 6);
            }

            bool all_hex(std::string_view s) noexcept {
                for (char c : s) {
                    if (!CssLexer::hex(uint8_t(c))) {
                        return false;
                    }
                }
                return true;
            }

            // A hash of a value as its shortest colour: #aabbcc → #abc,
            // #aabbccdd → #abcd, and a name where it is shorter
            std::string shortest_hash(std::string_view text) {
                std::string_view digits = text.substr(1);
                if (!all_hex(digits) || (digits.size() != 3 && digits.size() != 4 && digits.size() != 6
                                         && digits.size() != 8)) {
                    return std::string(text);
                }
                std::string d = css_lower(digits);
                if ((d.size() == 6 || d.size() == 8) && d[0] == d[1] && d[2] == d[3] && d[4] == d[5]
                    && (d.size() == 6 || d[6] == d[7])) {
                    std::string s;
                    for (size_t k = 0; k < d.size(); k += 2) {
                        s.push_back(d[k]);
                    }
                    d = s;
                }
                std::string out = "#" + d;
                if (d.size() == 3 || d.size() == 6) {
                    uint32_t rgb = 0;
                    if (d.size() == 3) {
                        for (char c : d) {
                            uint32_t v = uint32_t(c <= '9' ? c - '0' : c - 'a' + 10);
                            rgb = rgb << 8 | (v * 17);
                        }
                    } else {
                        rgb = uint32_t(std::strtoul(d.c_str(), nullptr, 16));
                    }
                    std::string_view name = css_color_name(rgb);
                    if (!name.empty() && name.size() < out.size()) {
                        return std::string(name);
                    }
                }
                return out;
            }

            // A number's text without its leading zero (0.5 → .5, -0.25 → -.25)
            std::string without_leading_zero(std::string_view s) {
                size_t sign = (!s.empty() && (s[0] == '+' || s[0] == '-')) ? 1 : 0;
                if (s.size() > sign + 2 && s[sign] == '0' && s[sign + 1] == '.') {
                    return std::string(s.substr(0, sign)) + std::string(s.substr(sign + 1));
                }
                return std::string(s);
            }

            // where a token is written
            enum class Where : uint8_t { selector, at_prelude, value, raw };

            // the tokens of a text joined with the white space they need and
            // no more, comments dropped (a comment kept where its neighbours
            // would run together without it), the value's rewrites made
            struct Joiner {
                Where where;
                std::string_view property;   // a value's; empty in @property's descriptors: no rewrites
                bool keep_license;
                std::string out;
                std::string prev;          // the last token written, as written
                K prev_kind = K::whitespace;
                bool have_prev = false;
                bool prev_rewritten = false;   // the last token written is not the source's (put)
                size_t dropped_gap = std::string_view::npos;   // where the source's last white space was left out

                // whether a and b written one after the other are read as a then b
                static bool apart(std::string_view a, K ka, std::string_view b, K kb) {
                    std::string both;
                    both.reserve(a.size() + b.size());
                    both.append(a);
                    both.append(b);
                    CssLexer lexer(both);
                    css_token t1, t2, t3;
                    if (!lexer.next(t1) || !lexer.next(t2) || lexer.next(t3)) {
                        return false;
                    }
                    return t1.kind == ka && t2.kind == kb && t1.end == a.size();
                }

                static bool punct(K k, std::string_view text) noexcept {
                    return k == K::comma || k == K::colon || k == K::semicolon || k == K::open_curly
                        || k == K::close_curly || (k == K::delim && (text == ">" || text == "~" || text == "+"));
                }

                // white space between prev and next, as the place allows
                bool space_needed(std::string_view next, K kn, int depth) const {
                    if (!have_prev) {
                        return false;
                    }
                    if (where == Where::raw) {
                        return true;
                    }
                    if (where == Where::value) {
                        // + and - of calc() and the like need their spaces;
                        // components keep one between them (url(x) white),
                        // but around a comma, a slash, a bracket and before !
                        auto sign = [](K k, std::string_view t) { return k == K::delim && (t == "+" || t == "-"); };
                        if (sign(prev_kind, prev) || sign(kn, next)) {
                            return true;
                        }
                        bool around = prev_kind == K::comma || (prev_kind == K::delim && prev == "/")
                                      || prev_kind == K::open_paren || prev_kind == K::function
                                      || prev_kind == K::open_square || kn == K::comma
                                      || (kn == K::delim && (next == "/" || next == "!")) || kn == K::close_paren
                                      || kn == K::close_square;
                        return !around || !apart(prev, prev_kind, next, kn);
                    }
                    if (where == Where::selector) {
                        // a space between compounds is a combinator; around
                        // >, ~, +, a comma, inside brackets it is none
                        bool around = (punct(prev_kind, prev) && prev_kind != K::colon)
                                      || (punct(kn, next) && kn != K::colon);
                        bool inner = prev_kind == K::open_paren || prev_kind == K::function
                                     || prev_kind == K::open_square || kn == K::close_paren || kn == K::close_square;
                        if ((around && (depth == 0 || kn == K::comma || prev_kind == K::comma)) || inner) {
                            return !apart(prev, prev_kind, next, kn);
                        }
                        return true;
                    }
                    // an at-rule's prelude: around a comma and a colon, inside brackets
                    bool around = prev_kind == K::comma || kn == K::comma || prev_kind == K::colon
                                  || kn == K::colon || prev_kind == K::open_paren || prev_kind == K::function
                                  || kn == K::close_paren;
                    return !around || !apart(prev, prev_kind, next, kn);
                }

                // rewritten: text is not the source's token (0px as 0, #f00 as
                // red), so that it and its neighbours may now run together
                // where the source's did not (0px.5px as 0.5px, #f00(x) as
                // the function red(x)): asked of apart() as a dropped comment
                // is, and kept apart by a comment where the source had no space
                // Whether two tokens are read apart whatever they hold: a colon,
                // a semicolon, a comma or a bracket is a token of its own
                // next to anything (but ( after a word, which makes a function)
                static bool alone(K a, K b) noexcept {
                    auto single = [](K k) {
                        return k == K::colon || k == K::semicolon || k == K::comma || k == K::close_paren
                            || k == K::close_square || k == K::close_curly;
                    };
                    return single(a) || single(b) || a == K::open_paren || a == K::open_square
                        || a == K::open_curly || a == K::function;
                }

                // Where text written right after out would begin <!--, -->
                // or </style (in any case) across the two, npos where it would
                // not (DESIGN 660). A sheet in an HTML <style> ends at </style,
                // and <!-- and --> are the markers of HTML's comments and
                // script escapes; <!-- is also the one token of CSS Syntax 3
                // (CDO) made of more than two tokens' text (<, ! and --), which
                // the check of a pair by apart() does not see. A sequence inside
                // one token (a string, a url) is the source's and stays. The
                // sequence starts in the last 6 bytes of out (</style is 7) and
                // ends in text: at most 6 starts, one byte compared at each but
                // at a < or a -
                static size_t html_marker_across(std::string_view out, std::string_view text) noexcept {
                    const size_t from = out.size() > 6 ? out.size() - 6 : 0;
                    for (size_t s = from; s < out.size(); ++s) {
                        const char c = out[s];
                        if (c != '<' && c != '-') {
                            continue;
                        }
                        auto at = [&](size_t i) noexcept -> char {
                            const size_t p = s + i;
                            return p < out.size() ? out[p] : p - out.size() < text.size() ? text[p - out.size()] : '\0';
                        };
                        auto lower = [](char x) noexcept { return char(uint8_t(x - 'A') < 26 ? x + 32 : x); };
                        if (c == '-') {
                            if (s + 2 >= out.size() && at(1) == '-' && at(2) == '>') {
                                return s;
                            }
                        } else if (at(1) == '!') {
                            if (s + 3 >= out.size() && at(2) == '-' && at(3) == '-') {
                                return s;
                            }
                        } else if (at(1) == '/' && lower(at(2)) == 's' && lower(at(3)) == 't' && lower(at(4)) == 'y'
                                   && lower(at(5)) == 'l' && lower(at(6)) == 'e') {
                            return s;   // it starts within 6 bytes of the end: it reaches into text
                        }
                    }
                    return std::string_view::npos;
                }

                // Whether a written token ends in a hex escape without the white
                // space that ends it (`\\e`, `x\\E`: the source ended it with a
                // comment or a bracket): a space after it would be the escape's own
                // and the next token would run on into the name (`\\e x` is one
                // ident), so a space there is written twice (DESIGN 660)
                static bool open_hex_escape(std::string_view t, K kind) noexcept {
                    if (kind != K::ident && kind != K::hash && kind != K::at_keyword && kind != K::dimension) {
                        return false;
                    }
                    size_t k = t.size();
                    size_t digits = 0;
                    while (k > 0 && digits < 6 && CssLexer::hex(uint8_t(t[k - 1]))) {
                        --k;
                        ++digits;
                    }
                    size_t slashes = 0;
                    for (size_t i = k; digits && i > 0 && t[i - 1] == '\\'; --i) {
                        ++slashes;
                    }
                    return slashes % 2 == 1;
                }

                void put(std::string_view text, K kind, bool gap, bool dropped_comment, int depth, bool rewritten) {
                    const bool changed = (rewritten || prev_rewritten) && !alone(prev_kind, kind);
                    const size_t before = out.size();
                    // a space, or two after an open hex escape (one ends it)
                    const std::string_view space = have_prev && open_hex_escape(prev, prev_kind) ? "  " : " ";
                    if (have_prev && (prev_kind == K::bad_string || (prev_kind == K::delim && prev == "\\"))) {
                        // a line feed ended it: one ends it again (a space would make it go on)
                        out.push_back('\n');
                    } else if (gap && space_needed(text, kind, depth)) {
                        out.append(space);
                    } else if ((gap || dropped_comment || changed) && have_prev && !apart(prev, prev_kind, text, kind)) {
                        // the comment or the source's own token parted them and nothing else may
                        out.append(gap ? space : "/**/");
                    } else if (have_prev) {
                        const size_t marker = html_marker_across(out, text);
                        if (marker != std::string_view::npos) {
                            // parted by the source's white space: here, or where the
                            // sequence crosses a space left out (< !-- as <!--, its
                            // space before the !); else by a comment, which is no
                            // token: the tokens stay the source's. The place put back
                            // lies after a delim inside the sequence (! / -), never
                            // after a hex escape
                            if (!gap && dropped_gap != std::string_view::npos && dropped_gap > marker) {
                                out.insert(dropped_gap, 1, ' ');
                            } else {
                                out.append(gap ? space : "/**/");
                            }
                        }
                    }
                    // the source's white space before text, left out: a place for a
                    // space should text and what follows begin a marker across it
                    dropped_gap = gap && out.size() == before ? before : std::string_view::npos;
                    out.append(text);
                    prev.assign(text);
                    prev_kind = kind;
                    prev_rewritten = rewritten;
                    have_prev = true;
                }

                std::string run(std::string_view text) {
                    std::vector<css_token> tokens;
                    bool cut = false;
                    css_lex(text, size_t(-1), tokens, cut);
                    bool gap = false;
                    bool dropped = false;
                    int depth = 0;              // brackets and functions open
                    const bool rewrite = where == Where::value && !property.empty();
                    for (const css_token& t : tokens) {
                        std::string_view s = text.substr(t.begin, t.end - t.begin);
                        if (t.kind == K::whitespace) {
                            gap = true;
                            continue;
                        }
                        if (t.kind == K::comment) {
                            dropped = true;   // a licence comment between rules is kept by minify_css itself
                            continue;
                        }
                        std::string made;
                        std::string_view written = s;
                        if (t.kind == K::ident || t.kind == K::hash || t.kind == K::at_keyword
                            || t.kind == K::dimension || t.kind == K::function) {
                            // a hex escape at its end with its white space as one space (any
                            // white space ends it alike): one form, whatever the text had
                            std::string_view bare = s.substr(0, s.size() - css_escape_space(s));
                            if (bare.size() != s.size()) {
                                made.assign(bare);
                                made.push_back(' ');
                                written = made;
                            }
                        }
                        if (rewrite && depth == 0 && written.data() == s.data()) {
                            if (t.kind == K::dimension && t.number == 0) {
                                size_t unit = 0;
                                while (unit < s.size() && (CssLexer::digit(uint8_t(s[unit])) || s[unit] == '.'
                                                           || s[unit] == '+' || s[unit] == '-'
                                                           || ((s[unit] == 'e' || s[unit] == 'E') && unit > 0
                                                               && unit + 1 < s.size()
                                                               && (CssLexer::digit(uint8_t(s[unit + 1]))
                                                                   || s[unit + 1] == '+' || s[unit + 1] == '-')))) {
                                    ++unit;
                                }
                                bool length = false;
                                for (auto u : LengthUnits) {
                                    length = length || css_ascii_ci(s.substr(unit), u);
                                }
                                if (length && zero_is_length(property)) {
                                    made = "0";
                                    written = made;
                                }
                            } else if (t.kind == K::percentage && t.number == 0 && percent_is_length(property)) {
                                made = "0";
                                written = made;
                            } else if (t.kind == K::hash) {
                                made = shortest_hash(s);
                                written = made;
                            } else if (t.kind == K::ident && color_only(property)) {
                                uint32_t rgb = 0;
                                if (css_color_of(s, rgb)) {
                                    std::string hex = hex_of(rgb);
                                    std::string_view name = css_color_name(rgb);
                                    made = !name.empty() && name.size() < hex.size() ? std::string(name) : hex;
                                    if (made.size() < s.size()) {
                                        written = made;
                                    }
                                }
                            }
                            if (written.data() == s.data()
                                && (t.kind == K::number || t.kind == K::percentage || t.kind == K::dimension)) {
                                made = without_leading_zero(s);
                                written = made;
                            }
                        }
                        K kind = written.data() == made.data() && t.kind == K::dimension && made == "0" ? K::number
                                 : written.data() == made.data() && t.kind == K::percentage && made == "0" ? K::number
                                 : t.kind == K::hash && !made.empty() && made[0] != '#' ? K::ident
                                 : t.kind == K::ident && !made.empty() && made[0] == '#' && written.data() == made.data()
                                     ? K::hash
                                     : t.kind;
                        put(written, kind, gap, dropped, depth, written != s);
                        gap = dropped = false;
                        if (t.kind == K::function || t.kind == K::open_paren || t.kind == K::open_square
                            || t.kind == K::open_curly) {
                            ++depth;
                        } else if ((t.kind == K::close_paren || t.kind == K::close_square || t.kind == K::close_curly)
                                   && depth > 0) {
                            --depth;
                        }
                    }
                    if (have_prev && (prev_kind == K::bad_string || (prev_kind == K::delim && prev == "\\"))) {
                        out.push_back('\n');   // the line end that made it so
                    }
                    std::string closed;
                    css_closed(closed, out);
                    return closed;
                }
            };

            // The name a sheet's first bytes declare as its encoding (CSS Syntax 3,
            // 3.2, from memory): within its first 1024 bytes exactly `@charset "`,
            // bytes other than `"`, then `";`; npos-like (has false) where they do
            // not. Only these bytes declare; an @charset written otherwise (a
            // space before the ;, two after @charset, single quotes, a comment
            // before it) is no declaration. The name is trimmed of ASCII white
            // space, as the Encoding standard's "get an encoding" trims a label
            struct DeclaredCharset {
                bool has = false;
                std::string_view name;
            };

            DeclaredCharset declared_charset(std::string_view s) noexcept {
                constexpr std::string_view head = "@charset \"";
                if (!s.starts_with(head)) {
                    return {};
                }
                const size_t quote = s.find('"', head.size());
                if (quote == std::string_view::npos || quote + 1 >= s.size() || quote + 2 > 1024 || s[quote + 1] != ';') {
                    return {};
                }
                std::string_view name = s.substr(head.size(), quote - head.size());
                auto white = [](char c) { return c == '\t' || c == '\n' || c == '\f' || c == '\r' || c == ' '; };
                while (!name.empty() && white(name.front())) {
                    name.remove_prefix(1);
                }
                while (!name.empty() && white(name.back())) {
                    name.remove_suffix(1);
                }
                return {true, name};
            }

            std::string minified(std::string_view text, Where where, std::string_view property, bool keep) {
                Joiner j{where, property, keep, {}, {}, K::whitespace, false, false, std::string_view::npos};
                return j.run(text);
            }
        }
    }

    string minify_css(string_view css, const css_minify_options& options) {
        using namespace detail;
        css_stylesheet sheet = css_stylesheet::parse(css, css_parse_options{.max_tokens = size_t(-1)});
        // the sheet straight into its string (DESIGN 1028)
        StringOut out;
        std::string licenses;
        // the license comments of the sheet's top level, first
        if (options.keep_license_comments) {
            std::vector<css_token> tokens;
            bool cut = false;
            css_lex(css, size_t(-1), tokens, cut);
            // between rules: at the top level, before a rule's first token. The blocks
            // as the parser nests them, ( [ { and functions: a closer ends only the block
            // it matches (a } inside an open [ ends nothing, and a comment after it lies
            // in a value, kept there: taken to the top as well it was written twice)
            std::string open;   // the closers awaited, innermost last
            bool between = true;
            for (const css_token& t : tokens) {
                const size_t depth = open.size();
                if (t.kind == css_token_kind::open_curly) {
                    open.push_back('}');
                } else if (t.kind == css_token_kind::open_square) {
                    open.push_back(']');
                } else if (t.kind == css_token_kind::open_paren || t.kind == css_token_kind::function) {
                    open.push_back(')');
                } else if ((t.kind == css_token_kind::close_curly || t.kind == css_token_kind::close_square
                            || t.kind == css_token_kind::close_paren)
                           && depth > 0 && open.back() == css[t.begin]) {
                    open.pop_back();
                    if (open.empty() && t.kind == css_token_kind::close_curly) {
                        between = true;
                    }
                    continue;
                } else if (depth == 0 && t.kind == css_token_kind::semicolon) {
                    between = true;
                    continue;
                }
                if (t.kind == css_token_kind::open_curly || t.kind == css_token_kind::open_square
                    || t.kind == css_token_kind::open_paren || t.kind == css_token_kind::function) {
                    if (depth == 0) {
                        between = false;
                    }
                    continue;
                }
                if (t.kind == css_token_kind::comment) {
                    if (depth == 0 && between && t.end - t.begin >= 3 && css[t.begin + 2] == '!') {
                        css_closed(licenses, css.substr(t.begin, t.end - t.begin));
                    }
                } else if (depth == 0 && t.kind != css_token_kind::whitespace && t.kind != css_token_kind::cdo
                           && t.kind != css_token_kind::cdc) {
                    between = false;
                }
            }
        }
        auto rules = sheet.rules();
        // a first @charset ended by ; is written first, the licences after it; one with a block
        // (no @charset: the bytes `@charset "…";` are its whole form) as any other at-rule
        const bool charset_first = !rules.empty() && rules[0].kind == css_rule_kind::at && !rules[0].has_block
                                   && css_ascii_ci(rules[0].name.as_string_view(), "charset");
        if (!charset_first) {
            out += licenses;
        }
        std::vector<size_t> ends;   // the blocks open: the index past each one's descendants
        auto close_to = [&](size_t k) {
            while (!ends.empty() && ends.back() <= k) {
                if (!out.empty() && out.back() == ';') {
                    out.pop_back();
                }
                out.push_back('}');
                ends.pop_back();
            }
        };
        for (size_t k = 0; k < rules.size(); ++k) {
            close_to(k);
            const css_rule& r = rules[k];
            if (r.kind == css_rule_kind::at) {
                std::string head = "@";
                css_write_name(head, r.name.as_string_view());
                std::string prelude = minified(r.prelude.as_string_view(), Where::at_prelude, {}, options.keep_license_comments);
                out += head;
                if (!prelude.empty()) {
                    // one space: @charset "…" is read by its exact bytes
                    out.push_back(' ');
                    out += prelude;
                }
                if (k == 0 && charset_first) {
                    out.push_back(';');
                    out += licenses;   // after it: @charset must be the first bytes
                    continue;
                }
            } else {
                out += minified(r.prelude.as_string_view(), Where::selector, {}, options.keep_license_comments);
            }
            if (!r.has_block) {
                out.push_back(';');
                continue;
            }
            out.push_back('{');
            if (!r.block.empty()) {
                out += minified(r.block.as_string_view(), Where::raw, {}, options.keep_license_comments);
                out.push_back('}');
                continue;
            }
            // @property's descriptors (initial-value: 0px of a <length>) are values of
            // the property it registers: written without rewrites
            const bool registers = r.kind == css_rule_kind::at && css_ascii_ci(r.name.as_string_view(), "property");
            for (const auto& d : r.declarations) {
                const bool custom = d.name.size() >= 2 && d.name.as_string_view().substr(0, 2) == "--";
                css_write_name(out, d.name.as_string_view());
                out.push_back(':');
                if (custom) {
                    css_closed(out, d.value.as_string_view());
                } else {
                    out += minified(d.value.as_string_view(), Where::value, registers ? std::string_view() : d.name.as_string_view(),
                                    options.keep_license_comments);
                }
                if (d.important) {
                    out.append("!important");
                }
                out.push_back(';');
            }
            ends.push_back(k + 1 + r.descendants);
            close_to(k + 1);
        }
        close_to(rules.size());
        // a sheet declares after no encoding it did not declare before (DESIGN 660): a first
        // @charset written in the declaration's bytes where the source's were not that form
        // (`@charset "x" ;`, a comment before it, a bad string whose `";` follows in the next
        // string), with a block or without, gets a second space after the keyword, which no
        // token's content holds: `@charset  "` is no declaration, and read again gives the same
        // what it declares is compared by name: the source's name may be no label at all
        // (`"iso-8859-2` LF `/**/";`, its comment dropped here) and become one
        const DeclaredCharset was = declared_charset(css);
        const DeclaredCharset now = declared_charset(out.view());
        // the names ASCII case-insensitively on both sides, as the encoding labels are
        auto same = [](std::string_view a, std::string_view b) noexcept {
            auto lower = [](char c) noexcept { return char(uint8_t(c - 'A') < 26 ? c + 32 : c); };
            if (a.size() != b.size()) {
                return false;
            }
            for (size_t i = 0; i < a.size(); ++i) {
                if (lower(a[i]) != lower(b[i])) {
                    return false;
                }
            }
            return true;
        };
        if (now.has && (!was.has || !same(was.name, now.name))) {
            // the space after @charset that keeps the rule from being read as
            // one: the only place the text is written twice, a sheet whose
            // charset the minified text would otherwise change
            const string text = out.finish();
            const std::string_view v = text.as_string_view();
            StringOut spaced;
            spaced.reserve(v.size() + 1);
            spaced.append(v.substr(0, 8));
            spaced.push_back(' ');
            spaced.append(v.substr(8));
            return spaced.finish();
        }
        return out.finish();
    }
}

//------------------------------------------------------------------------------
// inline_css
//------------------------------------------------------------------------------
namespace sgcl::inline v1::txt {
    namespace detail {
        namespace {
            constexpr size_t MaxInlineRules = 10000;
            // The inlining's bounds, tied to the input (the page's and the
            // sheet's bytes): the matching's work (css_select_counted: the
            // elements visited, their attributes, the matcher's steps, the
            // attribute bytes read) and the declarations given to elements,
            // each its record and its text's bytes, which the elements' style
            // attributes are written from. Past either the rest of the rules
            // stay in the <style>: 1 000 <p> and a sheet of 8 KB "p,p,…{a:b}"
            // gave 4 million declarations (213 MB), div:has(div div span) over
            // 8 000 nested divs 227 ms a selector
            constexpr size_t InlineWorkBase = size_t(1) << 20;
            constexpr size_t InlineWorkPerByte = 64;
            constexpr size_t InlineGivenBase = size_t(1) << 20;
            constexpr size_t InlineGivenPerByte = 32;

            // A declaration a selector gives an element: its precedence
            // (CSS Cascade 4, one origin): importance, then the element's own
            // style attribute over every selector, then the specificity,
            // then the order
            struct Applied {
                bool important;
                bool own;
                uint32_t specificity;
                size_t order;
                const css_declaration* d;

                bool below(const Applied& o) const noexcept {
                    if (important != o.important) {
                        return !important;
                    }
                    if (own != o.own) {
                        return !own;
                    }
                    if (specificity != o.specificity) {
                        return specificity < o.specificity;
                    }
                    return order < o.order;
                }
            };

            // An element the inlining touches: a rule matched it, or it is a
            // <style> element inlined
            struct Touched {
                const HtmlNodeData* node = nullptr;   // the document's, alive while doc is
                std::vector<Applied> applied;
                std::string style;                    // what its style attribute becomes
                bool matched = false;                 // a rule matched it: style is written
                bool dropped = false;                 // a <style> element inlined
            };

            // The touched elements by their order (the number the parser
            // gives each node: 0 to the nodes - 1, in document order): a slot
            // of 4 bytes per order up to the largest one touched (the
            // vector's growth: at most twice that), holding the element's
            // place among the touched ones; a lookup is an index, never a
            // hash (DESIGN 658). Which elements the rules match is the page's
            // choice: under std::hash (the identity in libc++ and libstdc++)
            // a page that spaced its matched elements by the bucket count put
            // them in one bucket
            struct ByOrder {
                std::vector<uint32_t> slot;      // by order: 1 + the place in touched, 0 for none
                std::vector<Touched> touched;    // in the order first touched

                Touched& at(const HtmlNodeData* node) {
                    const size_t order = node->order;
                    if (order >= slot.size()) {
                        slot.resize(order + 1, 0);   // amortized by the vector's growth
                    }
                    if (slot[order] == 0) {
                        touched.push_back(Touched{node});
                        slot[order] = uint32_t(touched.size());
                    }
                    return touched[slot[order] - 1];
                }

                const Touched* find(size_t order) const noexcept {
                    return order < slot.size() && slot[order] ? &touched[slot[order] - 1] : nullptr;
                }
            };

            // the pseudo-classes a style attribute cannot hold: those a user
            // or a browser decides, which the selector reads as matching
            // nothing (css_user_state: :hover, :invalid, ... anywhere, also
            // inside :not(), where "never" would make the rule apply to
            // every element), :link (a visited link is no :link) and
            // :user-valid; and a pseudo-element
            bool dynamic(std::string_view selector) {
                std::vector<css_token> tokens;
                bool cut = false;
                css_lex(selector, size_t(-1), tokens, cut);
                for (size_t k = 0; k + 1 < tokens.size(); ++k) {
                    if (tokens[k].kind == css_token_kind::colon && (tokens[k + 1].kind == css_token_kind::ident
                                                                    || tokens[k + 1].kind == css_token_kind::colon)) {
                        if (tokens[k + 1].kind == css_token_kind::colon) {
                            return true;   // a pseudo-element
                        }
                        const std::string n = css_lower(
                            selector.substr(tokens[k + 1].begin, tokens[k + 1].end - tokens[k + 1].begin));
                        if (n == "link" || n == "user-valid" || css_user_state(n)) {
                            return true;
                        }
                    }
                }
                return false;
            }

            // the complex selectors of a list, each its own text (commas at
            // the top level part them)
            std::vector<std::string> split_list(std::string_view text) {
                std::vector<css_token> tokens;
                bool cut = false;
                css_lex(text, size_t(-1), tokens, cut);
                std::vector<std::string> out;
                size_t from = 0;
                int depth = 0;
                for (const css_token& t : tokens) {
                    if (t.kind == css_token_kind::function || t.kind == css_token_kind::open_paren
                        || t.kind == css_token_kind::open_square) {
                        ++depth;
                    } else if ((t.kind == css_token_kind::close_paren || t.kind == css_token_kind::close_square)
                               && depth > 0) {
                        --depth;
                    } else if (t.kind == css_token_kind::comma && depth == 0) {
                        out.emplace_back(text.substr(from, t.begin - from));
                        from = t.end;
                    }
                }
                out.emplace_back(text.substr(from));
                return out;
            }

            // The text of a <style> written: the HTML parser reads it as raw
            // text up to the first </style (any case), so a "</" of the sheet
            // — in a string, a url() or a comment, where CSS reads \/ as / —
            // is written <\/: a sheet cannot close the element and open a
            // script after it
            void append_style_text(std::string& out, std::string_view text) {
                size_t from = 0;
                for (size_t at = text.find("</"); at != std::string_view::npos; at = text.find("</", at + 2)) {
                    out.append(text.substr(from, at + 1 - from));
                    out.push_back('\\');
                    from = at + 1;
                }
                out.append(text.substr(from));
            }

            // A style attribute's declarations (CSS Style Attributes: a list
            // of declarations), read as the block of a rule. A } at its top
            // level would end that block early and the rest be read as
            // rules: as a declaration list reads it, it is a part of the
            // declaration it stands in, which is then invalid, so each
            // declaration (up to a top-level ;) holding one is left out
            css_stylesheet declarations_of(std::string_view style) {
                std::vector<css_token> tokens;
                bool cut = false;
                css_lex(style, size_t(-1), tokens, cut);
                std::string block = "x{";
                size_t from = 0;      // the declaration's first byte
                bool bad = false;     // it holds a top-level }
                int depth = 0;
                auto end_declaration = [&](size_t to) {
                    if (!bad) {
                        block.append(style.substr(from, to - from));
                    }
                    from = to;
                    bad = false;
                };
                for (const css_token& t : tokens) {
                    if (t.kind == css_token_kind::function || t.kind == css_token_kind::open_paren
                        || t.kind == css_token_kind::open_square || t.kind == css_token_kind::open_curly) {
                        ++depth;
                    } else if ((t.kind == css_token_kind::close_paren || t.kind == css_token_kind::close_square
                                || t.kind == css_token_kind::close_curly) && depth > 0) {
                        --depth;
                    } else if (t.kind == css_token_kind::close_curly) {
                        bad = true;
                    } else if (t.kind == css_token_kind::semicolon && depth == 0) {
                        end_declaration(t.end);
                    }
                }
                end_declaration(style.size());
                block.append("\n}");
                return css_stylesheet::parse(block);
            }

            // The page written out (the HTML serialization algorithm, 13.3)
            // with each element's style attribute as the inlining made it, the
            // <style> elements inlined taken out, the classes dropped where
            // asked, and the rules kept in a <style> at the head's end
            // The class names a sheet's selectors may use: each . followed by
            // an identifier (a value's . never is: a number takes it, a url()
            // or a string holds it), sorted; a few more than the selectors
            // name keep a class, never drop one in use
            void classes_in(std::string_view sheet, std::vector<std::string>& out) {
                std::vector<css_token> tokens;
                bool cut = false;
                css_lex(sheet, size_t(-1), tokens, cut);
                for (size_t k = 0; k + 1 < tokens.size(); ++k) {
                    if (tokens[k].kind == css_token_kind::delim && sheet[tokens[k].begin] == '.'
                        && tokens[k + 1].kind == css_token_kind::ident && tokens[k + 1].begin == tokens[k].end) {
                        out.push_back(css_name_of(sheet.substr(tokens[k + 1].begin,
                                                               tokens[k + 1].end - tokens[k + 1].begin)));
                    }
                }
            }

            struct InlineWriter {
                const ByOrder& elements;   // the touched ones: their styles, the <style> elements inlined
                bool remove_classes;
                const std::vector<std::string>& used;                     // sorted: the classes rules still use
                std::string kept;                                         // the <style> of what stays
                bool scripting;
                TextOut out;

                void attributes(const HtmlNodeData& n) {
                    const Touched* t = elements.find(n.order);
                    const std::string* style = t && t->matched ? &t->style : nullptr;
                    bool styled = false;
                    for (const html_attribute& a : n.attrs) {
                        if (remove_classes && a.name == "class") {
                            // only the classes no rule left in a <style> uses
                            std::string kept_classes;
                            std::string_view v = a.value.as_string_view();
                            for (size_t i = 0; i < v.size();) {
                                while (i < v.size() && (v[i] == ' ' || v[i] == '\t' || v[i] == '\n' || v[i] == '\f'
                                                        || v[i] == '\r')) {
                                    ++i;
                                }
                                size_t j = i;
                                while (j < v.size() && v[j] != ' ' && v[j] != '\t' && v[j] != '\n' && v[j] != '\f'
                                       && v[j] != '\r') {
                                    ++j;
                                }
                                if (j > i && std::binary_search(used.begin(), used.end(), v.substr(i, j - i))) {
                                    kept_classes += (kept_classes.empty() ? "" : " ");
                                    kept_classes.append(v.substr(i, j - i));
                                }
                                i = j;
                            }
                            if (kept_classes.empty()) {
                                continue;
                            }
                            out.append(" class=\"");
                            html_escape(out, kept_classes, true);
                            out.push_back('"');
                            continue;
                        }
                        out.push_back(' ');
                        out.append(a.name.as_string_view());
                        out.append("=\"");
                        if (a.name == "style" && style) {
                            html_escape(out, *style, true);
                            styled = true;
                        } else {
                            html_escape(out, a.value.as_string_view(), true);
                        }
                        out.push_back('"');
                    }
                    if (style && !styled && !style->empty()) {
                        out.append(" style=\"");
                        html_escape(out, *style, true);
                        out.push_back('"');
                    }
                }

                bool open(const HtmlNodeData& n) {
                    if (n.kind == html::KElement) {
                        if (const Touched* t = elements.find(n.order); t && t->dropped) {
                            return false;
                        }
                        out.push_back('<');
                        out.append(n.name.as_string_view());
                        attributes(n);
                        out.push_back('>');
                        return !(n.ns == html::NsHtml && html_void(n.name.as_string_view()));
                    }
                    return html_open(out, n, scripting);
                }

                void close(const HtmlNodeData& n) {
                    if (!kept.empty() && n.kind == html::KElement && n.ns == html::NsHtml && n.name.as_string_view() == "head") {
                        out.append("<style>");
                        out.append(kept);
                        out.append("</style>");
                        kept.clear();
                    }
                    out.append("</");
                    out.append(n.name.as_string_view());
                    out.push_back('>');
                }

                void walk(const HtmlNodeData& root) {
                    struct Frame {
                        const HtmlNodeData* node;
                        size_t next;
                        bool in_content;
                        bool close;
                    };
                    std::vector<Frame> stack{{&root, 0, bool(root.content), false}};
                    while (!stack.empty()) {
                        Frame& f = stack.back();
                        const HtmlNodeData& owner = f.in_content ? *HtmlBuilder::data(f.node->content) : *f.node;
                        if (f.next < owner.children.size()) {
                            const HtmlNodeData& c = *HtmlBuilder::data(owner.children[f.next++]);
                            if (open(c)) {
                                stack.push_back({&c, 0, bool(c.content), c.kind == html::KElement});
                            }
                            continue;
                        }
                        if (f.in_content) {
                            f.in_content = false;
                            f.next = 0;
                            continue;
                        }
                        if (f.close) {
                            close(*f.node);
                        }
                        stack.pop_back();
                    }
                }
            };
        }
    }

    string inline_css(string_view html, string_view css, const css_inline_options& options) {
        using namespace detail;
        html_document doc = html_document::parse(html);
        ByOrder elements;   // the touched ones, by their order
        std::string sheet_text;
        if (css.empty()) {
            for (const html_node& s : doc.root().elements("style")) {
                if (s.ns() != html_namespace::html) {
                    continue;
                }
                auto type = s.attribute("type");
                if (type && !type->empty() && !css_ascii_ci(type->as_string_view(), "text/css")) {
                    continue;
                }
                // a sheet for other media (print, a width) is left as it is:
                // a style attribute applies on every screen
                if (auto media = s.attribute("media")) {
                    std::string_view m = media->as_string_view();
                    while (!m.empty() && (m.front() == ' ' || m.front() == '\t' || m.front() == '\n'
                                          || m.front() == '\f' || m.front() == '\r')) {
                        m.remove_prefix(1);
                    }
                    while (!m.empty() && (m.back() == ' ' || m.back() == '\t' || m.back() == '\n'
                                          || m.back() == '\f' || m.back() == '\r')) {
                        m.remove_suffix(1);
                    }
                    if (!m.empty() && !css_ascii_ci(m, "all") && !css_ascii_ci(m, "screen")) {
                        continue;
                    }
                }
                sheet_text.append(s.text().as_string_view());
                sheet_text.push_back('\n');
                elements.at(HtmlBuilder::data(s)).dropped = true;
            }
        } else {
            sheet_text.assign(css);
        }
        // read whole, as minify_css reads it: the page's <style> elements
        // are dropped above, so a rule the parse did not read would be
        // neither inlined nor kept (a sheet past 2^22 tokens lost its rest,
        // module review txt finding 3, DESIGN 1013); its memory is linear
        // in the sheet (CssInline.BytesAByteOfTheSheet)
        css_stylesheet sheet = css_stylesheet::parse(sheet_text, css_parse_options{.max_tokens = size_t(-1)});
        auto rules = sheet.rules();
        std::string kept;
        // the one bound left on that parse, a sheet of 4 GiB or more (whose
        // offsets do not fit the tokens' 32 bits), reads no rule: the sheet
        // stays as it is, in the <style> of the rules that stay
        if (sheet_text.size() >= (size_t(1) << 32) && options.keep_style_elements) {
            append_style_text(kept, sheet_text);
        }
        size_t inlined = 0;
        const size_t input = html.size() + sheet_text.size();
        const size_t most_work = InlineWorkBase + InlineWorkPerByte * input;
        const size_t most_given = InlineGivenBase + InlineGivenPerByte * input;
        size_t work = 0;
        size_t given = 0;
        bool spent = false;   // a bound passed: the rest stays
        size_t order = 0;
        std::vector<const HtmlNodeData*> found;
        const HtmlNodeData* root = HtmlBuilder::data(doc.root());
        for (size_t k = 0; k < rules.size(); k += 1 + rules[k].descendants) {
            const css_rule& r = rules[k];
            bool stays = r.kind != css_rule_kind::style || r.descendants > 0 || inlined >= MaxInlineRules || spent;
            std::vector<std::string> stay_selectors;
            if (!stays) {
                ++inlined;
                // what the rule gives an element it matches
                size_t per_element = 0;
                for (const css_declaration& d : r.declarations) {
                    per_element += sizeof(Applied) + d.name.size() + d.value.size();
                }
                for (const std::string& one : split_list(r.prelude.as_string_view())) {
                    auto sel = css_compile(one);
                    if (!sel || (*sel)->list.size() != 1 || dynamic(one) || spent) {
                        stay_selectors.push_back(one);
                        continue;
                    }
                    found.clear();
                    if (!css_select_counted(**sel, root, found, work, most_work)
                        || found.size() * per_element > most_given - given) {
                        spent = true;
                        stay_selectors.push_back(one);
                        continue;
                    }
                    given += found.size() * per_element;
                    const uint32_t spec = css_specificity(**sel, 0);
                    for (const HtmlNodeData* e : found) {
                        Touched& t = elements.at(e);
                        t.matched = true;
                        auto& list = t.applied;
                        for (const css_declaration& d : r.declarations) {
                            list.push_back({d.important, false, spec, order++, &d});
                        }
                    }
                }
            }
            if (stays || !stay_selectors.empty()) {
                if (!options.keep_style_elements) {
                    continue;
                }
                // the rule written as the sheet writes it, its selectors those that stay
                std::string text;
                std::string prelude;
                if (stays) {
                    prelude = std::string(r.prelude.as_string_view());
                } else {
                    for (size_t s = 0; s < stay_selectors.size(); ++s) {
                        prelude += (s ? "," : "") + stay_selectors[s];
                    }
                }
                std::vector<size_t> ends;
                for (size_t m = k; m <= k + r.descendants; ++m) {
                    while (!ends.empty() && ends.back() <= m) {
                        text += "}";
                        ends.pop_back();
                    }
                    const css_rule& x = rules[m];
                    if (x.kind == css_rule_kind::at) {
                        text += "@";
                        css_write_name(text, x.name.as_string_view());
                        if (!x.prelude.empty()) {
                            text += " ";
                            css_closed(text, x.prelude.as_string_view());
                        }
                    } else {
                        css_closed(text, m == k ? std::string_view(prelude) : x.prelude.as_string_view());
                    }
                    if (!x.has_block) {
                        text += ";";
                        continue;
                    }
                    text += "{";
                    if (!x.block.empty()) {
                        css_closed(text, x.block.as_string_view());
                        text += "}";
                        continue;
                    }
                    for (const auto& d : x.declarations) {
                        css_write_name(text, d.name.as_string_view());
                        text += ":";
                        css_closed(text, d.value.as_string_view());
                        if (d.important) {
                            text += "!important";
                        }
                        text += ";";
                    }
                    ends.push_back(m + 1 + x.descendants);
                }
                while (!ends.empty()) {
                    text += "}";
                    ends.pop_back();
                }
                append_style_text(kept, text);
            }
        }
        // each element's style attribute: the declarations that win, in the
        // order of their precedence (a later one in the attribute over an
        // earlier one of a shorthand), its own declarations among them
        vector<css_stylesheet> keep_alive;   // the style attributes' declarations, while they are written
        for (Touched& t : elements.touched) {
            if (!t.matched) {
                continue;
            }
            const HtmlNodeData* e = t.node;
            std::vector<Applied>& list = t.applied;
            const html_attribute* own = nullptr;
            for (const html_attribute& a : e->attrs) {
                if (a.name == "style") {
                    own = &a;
                    break;
                }
            }
            if (own) {
                css_stylesheet decls = declarations_of(own->value.as_string_view());
                keep_alive.push_back(decls);
                auto rs = decls.rules();
                if (!rs.empty()) {
                    for (const css_declaration& d : rs[0].declarations) {
                        list.push_back({d.important, true, 0, order++, &d});
                    }
                }
            }
            // the winner of each property (custom properties by their exact name)
            std::unordered_map<std::string, size_t, sgcl::detail::KeyedHash, std::equal_to<>> win;
            for (size_t m = 0; m < list.size(); ++m) {
                std::string_view n = list[m].d->name.as_string_view();
                std::string key = n.substr(0, 2) == "--" ? std::string(n) : css_lower(n);
                auto [it, fresh] = win.try_emplace(key, m);
                if (!fresh && list[it->second].below(list[m])) {
                    it->second = m;
                }
            }
            std::vector<size_t> winners;
            for (auto& [key, m] : win) {
                winners.push_back(m);
            }
            std::sort(winners.begin(), winners.end(), [&](size_t a, size_t b) { return list[a].below(list[b]); });
            std::string style;
            for (size_t m : winners) {
                const css_declaration& d = *list[m].d;
                if (!style.empty()) {
                    style += " ";
                }
                css_write_name(style, d.name.as_string_view());
                style += ": ";
                css_closed(style, d.value.as_string_view());
                if (d.important) {
                    style += " !important";
                }
                style += ";";
            }
            t.style = std::move(style);
        }
        // the classes the rules left in a <style> use: those kept here, and
        // the page's own <style> elements not inlined (other media or type,
        // or all of them when a sheet is given)
        std::vector<std::string> used;
        if (options.remove_classes) {
            classes_in(kept, used);
            for (const html_node& st : doc.root().elements("style")) {
                if (const Touched* t = elements.find(HtmlBuilder::data(st)->order); !t || !t->dropped) {
                    classes_in(st.text().as_string_view(), used);
                }
            }
            std::sort(used.begin(), used.end());
            used.erase(std::unique(used.begin(), used.end()), used.end());
        }
        InlineWriter w{elements, options.remove_classes, used, kept, true, {}};
        w.walk(*HtmlBuilder::data(doc.root()));
        if (!w.kept.empty()) {
            // no head written (a fragment): the rules that stay at the start
            // the page once more, not three times (DESIGN 1028): the rules
            // and the body written into one string of their size
            const string body = w.out.finish();
            constexpr std::string_view open = "<style>", close = "</style>";
            StringOut page;
            page.reserve(open.size() + w.kept.size() + close.size() + body.size());
            page.append(open);
            page.append(w.kept);
            page.append(close);
            page.append(body.as_string_view());
            return page.finish();
        }
        return w.out.finish();
    }
}
