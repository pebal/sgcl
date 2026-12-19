//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/io/line_editor.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/blocking.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/text_checks.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/function.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/error.h>
#include <sgcl/io/line_editor.h>
#include <sgcl/io/os.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/terminal.h>
#include <sgcl/io/writer.h>
#include <src/io/line_editor_state.h>
#include <src/io/detail/columns.h>

#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

#if defined(__aarch64__) && defined(__ARM_NEON)
#include <arm_neon.h>
#define SGCL_LINE_EDITOR_NEON 1
#endif

namespace sgcl::inline v1::io {
    namespace detail {
        void append_utf8(std::string& out, char32_t c) noexcept {
            if (c < 0x80) {
                out += char(c);
            } else if (c < 0x800) {
                out += char(0xC0 | (c >> 6));
                out += char(0x80 | (c & 0x3F));
            } else if (c < 0x10000) {
                out += char(0xE0 | (c >> 12));
                out += char(0x80 | ((c >> 6) & 0x3F));
                out += char(0x80 | (c & 0x3F));
            } else {
                out += char(0xF0 | (c >> 18));
                out += char(0x80 | ((c >> 12) & 0x3F));
                out += char(0x80 | ((c >> 6) & 0x3F));
                out += char(0x80 | (c & 0x3F));
            }
        }

        namespace {
            // The character at byte i of s, U+FFFD for a byte that begins
            // none; the bytes it takes
            size_t utf8_step(std::string_view s, size_t i, char32_t& out) noexcept {
                const unsigned char b = static_cast<unsigned char>(s[i]);
                size_t n = b < 0x80 ? 1 : (b >> 5) == 6 ? 2 : (b >> 4) == 14 ? 3 : (b >> 3) == 30 ? 4 : 0;
                char32_t c = n == 1 ? b : n == 2 ? (b & 0x1F) : n == 3 ? (b & 0x0F) : (b & 0x07);
                bool ok = n != 0 && i + n <= s.size();
                for (size_t k = 1; ok && k < n; ++k) {
                    const unsigned char t = static_cast<unsigned char>(s[i + k]);
                    ok = (t >> 6) == 2;
                    c = (c << 6) | (t & 0x3F);
                }
                if (ok && ((n == 2 && c < 0x80) || (n == 3 && c < 0x800) || (n == 4 && (c < 0x10000 || c > 0x10FFFF)) ||
                           (c >= 0xD800 && c <= 0xDFFF))) {
                    ok = false;
                }
                out = ok ? c : char32_t(0xFFFD);
                return ok ? n : 1;
            }

            // The characters decode_utf8 makes of s, more than `most` told
            // apart without counting on: a text of at most `most` bytes is
            // within it at once
            bool more_characters_than(std::string_view s, size_t most) noexcept {
                if (s.size() <= most) {
                    return false;
                }
                size_t n = 0;
                char32_t c;
                for (size_t i = 0; i < s.size(); ++n) {
                    if (n == most) {
                        return true;
                    }
                    i += utf8_step(s, i, c);
                }
                return false;
            }
        }

        std::u32string decode_utf8(std::string_view s) noexcept {
            std::u32string out;
            char32_t c;
            for (size_t i = 0; i < s.size();) {
                i += utf8_step(s, i, c);
                out += c;
            }
            return out;
        }

        int prompt_columns(std::string_view prompt, const function<int(char32_t)>& width) noexcept {
            std::string plain;
            for (size_t i = 0; i < prompt.size(); ++i) {
                if (prompt[i] == '\x1b' && i + 1 < prompt.size() && prompt[i + 1] == '[') {
                    i += 2;
                    while (i < prompt.size() && !(prompt[i] >= 0x40 && prompt[i] <= 0x7E)) {
                        ++i;
                    }
                    continue;
                }
                plain += prompt[i];
            }
            int n = 0;
            for (char32_t c : decode_utf8(plain)) {
                n += width ? width(c) : char_columns(c);
            }
            return n;
        }

        namespace {
            // The characters a column of the room shows at most (_refresh)
            constexpr size_t DrawnPerColumn = 4;

