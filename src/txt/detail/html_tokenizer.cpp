//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/txt/detail/html_tokenizer.h, the library's own header (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <src/txt/detail/html_tokenizer.h>

#include <sgcl/core/detail/keyed_hash.h>
#include <sgcl/core/utf8.h>
#include <src/txt/detail/html_entities.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>

namespace sgcl::inline v1::txt::detail::html {
    void append_utf8(std::string& out, char32_t c) {
        if (c < 0x80) {
            out.push_back(char(c));
        } else if (c < 0x800) {
            out.push_back(char(0xC0 | c >> 6));
            out.push_back(char(0x80 | (c & 63)));
        } else if (c < 0x10000) {
            out.push_back(char(0xE0 | c >> 12));
            out.push_back(char(0x80 | (c >> 6 & 63)));
            out.push_back(char(0x80 | (c & 63)));
        } else {
            out.push_back(char(0xF0 | c >> 18));
            out.push_back(char(0x80 | (c >> 12 & 63)));
            out.push_back(char(0x80 | (c >> 6 & 63)));
            out.push_back(char(0x80 | (c & 63)));
        }
    }

    void Tokenizer::chars(char c) {
        if (_chars.empty()) {
            _chars_at = _i;
        }
        _chars.push_back(c);
    }

    void Tokenizer::chars(std::string_view s) {
        if (_chars.empty()) {
            _chars_at = _i;
        }
        _chars.append(s);
    }

    bool Tokenizer::flush_chars() {
        if (_chars.empty()) {
            return false;
        }
        _tok->type = TkCharacters;
        _tok->data.swap(_chars);
        _chars.clear();
        _tok->offset = _chars_at;
        _emitted = true;
        return true;
    }

    void Tokenizer::emit_current() {
        if (_cur.type == TkStartTag || _cur.type == TkEndTag) {
            if (_cur.type == TkStartTag) {
                last_start_tag = _cur.name;
            } else {
                if (!_cur.attrs.empty()) {
                    error("end-tag-with-attributes");
                }
                if (_cur.self_closing) {
                    error("end-tag-with-trailing-solidus");
                }
            }
        }
        if (flush_chars()) {
            _pending_tag = true;
            return;
        }
        *_tok = std::move(_cur);
        _cur.clear();
        _emitted = true;
    }

    void Tokenizer::emit_eof() {
        if (flush_chars()) {
            _pending_eof = true;
            return;
        }
        _tok->type = TkEof;
        _tok->offset = _s.size();
        _pending_eof = true;
        _emitted = true;
    }

    void Tokenizer::start_tag(uint8_t type) {
        _cur.clear();
        _cur.type = type;
        _cur.offset = _i;
        if (_attr_indexed) {
            // a new set, not clear(): clearing keeps the buckets, and a set
            // grown once by a tag of many attributes would cost its size at
            // every tag after
            std::unordered_set<std::string, sgcl::detail::KeyedHash, std::equal_to<>>().swap(_attr_names);
            _attr_indexed = false;
        }
    }

    void Tokenizer::end_attr_name() {
        if (_cur.attrs.empty()) {
            return;
        }
        const size_t before = _cur.attrs.size() - 1;
        const std::string& n = _cur.attrs.back().name;
        bool dup = false;
        if (before < AttrScan) {
            for (size_t k = 0; k < before && !dup; ++k) {
                dup = _cur.attrs[k].name == n;
            }
        } else {
            if (!_attr_indexed) {
                _attr_indexed = true;
                _attr_names.reserve(before * 2);
                for (size_t k = 0; k < before; ++k) {
                    _attr_names.insert(_cur.attrs[k].name);
                }
            }
            dup = !_attr_names.insert(n).second;
        }
        if (dup) {
            error("duplicate-attribute");
            _attr_dup = true;
        }
    }

    void Tokenizer::drop_duplicate_attr() {
        if (_attr_dup && !_cur.attrs.empty()) {
            _cur.attrs.pop_back();
            _attr_dup = false;
        }
    }

    bool Tokenizer::starts_ci(std::string_view word) const noexcept {
        if (_s.size() - std::min(_i, _s.size()) < word.size()) {
            return false;
        }
        for (size_t k = 0; k < word.size(); ++k) {
            if (ascii_lower(_s[_i + k]) != word[k]) {
                return false;
            }
        }
        return true;
    }

