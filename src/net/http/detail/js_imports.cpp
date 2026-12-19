//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// js_imports.h: the tokens of ECMAScript's lexical grammar (ECMA-262 §12)
// that can hide an import, and the import and export declarations' module
// specifiers (§16.2.2, §16.2.3) and import() calls (§13.3.10)
#include <src/net/http/detail/js_imports.h>
#include <sgcl/core/detail/os.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace sgcl::inline v1::net::http::detail {
    namespace {
        enum class Tok : uint8_t {
            end,
            ident,       // an identifier or a keyword
            number,
            string,      // at/size: the text inside the quotes
            punct,       // c: its first character ('.' for "..." too, size 3)
            tmpl_head,   // a template's text up to a ${: an expression follows
            tmpl,        // a template's text to its closing `: ends an expression
            regex,
        };

        struct Token {
            Tok kind = Tok::end;
            uint32_t at = 0;
            uint32_t size = 0;
            char c = 0;
        };

        SGCL_INLINE_HOT bool ident_start(unsigned char c) noexcept {
            return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '$' || c == '\\' || c >= 0x80;
        }

        SGCL_INLINE_HOT bool ident_part(unsigned char c) noexcept {
            return ident_start(c) || (c >= '0' && c <= '9');
        }

        // The words after which "/" begins a regular expression: what
        // precedes an expression (ECMA-262's keywords that take an operand)
        bool operand_keyword(std::string_view w) noexcept {
            switch (w.size()) {
                case 2: return w == "in" || w == "of" || w == "do";
                case 3: return w == "new";
                case 4: return w == "void" || w == "case" || w == "else";
                case 5: return w == "throw" || w == "yield" || w == "await";
                case 6: return w == "return" || w == "typeof" || w == "delete";
                case 10: return w == "instanceof";
                default: return false;
            }
        }

        class Lexer {
        public:
            explicit Lexer(std::string_view s) noexcept
            : _s(s) {
            }

            bool truncated = false;

            Token next() {
                if (_pushed) {
                    _pushed = false;
                    return _back;
                }
                Token t = _scan();
                _after(t);
                return t;
            }

            // The token read last given back: the next next() returns it
            void unget(const Token& t) noexcept {
                _back = t;
                _pushed = true;
            }

            std::string_view text(const Token& t) const noexcept {
                return _s.substr(t.at, t.size);
            }

            // Whether the significant token before the last one read was a
            // single "." (a member: obj.import)
            bool after_dot() const noexcept {
                return _dot_before;
            }

        private:
            std::string_view _s;
            size_t _p = 0;
            std::vector<uint32_t> _braces;   // per ${ open: the braces opened inside it since
            bool _regex_ok = true;           // a "/" now begins a regular expression
            bool _dot = false;               // the last token was a single "."
            bool _dot_before = false;
            bool _pushed = false;
            Token _back;

            SGCL_INLINE_HOT bool _at_end() const noexcept {
                return _p >= _s.size();
            }

            void _after(const Token& t) noexcept {
                _dot_before = _dot;
                _dot = t.kind == Tok::punct && t.c == '.' && t.size == 1;
                switch (t.kind) {
                    case Tok::ident:
                        _regex_ok = operand_keyword(text(t));
                        break;
                    case Tok::number:
                    case Tok::string:
                    case Tok::tmpl:
                    case Tok::regex:
                        _regex_ok = false;
                        break;
                    case Tok::tmpl_head:
                        _regex_ok = true;
                        break;
                    case Tok::punct:
                        _regex_ok = !(t.c == ')' || t.c == ']' || t.c == '}');
                        break;
                    case Tok::end:
                        break;
                }
            }

            void _skip_space_and_comments() noexcept {
                while (!_at_end()) {
                    const unsigned char c = (unsigned char)_s[_p];
                    if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f') {
                        ++_p;
                    } else if (c == '/' && _p + 1 < _s.size() && _s[_p + 1] == '/') {
                        while (!_at_end() && _s[_p] != '\n' && _s[_p] != '\r') {
                            ++_p;
                        }
                    } else if (c == '/' && _p + 1 < _s.size() && _s[_p + 1] == '*') {
                        const size_t close = _s.find("*/", _p + 2);
                        _p = close == std::string_view::npos ? _s.size() : close + 2;
                    } else if (c == 0xC2 && _p + 1 < _s.size() && (unsigned char)_s[_p + 1] == 0xA0) {
                        _p += 2;   // U+00A0, a space of the grammar
                    } else if (c == 0xEF && _p + 2 < _s.size() && (unsigned char)_s[_p + 1] == 0xBB && (unsigned char)_s[_p + 2] == 0xBF) {
                        _p += 3;   // U+FEFF
                    } else {
                        break;
                    }
                }
            }

            // A template's characters from _p to its end (`) or its next
            // ${, which opens an expression
            Token _template_part(size_t start) {
                while (!_at_end()) {
                    const char c = _s[_p];
                    if (c == '\\') {
                        _p += 2;
                        continue;
                    }
                    if (c == '`') {
                        ++_p;
                        return Token{Tok::tmpl, uint32_t(start), uint32_t(_p - start), 0};
                    }
                    if (c == '$' && _p + 1 < _s.size() && _s[_p + 1] == '{') {
                        _p += 2;
                        if (_braces.size() >= JsImportsMaxNesting) {
                            truncated = true;
                            _p = _s.size();
                            return Token{};
                        }
                        _braces.push_back(0);
                        return Token{Tok::tmpl_head, uint32_t(start), uint32_t(_p - start), 0};
                    }
                    ++_p;
                }
                _p = _s.size();
                return Token{Tok::tmpl, uint32_t(start), uint32_t(_s.size() - start), 0};
            }

            Token _scan() {
                _skip_space_and_comments();
                if (_at_end()) {
                    return Token{};
                }
                const size_t start = _p;
                const unsigned char c = (unsigned char)_s[_p];
                if (c == '"' || c == '\'') {
                    ++_p;
                    while (!_at_end() && _s[_p] != char(c) && _s[_p] != '\n' && _s[_p] != '\r') {
                        _p += _s[_p] == '\\' ? 2 : 1;
                    }
                    const size_t end = std::min(_p, _s.size());
                    if (!_at_end() && _s[_p] == char(c)) {
                        ++_p;
                    }
                    return Token{Tok::string, uint32_t(start + 1), uint32_t(end - start - 1), 0};
                }
                if (c == '`') {
                    ++_p;
                    return _template_part(start);
                }
                if (c == '}' && !_braces.empty()) {
                    if (_braces.back() == 0) {
                        _braces.pop_back();   // the ${ closed: the template goes on
                        ++_p;
                        return _template_part(start);
                    }
                    --_braces.back();
                    ++_p;
                    return Token{Tok::punct, uint32_t(start), 1, '}'};
                }
                if (c == '{' && !_braces.empty()) {
                    ++_braces.back();
                    ++_p;
                    return Token{Tok::punct, uint32_t(start), 1, '{'};
                }
                if (c == '/' && _regex_ok) {
                    // a regular expression literal: to its unescaped "/"
                    // outside a class, then its flags
                    ++_p;
                    bool in_class = false;
                    while (!_at_end()) {
                        const char d = _s[_p];
                        if (d == '\n' || d == '\r') {
                            break;
                        }
                        if (d == '\\') {
                            _p += 2;
                            continue;
                        }
                        ++_p;
                        if (d == '[') {
                            in_class = true;
                        } else if (d == ']') {
                            in_class = false;
                        } else if (d == '/' && !in_class) {
                            break;
                        }
                    }
                    while (!_at_end() && ident_part((unsigned char)_s[_p])) {
                        ++_p;
                    }
                    _p = std::min(_p, _s.size());
                    return Token{Tok::regex, uint32_t(start), uint32_t(_p - start), 0};
                }
                if (ident_start(c)) {
                    while (!_at_end() && ident_part((unsigned char)_s[_p])) {
                        _p += _s[_p] == '\\' ? 2 : 1;
                    }
                    _p = std::min(_p, _s.size());
                    return Token{Tok::ident, uint32_t(start), uint32_t(_p - start), 0};
                }
                if ((c >= '0' && c <= '9') || (c == '.' && _p + 1 < _s.size() && _s[_p + 1] >= '0' && _s[_p + 1] <= '9')) {
                    while (!_at_end() && (ident_part((unsigned char)_s[_p]) || _s[_p] == '.')) {
                        ++_p;
                    }
                    return Token{Tok::number, uint32_t(start), uint32_t(_p - start), 0};
                }
                if (c == '.' && _p + 2 < _s.size() && _s[_p + 1] == '.' && _s[_p + 2] == '.') {
                    _p += 3;
                    return Token{Tok::punct, uint32_t(start), 3, '.'};
                }
                ++_p;
                return Token{Tok::punct, uint32_t(start), 1, char(c)};
            }
        };

        // An ident token of this word
        SGCL_INLINE_HOT bool word(const Lexer& lx, const Token& t, std::string_view w) noexcept {
            return t.kind == Tok::ident && lx.text(t) == w;
        }

        SGCL_INLINE_HOT bool punct(const Token& t, char c) noexcept {
            return t.kind == Tok::punct && t.c == c && t.size == 1;
        }

        // The longest clause read for a from: past it, the declaration is
        // taken for none (a misread costs a hint)
        constexpr int ClauseTokensMax = 4096;
    }

    JsImports js_imports(std::string_view source) {
        JsImports out;
        if (source.size() > JsImportsMaxBytes) {
            out.truncated = true;
            return out;
        }
        Lexer lx(source);
        auto add = [&](const Token& t, bool dynamic) -> bool {
            // a specifier with an escape is left out: its text is not the
            // name (a misread costs a hint)
            if (lx.text(t).find('\\') != std::string_view::npos) {
                return true;
            }
            if (out.specifiers.size() >= JsImportsMaxSpecifiers) {
                out.truncated = true;
                return false;
            }
            out.specifiers.push_back(JsSpecifier{t.at, t.size, dynamic});
            return true;
        };
        // the tokens of a clause up to `from "x"`: the specifier found, or
        // the token that ended the search given back
        auto from_clause = [&]() -> bool {
            for (int i = 0; i < ClauseTokensMax; ++i) {
                Token t = lx.next();
                if (t.kind == Tok::end) {
                    return true;
                }
                if (word(lx, t, "from")) {
                    Token s = lx.next();
                    if (s.kind == Tok::string) {
                        return add(s, false);
                    }
                    lx.unget(s);
                    return true;
                }
                if (punct(t, ';') || t.kind == Tok::string || word(lx, t, "import") || word(lx, t, "export")) {
                    lx.unget(t);
                    return true;
                }
            }
            return true;
        };
        for (;;) {
            Token t = lx.next();
            if (t.kind == Tok::end) {
                break;
            }
            if (t.kind != Tok::ident || lx.after_dot()) {
                continue;
            }
            const std::string_view w = lx.text(t);
            if (w == "import") {
                Token n = lx.next();
                if (n.kind == Tok::string) {
                    if (!add(n, false)) {
                        break;
                    }
                } else if (punct(n, '(')) {
                    Token s = lx.next();
                    if (s.kind == Tok::string) {
                        Token close = lx.next();
                        if (punct(close, ')') || punct(close, ',')) {
                            if (!add(s, true)) {
                                break;
                            }
                        } else {
                            lx.unget(close);
                        }
                    } else {
                        lx.unget(s);
                    }
                } else if (punct(n, '.')) {
                    // import.meta
                } else {
                    lx.unget(n);
                    if (!from_clause()) {
                        break;
                    }
                }
            } else if (w == "export") {
                Token n = lx.next();
                if (punct(n, '*')) {
                    if (!from_clause()) {
                        break;
                    }
                } else if (punct(n, '{')) {
                    // to the list's "}", then a from or none
                    int i = 0;
                    Token k;
                    do {
                        k = lx.next();
                    } while (k.kind != Tok::end && !punct(k, '}') && ++i < ClauseTokensMax);
                    if (punct(k, '}')) {
                        Token f = lx.next();
                        if (word(lx, f, "from")) {
                            Token s = lx.next();
                            if (s.kind == Tok::string) {
                                if (!add(s, false)) {
                                    break;
                                }
                            } else {
                                lx.unget(s);
                            }
                        } else {
                            lx.unget(f);
                        }
                    }
                } else {
                    lx.unget(n);
                }
            }
        }
        out.truncated = out.truncated || lx.truncated;
        return out;
    }
}