            // The bytes of n characters in UTF-8. NEON: each lane counts the
            // thresholds its characters pass, 16 characters a round (2.8x the
            // loop's speed on a line of 64 K, 2026-10-16; x86 keeps the loop
            // until its SSE2 form is measured on the Linux machine)
            size_t utf8_bytes(const char32_t* p, size_t n) noexcept {
                size_t i = 0;
                size_t bytes = 0;
#if defined(SGCL_LINE_EDITOR_NEON)
                if (n >= 16) {
                    const uint32_t* q = reinterpret_cast<const uint32_t*>(p);
                    const uint32x4_t one = vdupq_n_u32(0x7F), two = vdupq_n_u32(0x7FF), three = vdupq_n_u32(0xFFFF);
                    uint32x4_t low = vdupq_n_u32(0), high = vdupq_n_u32(0);   // at most 3 a character: a lane never wraps below 2^30 characters
                    for (; i + 16 <= n; i += 16) {
                        const uint32x4_t v0 = vld1q_u32(q + i), v1 = vld1q_u32(q + i + 4), v2 = vld1q_u32(q + i + 8), v3 = vld1q_u32(q + i + 12);
                        const uint32x4_t m0 = vaddq_u32(vaddq_u32(vcgtq_u32(v0, one), vcgtq_u32(v0, two)), vcgtq_u32(v0, three));
                        const uint32x4_t m1 = vaddq_u32(vaddq_u32(vcgtq_u32(v1, one), vcgtq_u32(v1, two)), vcgtq_u32(v1, three));
                        const uint32x4_t m2 = vaddq_u32(vaddq_u32(vcgtq_u32(v2, one), vcgtq_u32(v2, two)), vcgtq_u32(v2, three));
                        const uint32x4_t m3 = vaddq_u32(vaddq_u32(vcgtq_u32(v3, one), vcgtq_u32(v3, two)), vcgtq_u32(v3, three));
                        low = vsubq_u32(low, vaddq_u32(m0, m1));   // a mask is -1 a threshold passed
                        high = vsubq_u32(high, vaddq_u32(m2, m3));
                    }
                    bytes = i + vaddvq_u32(vaddq_u32(low, high));
                }
#endif
                for (; i < n; ++i) {
                    bytes += p[i] < 0x80 ? 1 : p[i] < 0x800 ? 2 : p[i] < 0x10000 ? 3 : 4;
                }
                return bytes;
            }

            char* encode_one(char* d, char32_t c) noexcept {
                if (c < 0x80) {
                    *d++ = char(c);
                } else if (c < 0x800) {
                    *d++ = char(0xC0 | (c >> 6));
                    *d++ = char(0x80 | (c & 0x3F));
                } else if (c < 0x10000) {
                    *d++ = char(0xE0 | (c >> 12));
                    *d++ = char(0x80 | ((c >> 6) & 0x3F));
                    *d++ = char(0x80 | (c & 0x3F));
                } else {
                    *d++ = char(0xF0 | (c >> 18));
                    *d++ = char(0x80 | ((c >> 12) & 0x3F));
                    *d++ = char(0x80 | ((c >> 6) & 0x3F));
                    *d++ = char(0x80 | (c & 0x3F));
                }
                return d;
            }

            // n characters written as UTF-8 at d (room made for them); the
            // end. NEON: 16 ASCII characters a round, narrowed to bytes; a
            // round that is not ASCII is written one by one with the 48
            // characters after it before the next try (ASCII 7x the loop's
            // speed, text with a character of two or three bytes in every
            // seven within 4 % of it, 2026-10-16)
            char* encode_utf8(char* d, const char32_t* p, size_t n) noexcept {
                size_t i = 0;
#if defined(SGCL_LINE_EDITOR_NEON)
                const uint32_t* q = reinterpret_cast<const uint32_t*>(p);
                while (i + 16 <= n) {
                    const uint32x4_t v0 = vld1q_u32(q + i), v1 = vld1q_u32(q + i + 4), v2 = vld1q_u32(q + i + 8), v3 = vld1q_u32(q + i + 12);
                    if (vmaxvq_u32(vorrq_u32(vorrq_u32(v0, v1), vorrq_u32(v2, v3))) < 0x80) {
                        const uint16x8_t h0 = vcombine_u16(vmovn_u32(v0), vmovn_u32(v1));
                        const uint16x8_t h1 = vcombine_u16(vmovn_u32(v2), vmovn_u32(v3));
                        vst1q_u8(reinterpret_cast<uint8_t*>(d), vcombine_u8(vmovn_u16(h0), vmovn_u16(h1)));
                        d += 16;
                        i += 16;
                    } else {
                        for (const size_t end = i + 64 < n ? i + 64 : n; i < end; ++i) {
                            d = encode_one(d, p[i]);
                        }
                    }
                }
#endif
                for (; i < n; ++i) {
                    d = encode_one(d, p[i]);
                }
                return d;
            }

