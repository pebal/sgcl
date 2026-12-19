//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/txt/segment.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/family.h>
#include <sgcl/core/string.h>
#include <sgcl/core/utf8.h>
#include <sgcl/core/vector.h>
#include <sgcl/txt/detail/dictionary.h>
#include <sgcl/txt/detail/segment_tables.h>
#include <sgcl/txt/properties.h>
#include <sgcl/txt/segment.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace sgcl::inline v1::txt {
    namespace detail {
        bool is_word_segment(std::string_view s) noexcept {
            for (size_t i = 0; i < s.size();) {
                auto [c, width] = utf8::decode(s, i);
                if (is_alnum_fn(c)) {
                    return true;
                }
                i += width;
            }
            return false;
        }
    }
}

namespace sgcl::inline v1::txt {
    void line_breaks::iterator::_scan() noexcept {
        auto v = _text.as_string_view();
        size_t i = _pos;
        if (i >= v.size()) {
            _end = i;
            return;
        }
        // The first code point of a piece is taken without a
        // question: the break that ended the piece before it has
        // already been answered, and a piece is never empty
        _dictionary_enter(v, i);
        detail::line_advance(_state, v, i);
        i = detail::lb_read(v, i).next;
        while (i < v.size()) {
            // inside a run of a script a dictionary cuts (LB1): a line
            // breaks where its words do and nowhere else
            if (_dict) {
                char32_t c = utf8::decode(v, i).first;
                if (detail::dictionary_slot(c) == _dict->slot
                    && detail::dictionary_slot(_state.p_char) == _dict->slot) {
                    if (i >= _dict_next) {
                        break;
                    }
                    detail::line_advance(_state, v, i);
                    i = detail::lb_read(v, i).next;
                    continue;
                }
            }
            if (detail::line_breaks_before(_state, v, i)) {
                break;
            }
            if (detail::lb_plain_letter(_state, v, i)) {
                // a run of Latin letters: the state it leaves is
                // the state it found, so the rules are asked once
                // for the run rather than once for a letter
                do {
                    _state.pp = detail::Lb::al;
                    _state.pp_char = _state.p_char;
                    _state.p_char = char32_t(uint8_t(v[i]));
                    _state.p_raw = detail::Lb::al;
                    _state.sot_before_p = false;
                    ++i;
                } while (detail::ascii_letter(v, i));
                continue;
            }
            _dictionary_enter(v, i);
            detail::line_advance(_state, v, i);
            i = detail::lb_read(v, i).next;
        }
        _end = i;
    }

    void line_breaks::iterator::_dictionary_enter(std::string_view v, size_t at) noexcept {
        if (uint8_t(v[at]) < 0xE0) {
            _dict = nullptr;          // below U+0800: no script with a dictionary
            return;
        }
        char32_t c = utf8::decode(v, at).first;
        if ((c == 0x200C || c == 0x200D) && _dict) {
            return;                   // a joiner inside a word of Khmer or Burmese: the word goes on
        }
        auto* d = detail::dictionary_of(c);
        // Chinese and Japanese break a line between any two ideographs or
        // kana already (UAX #14): their dictionary cuts words, not lines
        if (!d || d->slot == detail::DictCjk) {
            _dict = nullptr;
            return;
        }
        bool inside = d == _dict && detail::dictionary_slot(_state.p_char) == d->slot && !_state.sot && at < _dict_next;
        if (!inside) {
            _dict = d;
            _dict_next = detail::dictionary_word_end(*d, v, at);
        }
    }

    auto line_breaks::count() const noexcept -> size_type {
        size_t n = 0;
        for (auto it = begin(); it != end(); ++it) {
            ++n;
        }
        return n;
    }

    vector<string_slice> wrap(const string& text, size_t width) noexcept {
        return wrap(text.as_slice(), width);
    }

    vector<string_slice> wrap(const string_slice& text, size_t width) noexcept {
        vector<string_slice> out;
        auto v = text.as_string_view();
        size_t start = 0;     // the first byte of the line being built
        size_t end = 0;       // past its last non-space byte
        size_t used = 0;      // the columns of [start, end)
        size_t gap = 0;       // the columns of the spaces waiting after it
        bool building = false;
        for (auto it = line_breaks(text).begin(); it != line_breaks(text).end(); ++it) {
            size_t from = it.pos();
            size_t to = from + it.size();
            size_t content = to;
            bool hard = false;
            while (content > from) {
                auto [c, n] = utf8::decode_last(v, content);
                auto k = detail::lb_of(c);
                if (k == detail::Lb::bk || k == detail::Lb::cr || k == detail::Lb::lf || k == detail::Lb::nl) {
                    hard = true;
                } else if (k != detail::Lb::sp) {
                    break;
                }
                content -= n;
            }
            size_t w = columns(text.subslice(from, content - from));
            if (building && used + gap + w > width) {
                out.push_back(text.subslice(start, end - start));
                start = from;
                used = w;
            } else {
                used += gap + w;
                if (!building) {
                    start = from;
                    used = w;
                }
            }
            end = content;
            building = true;
            gap = columns(text.subslice(content, to - content));
            if (hard) {
                out.push_back(text.subslice(start, end - start));
                start = to;
                end = to;
                used = 0;
                gap = 0;
                building = false;
            }
        }
        if (building) {
            out.push_back(text.subslice(start, end - start));
        }
        return out;
    }