    void Tokenizer::char_ref() {
        bool in_attr = _return_state == SAttrValueDq || _return_state == SAttrValueSq
            || _return_state == SAttrValueUnq;
        auto flush = [&](std::string_view s) {
            if (in_attr) {
                _cur.attrs.back().value.append(s);
            } else {
                chars(s);
            }
        };
        char c = _i < _s.size() ? _s[_i] : '\0';
        if (at_end() || !(ascii_alnum(c) || c == '#')) {
            flush("&");
            return;
        }
        if (c == '#') {
            ++_i;
            bool hex = _i < _s.size() && (_s[_i] == 'x' || _s[_i] == 'X');
            size_t start = _i;
            if (hex) {
                ++_i;
            }
            size_t digits_at = _i;
            uint64_t v = 0;
            while (_i < _s.size() && (hex ? ascii_hex(_s[_i]) : ascii_digit(_s[_i]))) {
                char d = _s[_i++];
                v = v * (hex ? 16 : 10) + uint64_t(ascii_digit(d) ? d - '0' : (d | 32) - 'a' + 10);
                if (v > 0x10FFFF) {
                    v = 0x110000;
                }
            }
            if (_i == digits_at) {
                error("absence-of-digits-in-numeric-character-reference");
                _i = start;
                flush("&#");
                return;
            }
            if (_i < _s.size() && _s[_i] == ';') {
                ++_i;
            } else {
                error("missing-semicolon-after-character-reference");
            }
            char32_t cp = char32_t(v);
            if (cp == 0) {
                error("null-character-reference");
                cp = 0xFFFD;
            } else if (cp > 0x10FFFF) {
                error("character-reference-outside-unicode-range");
                cp = 0xFFFD;
            } else if (cp >= 0xD800 && cp <= 0xDFFF) {
                error("surrogate-character-reference");
                cp = 0xFFFD;
            } else if (cp >= 0x80 && cp <= 0x9F) {
                static constexpr char32_t c1[32] = {
                    0x20AC, 0x81, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160,
                    0x2039, 0x0152, 0x8D, 0x017D, 0x8F, 0x90, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013,
                    0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x9D, 0x017E, 0x0178,
                };
                error("control-character-reference");
                cp = c1[cp - 0x80];
            }
            std::string out;
            append_utf8(out, cp);
            flush(out);
            return;
        }
        // a named reference: the longest name of the table that the input begins with
        size_t end = _i;
        while (end < _s.size() && end - _i < 32 && ascii_alnum(_s[end])) {
            ++end;
        }
        if (end < _s.size() && _s[end] == ';' && end - _i < 32) {
            ++end;
        }
        const NamedReference* found = nullptr;
        size_t len = 0;
        for (size_t n = end - _i; n > 0 && !found; --n) {
            std::string_view cand = _s.substr(_i, n);
            const NamedReference* b = NamedReferences;
            const NamedReference* e = NamedReferences + sizeof NamedReferences / sizeof NamedReferences[0];
            auto it = std::lower_bound(b, e, cand, [](const NamedReference& r, std::string_view k) {
                return r.name < k;
            });
            if (it != e && it->name == cand) {
                found = it;
                len = n;
            }
        }
        if (!found) {
            // an ambiguous ampersand: the alphanumerics as they are
            size_t k = _i;
            while (k < _s.size() && ascii_alnum(_s[k])) {
                ++k;
            }
            if (k < _s.size() && _s[k] == ';') {
                error("unknown-named-character-reference");
            }
            flush("&");
            return;
        }
        bool semicolon = found->name.back() == ';';
        char next = _i + len < _s.size() ? _s[_i + len] : '\0';
        if (in_attr && !semicolon && (next == '=' || ascii_alnum(next))) {
            // historical: in an attribute, &amp without its semicolon before = or a letter is text
            flush("&");
            return;
        }
        if (!semicolon) {
            error("missing-semicolon-after-character-reference");
        }
        _i += len;
        std::string out;
        append_utf8(out, found->first);
        if (found->second) {
            append_utf8(out, found->second);
        }
        flush(out);
    }
}

namespace sgcl::inline v1::txt::detail::html {
    auto Token::attr(std::string_view n) const noexcept -> const Attr* {
        for (const Attr& a : attrs) {
            if (a.name == n) {
                return &a;
            }
        }
        return nullptr;
    }

    std::string_view preprocess(std::string_view s, std::string& buffer) {
        if (s.find('\r') == std::string_view::npos && sgcl::utf8::valid(s)) {
            return s;
        }
        buffer = preprocess(s);
        return buffer;
    }

    std::string preprocess(std::string_view s) {
        std::string out;
        out.reserve(s.size());
        for (size_t i = 0; i < s.size();) {
            unsigned char c = (unsigned char)s[i];
            if (c == '\r') {
                out.push_back('\n');
                i += (i + 1 < s.size() && s[i + 1] == '\n') ? 2 : 1;
                continue;
            }
            if (c < 0x80) {
                out.push_back(char(c));
                ++i;
                continue;
            }
            // the UTF-8 decoder of the Encoding standard: a sequence that breaks
            // off is one U+FFFD for its valid prefix, the breaking byte read again
            size_t need = 0;
            unsigned char lower = 0x80, upper = 0xBF;
            if (c >= 0xC2 && c <= 0xDF) {
                need = 1;
            } else if (c >= 0xE0 && c <= 0xEF) {
                need = 2;
                lower = c == 0xE0 ? 0xA0 : 0x80;
                upper = c == 0xED ? 0x9F : 0xBF;
            } else if (c >= 0xF0 && c <= 0xF4) {
                need = 3;
                lower = c == 0xF0 ? 0x90 : 0x80;
                upper = c == 0xF4 ? 0x8F : 0xBF;
            }
            if (need == 0) {
                out.append("\xEF\xBF\xBD");
                ++i;
                continue;
            }
            size_t j = i + 1, got = 0;
            while (got < need && j < s.size() && (unsigned char)s[j] >= lower && (unsigned char)s[j] <= upper) {
                ++j;
                ++got;
                lower = 0x80;
                upper = 0xBF;
            }
            if (got == need) {
                out.append(s.substr(i, j - i));
            } else {
                out.append("\xEF\xBF\xBD");
            }
            i = j;
        }
        return out;
    }
}