            // n characters put into the UTF-8 text at its byte `at`: one
            // memmove of the tail (the string grows by doubling); the bytes
            size_t text_insert(std::string& text, size_t at, const char32_t* p, size_t n) noexcept {
                const size_t bytes = utf8_bytes(p, n);
                text.insert(at, bytes, '\0');
                encode_utf8(text.data() + at, p, n);
                return bytes;
            }

            // The byte character i of the line begins at in its UTF-8,
            // counted from the nearest of the start, the cursor and the end
            // (a move by a character or to an end costs O(1), by a word the
            // word's length)
            size_t byte_of(const std::u32string& line, const std::string& text, size_t cursor, size_t text_cursor, size_t i) noexcept {
                if (i <= cursor) {
                    return i < cursor - i ? utf8_bytes(line.data(), i) : text_cursor - utf8_bytes(line.data() + i, cursor - i);
                }
                return i - cursor <= line.size() - i ? text_cursor + utf8_bytes(line.data() + cursor, i - cursor)
                                                     : text.size() - utf8_bytes(line.data() + i, line.size() - i);
            }
        }

        auto LineEditing::feed(unsigned char b, std::string& out) noexcept -> Outcome {
            if (_paste) {
                return _paste_byte(b, out);
            }
            if (_escape.size()) {
                return _escape_byte(b, out);
            }
            if (_utf8_need) {
                if ((b & 0xC0) != 0x80) {   // the sequence broken: U+FFFD for it, and the byte is a key of its own
                    _utf8.clear();
                    _utf8_need = 0;
                    _insert(char32_t(0xFFFD), out);
                    return feed(b, out);
                }
                _utf8 += char(b);
                if (--_utf8_need == 0) {
                    _insert_text(_utf8, out);
                    _utf8.clear();
                }
                return Outcome::more;
            }
            if (b >= 0xC0 && b < 0xF8) {
                _utf8.assign(1, char(b));
                _utf8_need = b < 0xE0 ? 1 : b < 0xF0 ? 2 : 3;
                return Outcome::more;
            }
            const bool tab_again = _last_tab;
            _last_tab = false;
            switch (b) {
                case 0x01: return _move(0, out);
                case 0x02: return _move(_cursor ? _cursor - 1 : 0, out);
                case 0x03: out += "^C\r\n"; return Outcome::interrupted;
                case 0x04:
                    if (_line.empty()) {
                        out += "\r\n";
                        return Outcome::end;
                    }
                    return _delete_forward(1, out);
                case 0x05: return _move(_line.size(), out);
                case 0x06: return _move(_cursor < _line.size() ? _cursor + 1 : _cursor, out);
                case 0x08:
                case 0x7F: return _delete_back(1, out);
                case 0x09: return _tab(tab_again, out);
                case 0x0A:
                case 0x0D: return _enter(out);
                case 0x0B: return _cut(_cursor, _line.size(), out);
                case 0x0C: out += "\x1b[H\x1b[2J"; _refresh(out); return Outcome::more;
                case 0x0E: return _history_move(+1, out);
                case 0x10: return _history_move(-1, out);
                case 0x14: return _transpose(out);
                case 0x15: return _cut(0, _cursor, out);
                case 0x17: return _cut(_word_left(), _cursor, out);
                case 0x19: return _yank(out);
                case 0x1B: _escape.assign(1, '\x1b'); return Outcome::more;
                default:
                    if (b >= 0x20 && b < 0x80) {
                        _insert(char32_t(b), out);
                    } else if (b >= 0x80) {
                        _insert(char32_t(0xFFFD), out);   // a continuation byte alone
                    }
                    return Outcome::more;
            }
        }

        auto LineEditing::line() const noexcept -> std::string {
            std::string out;
            for (char32_t c : _line) {
                append_utf8(out, c);
            }
            return out;
        }