    string truncate(const string& text, size_t width, const string& ellipsis) {
        if (columns(text) <= width) {
            return text;
        }
        // The bytes of the longest start of whole graphemes that takes at
        // most `room` columns
        auto fitting = [](const string& t, size_t room) {
            size_t used = 0;
            size_t cut = 0;
            for (auto g : graphemes(t)) {
                size_t w = columns(g);
                if (used + w > room) {
                    break;
                }
                used += w;
                cut += g.size();
            }
            return cut;
        };
        size_t mark = columns(ellipsis);
        if (mark > width) {
            return ellipsis.substr(0, fitting(ellipsis, width));
        }
        return text.substr(0, fitting(text, width - mark)) + ellipsis;
    }

    namespace {
        // The start of the code point the byte at pos belongs to, as the
        // decoder reads the text from any earlier start: an ASCII byte and
        // a lead byte always begin one (no sequence takes them in), so a
        // lead within three bytes back whose sequence reaches past pos is
        // it, and pos is its own otherwise
        size_t point_start(std::string_view v, size_t pos) noexcept {
            for (size_t k = 1; k <= 3 && k <= pos; ++k) {
                const uint8_t b = uint8_t(v[pos - k]);
                if ((b & 0xC0) == 0x80) {
                    continue;
                }
                if (b < 0x80) {
                    return pos;
                }
                return pos - k + utf8::decode(v, pos - k).second > pos ? pos - k : pos;
            }
            return pos;
        }

        // Whether a boundary falls between a and b whatever stands before a:
        // the rules up to GB9b decide it from the two alone, and the three
        // that look further back (GB9c, GB11, GB12/13) cannot hold
        bool certain_break(char32_t a, char32_t b) noexcept {
            using detail::Gcb;
            using detail::Incb;
            const auto x = detail::gcb_of(a), y = detail::gcb_of(b);
            if (x == Gcb::cr && y == Gcb::lf) {
                return false;
            }
            if (x == Gcb::control || x == Gcb::cr || x == Gcb::lf || y == Gcb::control || y == Gcb::cr || y == Gcb::lf) {
                return true;
            }
            if ((x == Gcb::l && (y == Gcb::l || y == Gcb::v || y == Gcb::lv || y == Gcb::lvt))
                || ((x == Gcb::lv || x == Gcb::v) && (y == Gcb::v || y == Gcb::t)) || ((x == Gcb::lvt || x == Gcb::t) && y == Gcb::t)
                || y == Gcb::extend || y == Gcb::zwj || y == Gcb::spacing_mark || x == Gcb::prepend) {
                return false;
            }
            const auto ia = detail::incb_of(a);
            if (detail::incb_of(b) == Incb::consonant && (ia == Incb::linker || ia == Incb::extend)) {
                return false;   // GB9c may join them
            }
            if (x == Gcb::zwj && detail::is_emoji_fn(b)) {
                return false;   // GB11 may
            }
            if (x == Gcb::regional_indicator && y == Gcb::regional_indicator) {
                return false;   // GB12/13: the pairs counted from the run's start
            }
            return true;
        }
    }

    // The boundaries are found from the nearest place before pos where one
    // is certain whatever came before (close-txt: from the start of the
    // text, a walk of grapheme_next over a text was quadratic, 124 s over
    // 196 KB): for text of practice the code point before pos, for a long
    // cluster or a run of regional indicators the start of it
    size_t grapheme_start(string_view text, size_t pos) noexcept {
        auto v = text;
        if (pos >= v.size()) {
            return v.size();
        }
        size_t p = point_start(v, pos);
        while (p > 0) {
            const size_t q = point_start(v, p - 1);
            if (certain_break(utf8::decode(v, q).first, utf8::decode(v, p).first)) {
                break;
            }
            p = q;
        }
        size_t start = p;
        while (start < pos) {
            size_t next = detail::cluster_end(v, start);
            if (next > pos) {
                break;
            }
            start = next;
        }
        return start;
    }

    size_t grapheme_prev(string_view text, size_t pos) noexcept {
        pos = std::min(pos, text.size());
        return pos == 0 ? 0 : grapheme_start(text, pos - 1);
    }
}