        auto LineEditing::_escape_byte(unsigned char b, std::string& out) noexcept -> Outcome {
            _escape += char(b);
            const std::string& e = _escape;
            if (e.size() == 2) {
                if (b == '[' || b == 'O') {
                    return Outcome::more;
                }
                _escape.clear();
                switch (b) {   // Alt and a key
                    case 'b': case 'B': return _move(_word_left(), out);
                    case 'f': case 'F': return _move(_word_right(), out);
                    case 'd': case 'D': return _cut(_cursor, _word_right(), out);
                    case 0x7F: case 0x08: return _cut(_word_left(), _cursor, out);
                    default: return Outcome::more;
                }
            }
            if (e.size() > 32) {   // no sequence of a terminal is that long: dropped
                _escape.clear();
                return Outcome::more;
            }
            if (!(b >= 0x40 && b <= 0x7E)) {
                return Outcome::more;   // a parameter byte
            }
            std::string seq = _escape.substr(1);
            _escape.clear();
            auto params = std::string_view(seq).substr(1, seq.size() - 2);
            const char final = seq.back();
            if (seq[0] == 'O') {
                switch (final) {
                    case 'H': return _move(0, out);
                    case 'F': return _move(_line.size(), out);
                    case 'A': return _history_move(-1, out);
                    case 'B': return _history_move(+1, out);
                    case 'C': return _move(_cursor < _line.size() ? _cursor + 1 : _cursor, out);
                    case 'D': return _move(_cursor ? _cursor - 1 : 0, out);
                    default: return Outcome::more;
                }
            }
            const bool word = params == "1;5" || params == "1;3" || params == "5" || params == "1;9";
            switch (final) {
                case 'A': return _history_move(-1, out);
                case 'B': return _history_move(+1, out);
                case 'C': return _move(word ? _word_right() : (_cursor < _line.size() ? _cursor + 1 : _cursor), out);
                case 'D': return _move(word ? _word_left() : (_cursor ? _cursor - 1 : 0), out);
                case 'H': return _move(0, out);
                case 'F': return _move(_line.size(), out);
                case '~':
                    if (params == "1" || params == "7") {
                        return _move(0, out);
                    }
                    if (params == "4" || params == "8") {
                        return _move(_line.size(), out);
                    }
                    if (params == "3") {
                        return _delete_forward(1, out);
                    }
                    if (params == "200") {
                        _paste = true;
                        _paste_end.clear();
                    }
                    return Outcome::more;
                default: return Outcome::more;
            }
        }

        auto LineEditing::_paste_byte(unsigned char b, std::string& out) noexcept -> Outcome {
            static constexpr std::string_view End = "\x1b[201~";
            if (b == static_cast<unsigned char>(End[_paste_end.size()])) {
                _paste_end += char(b);
                if (_paste_end.size() == End.size()) {
                    _paste = false;
                    _paste_end.clear();
                    _flush_paste(out);
                }
                return Outcome::more;
            }
            if (!_paste_end.empty()) {   // not the end after all: what was held is text, within the bound
                std::string held = std::move(_paste_end);
                _paste_end.clear();
                for (char c : held) {
                    if (c != '\x1b') {
                        _paste_keep(c, out);
                    }
                }
                if (b == static_cast<unsigned char>(End[0])) {
                    _paste_end += char(b);
                    return Outcome::more;
                }
            }
            if (b == '\r' || b == '\n') {
                _flush_paste(out);
                return _enter(out);
            }
            if ((b < 0x20 && b != '\t') || b == 0x7F) {   // a control of the paste is dropped, not drawn
                return Outcome::more;
            }
            _paste_keep(char(b), out);
            return Outcome::more;
        }

        void LineEditing::_paste_keep(char c, std::string& out) noexcept {
            if (_paste_text.size() >= MaxPaste) {
                if (!_paste_full) {
                    _paste_full = true;
                    out += '\a';
                }
                return;
            }
            _paste_text += c;
        }

        void LineEditing::_flush_paste(std::string& out) noexcept {
            if (!_paste_text.empty()) {
                _insert_text(_paste_text, out);
                _paste_text.clear();
            }
            _paste_full = false;
        }

        bool LineEditing::_room(size_t n, std::string& out) const noexcept {
            if (_line.size() + n > MaxLine) {
                out += '\a';
                return false;
            }
            return true;
        }

        void LineEditing::_insert_text(std::string_view text, std::string& out) noexcept {
            std::u32string cs = decode_utf8(text);
            if (!_room(cs.size(), out)) {
                return;
            }
            _line.insert(_cursor, cs);
            if (_keep_text) {
                _text_cursor += text_insert(_text, _text_cursor, cs.data(), cs.size());
            }
            _cursor += cs.size();
            _refresh(out);
        }

        void LineEditing::_insert(char32_t c, std::string& out) noexcept {
            if (!_room(1, out)) {
                return;
            }
            _line.insert(_line.begin() + std::ptrdiff_t(_cursor), c);
            if (_keep_text) {
                _text_cursor += text_insert(_text, _text_cursor, &c, 1);
            }
            ++_cursor;
            _refresh(out);
        }

        auto LineEditing::_delete_back(size_t n, std::string& out) noexcept -> Outcome {
            n = n > _cursor ? _cursor : n;
            if (_keep_text) {
                const size_t bytes = utf8_bytes(_line.data() + _cursor - n, n);
                _text.erase(_text_cursor - bytes, bytes);
                _text_cursor -= bytes;
            }
            _line.erase(_cursor - n, n);
            _cursor -= n;
            _refresh(out);
            return Outcome::more;
        }

        auto LineEditing::_delete_forward(size_t n, std::string& out) noexcept -> Outcome {
            n = _cursor + n > _line.size() ? _line.size() - _cursor : n;
            if (_keep_text) {
                _text.erase(_text_cursor, utf8_bytes(_line.data() + _cursor, n));
            }
            _line.erase(_cursor, n);
            _refresh(out);
            return Outcome::more;
        }

        auto LineEditing::_cut(size_t from, size_t to, std::string& out) noexcept -> Outcome {
            if (from > to) {
                std::swap(from, to);
            }
            to = to > _line.size() ? _line.size() : to;
            from = from > to ? to : from;
            if (_keep_text) {
                const size_t at = byte_of(_line, _text, _cursor, _text_cursor, from);
                _text.erase(at, byte_of(_line, _text, _cursor, _text_cursor, to) - at);
                _text_cursor = at;
            }
            if (to > from) {
                _killed = _line.substr(from, to - from);
                _line.erase(from, to - from);
            }
            _cursor = from;
            _refresh(out);
            return Outcome::more;
        }

        auto LineEditing::_yank(std::string& out) noexcept -> Outcome {
            if (!_room(_killed.size(), out)) {
                return Outcome::more;
            }
            _line.insert(_cursor, _killed);
            if (_keep_text) {
                _text_cursor += text_insert(_text, _text_cursor, _killed.data(), _killed.size());
            }
            _cursor += _killed.size();
            _refresh(out);
            return Outcome::more;
        }

        auto LineEditing::_transpose(std::string& out) noexcept -> Outcome {
            if (_line.size() >= 2 && _cursor > 0) {
                size_t at = _cursor == _line.size() ? _cursor - 1 : _cursor;
                const size_t first = _keep_text ? byte_of(_line, _text, _cursor, _text_cursor, at - 1) : 0;
                std::swap(_line[at - 1], _line[at]);
                if (_keep_text) {   // the two characters' bytes written again in their new order, as long as before
                    _text_cursor = size_t(encode_utf8(_text.data() + first, _line.data() + at - 1, 2) - _text.data());
                }
                _cursor = at + 1;
            }
            _refresh(out);
            return Outcome::more;
        }

        size_t LineEditing::_word_left() const noexcept {
            size_t i = _cursor;
            while (i > 0 && !_word_char(_line[i - 1])) {
                --i;
            }
            while (i > 0 && _word_char(_line[i - 1])) {
                --i;
            }
            return i;
        }

        size_t LineEditing::_word_right() const noexcept {
            size_t i = _cursor;
            while (i < _line.size() && !_word_char(_line[i])) {
                ++i;
            }
            while (i < _line.size() && _word_char(_line[i])) {
                ++i;
            }
            return i;
        }

        auto LineEditing::_history_move(int step, std::string& out) noexcept -> Outcome {
            if (!_history || _history->empty()) {
                return Outcome::more;
            }
            const size_t n = _history->size();
            if (step < 0 && _history_at == 0) {
                return Outcome::more;
            }
            if (step > 0 && _history_at >= n) {
                return Outcome::more;
            }
            if (_history_at == n) {
                _draft = _line;   // the line being written kept below the history
            }
            _history_at = step < 0 ? _history_at - 1 : _history_at + 1;
            _line = _history_at == n ? _draft : decode_utf8((*_history)[_history_at].as_string_view());
            if (_keep_text) {   // the whole line is new: its UTF-8 written again, the buffer's room kept
                _text.resize(utf8_bytes(_line.data(), _line.size()));
                encode_utf8(_text.data(), _line.data(), _line.size());
                _text_cursor = _text.size();
            }
            _cursor = _line.size();
            _refresh(out);
            return Outcome::more;
        }

        auto LineEditing::_tab(bool again, std::string& out) noexcept -> Outcome {
            if (!_keep_text || !*_complete) {
                return Outcome::more;
            }
            // the line as UTF-8, kept through every edit, given as it is:
            // no copy, no allocation of the editor's
            const size_t before = _text_cursor;
            vector<string> found = (*_complete)(string_view(_text), before);
            if (found.empty()) {
                out += '\a';
                return Outcome::more;
            }
            std::string common(found[0].as_string_view());
            for (const string& f : found) {
                size_t k = 0;
                std::string_view v = f.as_string_view();
                while (k < common.size() && k < v.size() && common[k] == v[k]) {
                    ++k;
                }
                common.resize(k);
            }
            // whole characters only: a common beginning cut inside one is cut before it
            while (!common.empty() && (static_cast<unsigned char>(common.back()) & 0xC0) == 0x80) {
                common.pop_back();
            }
            if (!common.empty() && static_cast<unsigned char>(common.back()) >= 0xC0) {
                common.pop_back();
            }
            if (found.size() == 1) {
                common = std::string(found[0].as_string_view());
            }
            if (common.size() > before || found.size() == 1) {
                std::u32string replaced = decode_utf8(common);
                // the text before the cursor replaced: the line stays within
                // MaxLine, as every key keeps it, or a bell and no change
                if (replaced.size() > _cursor && !_room(replaced.size() - _cursor, out)) {
                    return Outcome::more;
                }
                _line.replace(0, _cursor, replaced);
                const size_t bytes = utf8_bytes(replaced.data(), replaced.size());   // common's own when it is UTF-8
                _text.replace(0, _text_cursor, bytes, '\0');
                _text_cursor = size_t(encode_utf8(_text.data(), replaced.data(), replaced.size()) - _text.data());
                _cursor = replaced.size();
                _refresh(out);
                _last_tab = found.size() > 1;
                return Outcome::more;
            }
            if (!again) {
                out += '\a';
                _last_tab = true;
                return Outcome::more;
            }
            out += "\r\n";
            for (size_t i = 0; i < found.size(); ++i) {   // a candidate's controls escaped, as the line's are
                sgcl::detail::append_escaped_controls(out, found[i].as_string_view());
                out += i + 1 < found.size() ? "  " : "\r\n";
            }
            _refresh(out);
            return Outcome::more;
        }

        auto LineEditing::_enter(std::string& out) noexcept -> Outcome {
            _cursor = _line.size();
            _text_cursor = _text.size();
            _refresh(out);
            out += "\r\n";
            return Outcome::line;
        }

        int LineEditing::_columns_of(char32_t c) const noexcept {
            if (c == '\t') {
                return 1;   // shown as a space
            }
            if (_escaped(c)) {
                return 4 * _utf8_length(c);   // \xHH a byte
            }
            return *_width ? (*_width)(c) : char_columns(c);
        }

        void LineEditing::_refresh(std::string& out) noexcept {
            const int room = _columns - _prompt_columns - 1 > 1 ? _columns - _prompt_columns - 1 : 1;
            // The characters in view: as many columns as the room, and at
            // most DrawnPerColumn characters a column of it, so that a run
            // of characters of no width (combining marks, joiners) costs a
            // key no more than the room does: the walk back and the drawing
            // stop there as they stop at the room's columns (before, a line
            // of 16 000 combining marks walked and drew all of them at every
            // key; IoLineEditor_Tests.AKeyCostsTheRoomNotTheLine). Four
            // holds what one column shows of text: a letter and its marks,
            // an emoji's joined sequence (the family's seven characters in
            // two columns) or tag sequence; a longer pile of marks is drawn
            // in part, the line keeping all of it
            const size_t most = size_t(room) * DrawnPerColumn;
            if (_offset > _cursor) {
                _offset = _cursor;
            }
            // the cursor in view: the offset moved up to the first
            // character from which the text to the cursor fits, found
            // walking back from the cursor (one pass, never more than the room)
            int before = 0;
            size_t fits = _cursor;
            while (fits > _offset && _cursor - fits < most) {
                const int w = _columns_of(_line[fits - 1]);
                if (before + w > room) {
                    break;
                }
                before += w;
                --fits;
            }
            if (fits > _offset) {
                _offset = fits;
            }
            out += '\r';
            out += _prompt;
            const auto draw = [&out](char32_t c) {
                if (c == '\t') {
                    out += ' ';
                } else if (_escaped(c)) {
                    std::string bytes;
                    append_utf8(bytes, c);
                    sgcl::detail::append_escaped_controls(out, bytes);
                } else {
                    append_utf8(out, c);
                }
            };
            // the text up to the cursor, measured by the walk back (its
            // columns `before`, within the room and the characters' most),
            // drawn as it is; the text after it while it fits
            size_t i = _offset;
            for (; i < _cursor; ++i) {
                draw(_line[i]);
            }
            int used = before;
            for (const size_t end = _line.size() - _offset > most ? _offset + most : _line.size(); i < end; ++i) {
                const int w = _columns_of(_line[i]);
                if (used + w > room) {
                    break;
                }
                used += w;
                draw(_line[i]);
            }
            out += "\x1b[K\r";
            const int at = _prompt_columns + before;
            if (at > 0) {
                out += "\x1b[";
                out += std::to_string(at);
                out += 'C';
            }
        }
    }

    line_editor::line_editor(const line_editor_options& options) noexcept
    : _state(make_tracked<detail::LineEditorState>()) {
        _state->in = io::reader(io::stdin.file());
        _state->out = io::writer(io::stdout.file());
        _state->terminal = 0;
        _state->options = options;
    }

    line_editor::line_editor(const io::reader& in, const io::writer& out, int columns, const line_editor_options& options)
    : _state(((void)detail::kept(in, "io::line_editor", "reader"), (void)detail::kept(out, "io::line_editor", "writer"), make_tracked<detail::LineEditorState>())) {   // an empty in or out refused before the state is made (DESIGN 782)
        _state->in = in;
        _state->out = out;
        _state->columns = columns;
        _state->options = options;
    }

    auto line_editor::history() const noexcept -> const vector<string>& {
        return _state->history;
    }

    void line_editor::add_history(const string& line) {
        if (detail::more_characters_than(line.as_string_view(), detail::LineEditing::MaxLine)) [[unlikely]] {
            throw std::invalid_argument("sgcl::io::line_editor::add_history: an entry longer than the longest line, 65536 characters");
        }
        _keep_history(line);
    }

    void line_editor::_keep_history(const string& line) noexcept {
        auto& h = _state->history;
        if (line.empty() || (!h.empty() && h.back() == line)) {
            return;
        }
        h.push_back(line);
        const size_t limit = _state->options.history_size;
        if (h.size() > limit) {
            h.erase(h.begin(), h.begin() + std::ptrdiff_t(h.size() - limit));
        }
    }

    void line_editor::clear_history() noexcept {
        _state->history.clear();
    }

    void line_editor::set_columns(int columns) noexcept {
        _state->columns = columns;
    }

    int line_editor::columns() const noexcept {
        const int c = _state->columns;
        return c < 2 ? 2 : c;   // as the drawing takes them (LineEditing)
    }

    auto line_editor::_block_read(std::string_view prompt) -> expected<optional<string>, error> {
        auto& s = *_state;
        optional<terminal_mode> raw;
        if (s.terminal >= 0) {
            if (!is_terminal(s.terminal)) {
                return _plain_line(prompt);
            }
            auto m = make_raw(s.terminal);
            if (!m) {
                return detail::fail(m);
            }
            raw.emplace(std::move(*m));
            if (auto size = get_terminal_size(1)) {
                s.columns = size->columns;
            }
        }
        detail::LineEditing editing(prompt, s.columns, &s.history, &s.options.complete, &s.options.width);
        std::string screen = "\x1b[?2004h" + editing.start();
        for (;;) {
            if (!screen.empty()) {
                if (auto w = s.out.write(string_view(screen)); !w) {
                    return detail::fail(w);
                }
                screen.clear();
            }
            if (s.pending.empty()) {
                byte buffer[256];
                auto n = s.in.read(span<byte>(buffer, sizeof buffer));
                if (!n) {
                    return detail::fail(n);
                }
                if (*n == 0) {
                    (void)_write("\x1b[?2004l\r\n");
                    return optional<string>();
                }
                s.pending.assign(reinterpret_cast<const char*>(buffer), *n);
            }
            size_t used = 0;
            auto outcome = detail::LineEditing::Outcome::more;
            while (used < s.pending.size() && outcome == detail::LineEditing::Outcome::more) {
                outcome = editing.feed(static_cast<unsigned char>(s.pending[used++]), screen);
            }
            s.pending.erase(0, used);
            if (outcome != detail::LineEditing::Outcome::more) {
                screen += "\x1b[?2004l";
                (void)_write(screen);
                return _finish(editing, outcome);
            }
        }
    }

    auto line_editor::_co_read(io::line_editor self, string prompt) noexcept -> async::task<expected<optional<string>, error>> {
        auto& s = *self._state;
        if (s.terminal >= 0) {
            // the program's terminal: its modes are the thread's to set,
            // and its reads wait on the blocking pool as stdin's do
            co_return co_await async::spawn_blocking([self, prompt]() mutable { return self._block_read(prompt); });
        }
        detail::LineEditing editing(prompt.as_string_view(), s.columns, &s.history, &s.options.complete, &s.options.width);
        std::string screen = "\x1b[?2004h" + editing.start();
        vector<byte> buffer(256);
        for (;;) {
            if (!screen.empty()) {
                string text(screen);
                screen.clear();
                if (auto w = co_await s.out.async_write(slice<const byte>(text)); !w) {
                    co_return detail::fail(w);
                }
            }
            if (s.pending.empty()) {
                auto n = co_await s.in.async_read(buffer);
                if (!n) {
                    co_return detail::fail(n);
                }
                if (*n == 0) {
                    (void)co_await s.out.async_write(slice<const byte>(string("\x1b[?2004l\r\n")));
                    co_return optional<string>();
                }
                s.pending.assign(reinterpret_cast<const char*>(buffer.data()), *n);
            }
            size_t used = 0;
            auto outcome = detail::LineEditing::Outcome::more;
            while (used < s.pending.size() && outcome == detail::LineEditing::Outcome::more) {
                outcome = editing.feed(static_cast<unsigned char>(s.pending[used++]), screen);
            }
            s.pending.erase(0, used);
            if (outcome != detail::LineEditing::Outcome::more) {
                screen += "\x1b[?2004l";
                (void)co_await s.out.async_write(slice<const byte>(string(screen)));
                co_return self._finish(editing, outcome);
            }
        }
    }

    auto line_editor::_finish(const detail::LineEditing& editing, detail::LineEditing::Outcome outcome) noexcept -> expected<optional<string>, error> {
        using O = detail::LineEditing::Outcome;
        if (outcome == O::end) {
            return optional<string>();
        }
        if (outcome == O::interrupted) {
            return detail::fail(error(std::make_error_code(std::errc::interrupted), "read_line"));
        }
        string line(editing.line());
        _keep_history(line);   // within MaxLine: every key and a completion keep the line so
        return optional<string>(line);
    }

    auto line_editor::_write(const std::string& text) -> expected<size_t, error> {
        return _state->out.write(string_view(text));
    }

    auto line_editor::_plain_line(std::string_view prompt) -> expected<optional<string>, error> {
        auto& s = *_state;
        if (!prompt.empty()) {
            if (auto w = s.out.write(prompt); !w) {
                return detail::fail(w);
            }
        }
        std::string line;
        for (;;) {
            size_t nl = s.pending.find('\n');
            if (nl != std::string::npos) {
                line = s.pending.substr(0, nl);
                s.pending.erase(0, nl + 1);
                if (!line.empty() && line.back() == '\r') {
                    line.pop_back();
                }
                return optional<string>(string(line));
            }
            byte buffer[4096];
            auto n = s.in.read(span<byte>(buffer, sizeof buffer));
            if (!n) {
                return detail::fail(n);
            }
            if (*n == 0) {
                if (s.pending.empty()) {
                    return optional<string>();
                }
                line = std::move(s.pending);
                s.pending.clear();
                return optional<string>(string(line));
            }
            s.pending.append(reinterpret_cast<const char*>(buffer), *n);
        }
    }
}

namespace sgcl::inline v1::io {
    namespace detail {
        LineEditing::LineEditing(std::string_view prompt, int columns, const vector<string>* history,
                    const function<vector<string>(string_view, size_t)>* complete, const function<int(char32_t)>* width) noexcept
        : _prompt(prompt), _columns(columns < 2 ? 2 : columns), _history(history), _complete(complete), _width(width),
          _keep_text(complete && *complete) {
            _prompt_columns = prompt_columns(prompt, *width);
            _history_at = history ? history->size() : 0;
        }

        auto LineEditing::start() noexcept -> std::string {
            std::string out;
            _refresh(out);
            return out;
        }

        auto LineEditing::_move(size_t to, std::string& out) noexcept -> Outcome {
            to = to > _line.size() ? _line.size() : to;
            if (_keep_text) {
                _text_cursor = byte_of(_line, _text, _cursor, _text_cursor, to);
            }
            _cursor = to;
            _refresh(out);
            return Outcome::more;
        }
    }
}

namespace sgcl::inline v1::io {
    auto line_editor::read_line(string_view prompt) -> expected<optional<string>, error> {
        return _block_read(prompt);
    }

    auto line_editor::async_read_line(const string& prompt) noexcept -> async::task<expected<optional<string>, error>> {
        return _co_read(*this, prompt);
    }
}
