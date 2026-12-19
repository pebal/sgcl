//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/txt/html_text.h (DESIGN 615)
#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/txt/html.h>
#include <sgcl/txt/html_text.h>
#include <sgcl/txt/properties.h>
#include <sgcl/txt/segment.h>
#include <sgcl/txt/tab_writer.h>
#include <sgcl/core/detail/keyed_hash.h>
#include <src/core/detail/text_simd.h>
#include <src/txt/detail/string_out.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

// The text's runs of white space and of words sixteen bytes at a time
// (src/core/detail/text_simd.h), or byte by byte: one switch, the scalar
// form kept beside the vector one for the A/B (ab-pairs.md, c1-g2-fix2)
#if !defined(SGCL_HTML_TEXT_SIMD)
#if defined(SGCL_TEXT_SIMD)
#define SGCL_HTML_TEXT_SIMD 1
#else
#define SGCL_HTML_TEXT_SIMD 0
#endif
#endif

namespace sgcl::inline v1::txt {
    namespace detail {
        namespace {
            // What an element is to the writer
            enum class TextKind : uint8_t {
                inline_, skip, block, heading, list, item, quote, pre, table, row, cell, br, hr, link, image, term,
                definition,
            };

            bool ascii_space(char c) noexcept {
                return c == ' ' || c == '\t' || c == '\n' || c == '\f' || c == '\r';
            }

            bool same_ci(std::string_view a, std::string_view b) noexcept {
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

            TextKind kind_of(std::string_view name) noexcept {
                static constexpr std::string_view skipped[] = {"head", "script", "style", "template", "noscript",
                                                               "select", "title"};
                for (auto s : skipped) {
                    if (name == s) {
                        return TextKind::skip;
                    }
                }
                if (name.size() == 2 && name[0] == 'h' && name[1] >= '1' && name[1] <= '6') {
                    return TextKind::heading;
                }
                if (name == "ul" || name == "ol" || name == "menu") {
                    return TextKind::list;
                }
                if (name == "li") {
                    return TextKind::item;
                }
                if (name == "blockquote") {
                    return TextKind::quote;
                }
                if (name == "pre" || name == "listing" || name == "xmp" || name == "plaintext") {
                    return TextKind::pre;
                }
                if (name == "table") {
                    return TextKind::table;
                }
                if (name == "tr") {
                    return TextKind::row;
                }
                if (name == "td" || name == "th") {
                    return TextKind::cell;
                }
                if (name == "br") {
                    return TextKind::br;
                }
                if (name == "hr") {
                    return TextKind::hr;
                }
                if (name == "a") {
                    return TextKind::link;
                }
                if (name == "img") {
                    return TextKind::image;
                }
                if (name == "dt") {
                    return TextKind::term;
                }
                if (name == "dd") {
                    return TextKind::definition;
                }
                static constexpr std::string_view blocks[] = {
                    "address", "article", "aside", "body", "caption", "center", "details", "dialog", "div", "dl",
                    "fieldset", "figcaption", "figure", "footer", "form", "header", "hgroup", "html", "legend",
                    "main", "nav", "p", "search", "section", "summary", "tbody", "thead", "tfoot",
                };
                for (auto b : blocks) {
                    if (name == b) {
                        return TextKind::block;
                    }
                }
                return TextKind::inline_;
            }

            // Tables wider than this, or with a cell longer, are written a
            // row a line: align_tabs pads every cell of a column to the
            // widest, which a table of many empty cells and one wide one
            // would multiply
            constexpr size_t MaxTableColumns = 256;
            constexpr size_t MaxCellBytes = 4096;

            // A prefix of the lines inside an item, a quote, a definition: its
            // first line's (an item's marker) and the rest's. The rests of
            // the open prefixes are one buffer (TextWriter::_rest), each
            // prefix its end there, the columns up to it and where the text
            // up to it ends without its trailing spaces, so that a line, a
            // blank line and a paragraph's width cost what they write, not
            // the depth (pitfall 10)
            struct Prefix {
                std::string first;
                size_t rest_end = 0;        // in _rest
                size_t columns_end = 0;     // the columns of _rest up to rest_end
                size_t visible_end = 0;     // _rest up to rest_end without its trailing spaces
            };

            // An ol's start or an li's value (HTML: the rules for parsing
            // integers — white space, a sign, digits, then anything — and a
            // reflected long): false when it is no integer or falls outside
            // the 32-bit range, where the attribute is ignored. The number
            // then counts in 64 bits: it never overflows (start=2^63-1 and
            // a second item was signed overflow)
            bool list_number(std::string_view s, long long& out) noexcept {
                size_t i = 0;
                while (i < s.size() && ascii_space(s[i])) {
                    ++i;
                }
                bool negative = false;
                if (i < s.size() && (s[i] == '-' || s[i] == '+')) {
                    negative = s[i] == '-';
                    ++i;
                }
                if (i == s.size() || s[i] < '0' || s[i] > '9') {
                    return false;
                }
                long long v = 0;
                for (; i < s.size() && s[i] >= '0' && s[i] <= '9'; ++i) {
                    v = v * 10 + (s[i] - '0');
                    if (v > (long long)(1) << 31) {
                        return false;
                    }
                }
                v = negative ? -v : v;
                if (v > 2147483647LL || v < -2147483648LL) {
                    return false;
                }
                out = v;
                return true;
            }

            struct ListState {
                bool ordered = false;
                long long number = 1;
                long long step = 1;
            };

            class TextWriter {
            public:
                explicit TextWriter(const html_text_options& o) noexcept
                : _o(o) {
                }

                void walk(const html_node& root);
                string finish();

            private:
                struct Frame {
                    html_node node;
                    size_t next = 0;
                    TextKind kind = TextKind::inline_;
                    uint8_t level = 0;          // a heading's
                    bool counted = false;       // a list item, a quote, a dt, a dd: opened (in no table)
                    bool prefixed = false;      // a prefix pushed (a dt's empty one is not: see _open)
                    bool in_cell = false;       // a link: its text is a cell's
                    size_t mark = 0;            // a link: where its text began
                    string href;                // a link's
                };

                const html_text_options& _o;
                StringOut _out;                 // the text straight into its string (DESIGN 1028)
                std::string _para;              // the inline text of the block being read
                bool _space = false;            // a collapsed space waits
                std::vector<Prefix> _prefixes;
                std::string _rest;              // the open prefixes' rests, one after another
                size_t _unused = 0;             // the prefixes from here on have written no line yet
                std::vector<ListState> _lists;
                bool _wrote = false;            // a block was written: the next is parted from it
                bool _gap = false;              // the next block wants an empty line before it, even in an item
                int _items = 0;                 // list items and dd open: blocks parted by a line only
                int _pre = 0;
                std::string _pre_text;
                int _table = 0;
                bool _in_cell = false;
                bool _cell_space = false;
                std::string _cell;
                std::vector<std::vector<std::string>> _rows;
                std::vector<std::string> _notes;
                std::unordered_map<std::string, size_t, sgcl::detail::KeyedHash, std::equal_to<>> _note_of;
                bool _stopped = false;

                std::string& _text() noexcept {
                    return _in_cell ? _cell : _para;
                }

                void _add(std::string_view s);
                void _break_line();
                void _boundary();
                void _flush();
                void _separate();
                void _line(std::string_view text);
                void _lines(const std::string& text, bool wrap);
                void _heading(int level);
                void _table_done();
                void _open(Frame& f);
                void _close(Frame& f);

                // the columns a line's prefixes take: the used ones' rests, the
                // others' first (each new prefix asked once: a paragraph
                // written is at least a line, after which it is used)
                size_t _prefix_columns() const noexcept {
                    size_t n = _unused > 0 ? _prefixes[_unused - 1].columns_end : 0;
                    for (size_t k = _unused; k < _prefixes.size(); ++k) {
                        n += columns_of_text(_prefixes[k].first);
                    }
                    return n;
                }

                void _push_prefix(std::string_view first, std::string_view rest) {
                    Prefix p;
                    p.first.assign(first);
                    const Prefix* before = _prefixes.empty() ? nullptr : &_prefixes.back();
                    const size_t from = _rest.size();
                    _rest.append(rest);
                    p.rest_end = _rest.size();
                    p.columns_end = (before ? before->columns_end : 0) + columns_of_text(rest);
                    size_t seen = rest.find_last_not_of(' ');
                    p.visible_end = seen != std::string_view::npos ? from + seen + 1 : before ? before->visible_end : 0;
                    _prefixes.push_back(std::move(p));
                }

                void _pop_prefix() noexcept {
                    _prefixes.pop_back();
                    _rest.resize(_prefixes.empty() ? 0 : _prefixes.back().rest_end);
                    _unused = std::min(_unused, _prefixes.size());
                }

                // Room for `more` bytes of text: doubled as a string grows, but
                // never past max_output and 4 KiB (the walk stops past
                // max_output, after a line), and once a doubling would pass
                // half of that, that at once: the text's room is about
                // max_output and not twice it, and its last growth holds the
                // old room (under half) beside the new
                void _room(size_t more) {
                    const size_t need = _out.size() + more;
                    if (need > _out.capacity()) {
                        const size_t most = _o.max_output + 4096;
                        size_t grown = 2 * _out.capacity();
                        if (grown > most / 2) {
                            grown = most;
                        }
                        _out.reserve(std::max(need, grown));
                    }
                }

                // the used prefixes' rests without the trailing spaces
                std::string_view _visible_rest() const noexcept {
                    return std::string_view(_rest).substr(0, _unused > 0 ? _prefixes[_unused - 1].visible_end : 0);
                }
            };

            void TextWriter::_add(std::string_view s) {
                if (_pre > 0 && !_in_cell) {
                    _pre_text.append(s);
                    return;
                }
                if (_table > 0 && !_in_cell) {
                    return;   // between a table's cells: its white space
                }
                std::string& t = _text();
                bool& space = _in_cell ? _cell_space : _space;
                size_t i = 0;
#if SGCL_HTML_TEXT_SIMD
                namespace ts = sgcl::detail::text_simd;
                constexpr auto spaces = ts::small_set(' ', '\t', '\n', '\f', '\r');
                const char* const end = s.data() + s.size();
#endif
                while (i < s.size()) {
                    if (ascii_space(s[i])) {
                        space = true;
#if SGCL_HTML_TEXT_SIMD
                        i = size_t(ts::find_if(s.data() + i + 1, end,
                                               [&](ts::Bytes16 v) { return ts::Bytes16::splat(0xFF).but_not(spaces.match(v)); },
                                               [&](uint8_t b) { return !spaces.contains(b); }) - s.data());
#else
                        ++i;
#endif
                        continue;
                    }
#if SGCL_HTML_TEXT_SIMD
                    size_t j = size_t(ts::find_first_of(s.data() + i + 1, end, spaces) - s.data());
#else
                    size_t j = i;
                    while (j < s.size() && !ascii_space(s[j])) {
                        ++j;
                    }
#endif
                    if (space && !t.empty() && t.back() != '\n') {
                        t.push_back(' ');
                    }
                    space = false;
                    t.append(s.substr(i, j - i));
                    i = j;
                }
            }

            void TextWriter::_break_line() {
                if (_pre > 0 && !_in_cell) {
                    _pre_text.push_back('\n');
                } else if (_in_cell) {
                    _cell_space = true;
                } else if (_table == 0) {
                    _para.push_back('\n');
                    _space = false;
                }
            }

            // where a block begins or ends: the paragraph read so far is
            // written; in a cell, a space
            void TextWriter::_boundary() {
                if (_in_cell) {
                    _cell_space = true;
                    return;
                }
                if (_table > 0) {
                    return;
                }
                _flush();
            }

            void TextWriter::_separate() {
                if (_wrote && (_items == 0 || _gap)) {
                    // the prefixes of what is already open; one whose first
                    // line is still to come (a new item, a new quote) begins
                    // after the empty line
                    _room(_visible_rest().size() + 1);
                    _out += _visible_rest();
                    _out.push_back('\n');
                }
                _gap = false;
            }

            void TextWriter::_line(std::string_view text) {
                while (!text.empty() && text.back() == ' ') {
                    text.remove_suffix(1);
                }
                const size_t used = _unused > 0 ? _prefixes[_unused - 1].rest_end : 0;
                bool firsts = false;   // a new prefix's first line writes more than spaces
                for (size_t k = _unused; k < _prefixes.size(); ++k) {
                    firsts = firsts || _prefixes[k].first.find_first_not_of(' ') != std::string::npos;
                }
                size_t more = text.size() + 1 + (_unused > 0 ? _prefixes[_unused - 1].rest_end : 0);
                for (size_t k = _unused; k < _prefixes.size(); ++k) {
                    more += _prefixes[k].first.size();
                }
                _room(more);
                if (text.empty() && !firsts) {
                    _out += _visible_rest();   // a line of no text: the prefixes but their trailing spaces
                } else {
                    _out.append(_rest.data(), used);
                    for (size_t k = _unused; k < _prefixes.size(); ++k) {
                        _out += _prefixes[k].first;
                    }
                    _out.append(text);
                    while (text.empty() && _out.back() == ' ') {
                        _out.pop_back();   // after the last first, which is not all spaces
                    }
                }
                _unused = _prefixes.size();
                _out.push_back('\n');
                _wrote = true;
                if (_out.size() > _o.max_output) {
                    _stopped = true;
                }
            }

            void TextWriter::_lines(const std::string& text, bool wrap) {
                _separate();
                if (!wrap || _o.width == 0) {
                    size_t at = 0;
                    while (at <= text.size() && !_stopped) {
                        size_t end = text.find('\n', at);
                        if (end == std::string::npos) {
                            end = text.size();
                        }
                        _line(std::string_view(text).substr(at, end - at));
                        at = end + 1;
                    }
                    return;
                }
                const size_t room = _prefix_columns();
                const size_t width = _o.width > room + 1 ? _o.width - room : 1;
                string kept{std::string_view(text)};
                for (const auto& l : txt::wrap(kept, width)) {
                    _line(std::string_view(l.data(), l.size()));
                    if (_stopped) {
                        break;
                    }
                }
            }

            void TextWriter::_flush() {
                while (!_para.empty() && (_para.back() == ' ' || _para.back() == '\n')) {
                    _para.pop_back();
                }
                size_t lead = 0;
                while (lead < _para.size() && (_para[lead] == '\n' || _para[lead] == ' ')) {
                    ++lead;
                }
                _space = false;
                if (lead == _para.size()) {
                    _para.clear();
                    return;
                }
                std::string text = _para.substr(lead);
                _para.clear();
                _lines(text, true);
            }

            void TextWriter::_heading(int level) {
                std::string text;
                for (char c : _para) {
                    text.push_back(c == '\n' ? ' ' : c);
                }
                _para.clear();
                _space = false;
                while (!text.empty() && text.back() == ' ') {
                    text.pop_back();
                }
                size_t lead = 0;
                while (lead < text.size() && text[lead] == ' ') {
                    ++lead;
                }
                text.erase(0, lead);
                if (text.empty()) {
                    return;
                }
                _separate();
                if (level <= 2) {
                    _line(text);
                    _line(std::string(std::max<size_t>(1, columns_of_text(text)), level == 1 ? '=' : '-'));
                } else {
                    _line(std::string(size_t(level), '#') + " " + text);
                }
            }

            void TextWriter::_table_done() {
                std::vector<std::vector<std::string>> rows = std::move(_rows);
                _rows.clear();
                size_t columns = 0;
                bool plain = false;
                for (const auto& r : rows) {
                    columns = std::max(columns, r.size());
                    for (const auto& c : r) {
                        plain = plain || c.size() > MaxCellBytes;
                    }
                }
                if (columns == 0) {
                    return;
                }
                plain = plain || columns > MaxTableColumns;
                std::vector<size_t> widths(columns, 0);
                if (!plain) {
                    for (const auto& r : rows) {
                        for (size_t k = 0; k < r.size(); ++k) {
                            widths[k] = std::max(widths[k], columns_of_text(r[k]));
                        }
                    }
                    // what aligning would write: past the room left, a row a line
                    size_t line = 0;
                    for (size_t w : widths) {
                        line += w + 2;
                    }
                    size_t room = _o.max_output > _out.size() ? _o.max_output - _out.size() : 0;
                    plain = rows.size() > room / (line + 1) + 1;
                }
                std::string text;
                if (plain) {
                    for (const auto& r : rows) {
                        for (size_t k = 0; k < r.size(); ++k) {
                            if (k) {
                                text += "  ";
                            }
                            text += r[k];
                        }
                        text.push_back('\n');
                    }
                } else {
                    std::string cells;
                    for (const auto& r : rows) {
                        for (size_t k = 0; k < r.size(); ++k) {
                            cells += r[k];
                            cells.push_back('\t');
                        }
                        cells.push_back('\n');
                    }
                    text = std::string(align_tabs(string(std::string_view(cells)), tab_options{.padding = 2}).as_string_view());
                }
                while (!text.empty() && text.back() == '\n') {
                    text.pop_back();
                }
                _lines(text, false);
            }

            void TextWriter::_open(Frame& f) {
                switch (f.kind) {
                    case TextKind::block:
                        _boundary();
                        if (_items == 0 && _table == 0 && f.node.name() == "dl") {
                            _gap = _wrote;   // its terms are parted by lines only, the list from what is before
                        }
                        break;
                    case TextKind::heading:
                        _boundary();
                        f.level = uint8_t(f.node.name().as_string_view()[1] - '0');
                        break;
                    case TextKind::list: {
                        _boundary();
                        if (_table > 0) {
                            break;
                        }
                        if (_items == 0) {
                            _gap = _wrote;   // a list after text: parted by an empty line
                        }
                        ListState l;
                        l.ordered = f.node.name() == "ol";
                        if (l.ordered) {
                            bool reversed = bool(f.node.attribute("reversed"));
                            long long items = 0;
                            for (size_t k = 0; k < f.node.size(); ++k) {
                                items += f.node[k].name() == "li" ? 1 : 0;
                            }
                            l.number = reversed ? items : 1;
                            l.step = reversed ? -1 : 1;
                            if (auto start = f.node.attribute("start")) {
                                long long v = 0;
                                if (list_number(start->as_string_view(), v)) {
                                    l.number = v;
                                }
                            }
                        }
                        _lists.push_back(l);
                        break;
                    }
                    case TextKind::item: {
                        _boundary();
                        if (_table > 0) {
                            break;
                        }
                        std::string marker = "* ";
                        if (!_lists.empty() && _lists.back().ordered) {
                            ListState& l = _lists.back();
                            if (auto value = f.node.attribute("value")) {
                                long long v = 0;
                                if (list_number(value->as_string_view(), v)) {
                                    l.number = v;
                                }
                            }
                            marker = std::to_string(l.number) + ". ";
                            l.number += l.step;
                        }
                        _push_prefix(marker, std::string(marker.size(), ' '));
                        f.prefixed = true;
                        ++_items;
                        f.counted = true;
                        break;
                    }
                    case TextKind::term:
                    case TextKind::definition:
                        _boundary();
                        if (_table > 0) {
                            break;
                        }
                        // a dd indents; a dt pushes nothing: an empty prefix
                        // writes nothing, but every line of the text inside
                        // went over it, and n dt's nested (through a section)
                        // made each line cost n (2.0 s at 32 KB of text)
                        if (f.kind == TextKind::definition) {
                            _push_prefix("  ", "  ");
                            f.prefixed = true;
                        }
                        ++_items;
                        f.counted = true;
                        break;
                    case TextKind::quote:
                        _boundary();
                        if (_table > 0) {
                            break;
                        }
                        _push_prefix("> ", "> ");
                        f.prefixed = true;
                        f.counted = true;
                        break;
                    case TextKind::pre:
                        _boundary();
                        if (_table == 0 && _pre++ == 0) {
                            _pre_text.clear();
                        }
                        break;
                    case TextKind::table:
                        if (_table++ == 0) {
                            _flush();
                            _rows.clear();
                        } else {
                            _boundary();
                        }
                        break;
                    case TextKind::row:
                        if (_table == 1 && !_in_cell) {
                            _rows.emplace_back();
                        } else {
                            _boundary();
                        }
                        break;
                    case TextKind::cell:
                        if (_table == 1 && !_in_cell) {
                            if (_rows.empty()) {
                                _rows.emplace_back();
                            }
                            _in_cell = true;
                            _cell.clear();
                            _cell_space = false;
                        } else {
                            _boundary();
                        }
                        break;
                    case TextKind::link:
                        if (auto href = f.node.attribute("href")) {
                            f.href = *href;
                            f.in_cell = _in_cell;
                            f.mark = _text().size();
                        }
                        break;
                    case TextKind::br:
                        _break_line();
                        break;
                    case TextKind::hr:
                        _boundary();
                        if (_table == 0) {
                            _lines("----", false);
                        }
                        break;
                    case TextKind::image:
                        if (_o.images) {
                            if (auto alt = f.node.attribute("alt"); alt && !alt->empty()) {
                                _add("[");
                                _add(alt->as_string_view());
                                _add("]");
                            }
                        }
                        break;
                    default:
                        break;
                }
            }

            void TextWriter::_close(Frame& f) {
                switch (f.kind) {
                    case TextKind::block:
                        _boundary();
                        break;
                    case TextKind::heading:
                        if (_table > 0) {
                            _boundary();
                        } else {
                            _heading(f.level);
                        }
                        break;
                    case TextKind::list:
                        _boundary();
                        if (_table == 0 && !_lists.empty()) {
                            _lists.pop_back();
                        }
                        break;
                    case TextKind::item:
                    case TextKind::term:
                    case TextKind::definition:
                    case TextKind::quote:
                        _boundary();
                        if (f.counted) {
                            if (f.prefixed) {
                                _pop_prefix();
                            }
                            if (f.kind != TextKind::quote) {
                                --_items;
                            }
                        }
                        break;
                    case TextKind::pre:
                        if (_table > 0) {
                            _boundary();
                            break;
                        }
                        if (--_pre == 0) {
                            std::string text = std::move(_pre_text);
                            _pre_text.clear();
                            while (!text.empty() && text.back() == '\n') {
                                text.pop_back();
                            }
                            if (!text.empty()) {
                                _lines(text, false);
                            }
                        }
                        break;
                    case TextKind::table:
                        if (--_table == 0) {
                            _in_cell = false;
                            _table_done();
                        } else {
                            _boundary();
                        }
                        break;
                    case TextKind::row:
                        if (_table != 1 || _in_cell) {
                            _boundary();
                        }
                        break;
                    case TextKind::cell:
                        if (_table == 1 && _in_cell) {
                            while (!_cell.empty() && _cell.back() == ' ') {
                                _cell.pop_back();
                            }
                            _rows.back().push_back(std::move(_cell));
                            _cell.clear();
                            _in_cell = false;
                        } else {
                            _boundary();
                        }
                        break;
                    case TextKind::link: {
                        if (f.href.empty() || f.in_cell != _in_cell || _o.links == link_style::text_only) {
                            break;
                        }
                        std::string_view url = f.href.as_string_view();
                        if (url.empty() || url[0] == '#' || (url.size() >= 11 && same_ci(url.substr(0, 11), "javascript:"))) {
                            break;
                        }
                        std::string_view text = std::string_view(_text()).substr(std::min(f.mark, _text().size()));
                        while (!text.empty() && (text.front() == ' ' || text.front() == '\n')) {
                            text.remove_prefix(1);
                        }
                        if (text == url || (url.size() > 7 && same_ci(url.substr(0, 7), "mailto:") && text == url.substr(7))) {
                            break;   // the link's text is its URL
                        }
                        if (_o.links == link_style::inline_url) {
                            _add(std::string(text.empty() ? "<" : " <") + std::string(url) + ">");
                            break;
                        }
                        auto [at, fresh] = _note_of.try_emplace(std::string(url), _notes.size() + 1);
                        if (fresh) {
                            _notes.emplace_back(url);
                        }
                        _add(std::string(text.empty() ? "[" : " [") + std::to_string(at->second) + "]");
                        break;
                    }
                    default:
                        break;
                }
            }

            bool hidden(const html_node& e) noexcept {
                if (e.attribute("hidden")) {
                    return true;
                }
                if (auto aria = e.attribute("aria-hidden")) {
                    return same_ci(aria->as_string_view(), "true");
                }
                return false;
            }

            void TextWriter::walk(const html_node& root) {
                // The tree walked without recursion (DESIGN 545): a frame an
                // open element, its children taken one after another
                vector<Frame> stack;   // managed: a frame holds the node and a link's URL
                Frame top;
                top.node = root;
                top.kind = TextKind::inline_;
                stack.push_back(std::move(top));
                while (!stack.empty() && !_stopped) {
                    Frame& f = stack.back();
                    if (f.next >= f.node.size()) {
                        Frame done = std::move(stack.back());
                        stack.pop_back();
                        if (stack.size() > 0 || done.kind != TextKind::inline_) {
                            _close(done);
                        }
                        continue;
                    }
                    html_node child = f.node[f.next++];
                    switch (child.kind()) {
                        case html_node_kind::text:
                            _add(child.data().as_string_view());
                            break;
                        case html_node_kind::element: {
                            if (child.ns() != html_namespace::html) {
                                Frame c;
                                c.node = child;
                                c.kind = TextKind::inline_;
                                stack.push_back(std::move(c));
                                break;
                            }
                            TextKind k = kind_of(child.name().as_string_view());
                            if (k == TextKind::skip || hidden(child)) {
                                break;
                            }
                            Frame c;
                            c.node = child;
                            c.kind = k;
                            _open(c);
                            stack.push_back(std::move(c));
                            break;
                        }
                        default:
                            break;   // a comment, a DOCTYPE
                    }
                }
            }

            string TextWriter::finish() {
                if (!_stopped) {
                    _in_cell = false;
                    _flush();
                }
                if (!_stopped && !_notes.empty() && _o.links == link_style::footnotes) {
                    _prefixes.clear();
                    _rest.clear();
                    _unused = 0;
                    _items = 0;
                    _separate();
                    for (size_t k = 0; k < _notes.size() && !_stopped; ++k) {
                        _line("[" + std::to_string(k + 1) + "] " + _notes[k]);
                    }
                }
                if (_out.size() > _o.max_output || _stopped) {
                    // cut at a grapheme, the ellipsis and the line feed within the limit
                    constexpr std::string_view tail = "\xE2\x80\xA6\n";
                    size_t keep = _o.max_output >= tail.size() ? _o.max_output - tail.size() : 0;
                    keep = std::min(keep, _out.size());
                    // the grapheme looked for in the text itself, not a copy of it
                    keep = grapheme_start(_out.view(), keep);
                    _out.truncate(keep);
                    _out.append(tail);
                    return _out.finish();
                }
                while (!_out.empty() && _out.back() == '\n') {
                    _out.pop_back();
                }
                _out.push_back('\n');
                return _out.finish();
            }
        }
    }

    string html_to_text(const html_document& doc, const html_text_options& options) {
        detail::TextWriter w(options);
        w.walk(doc.root());
        return w.finish();
    }

    string html_to_text(string_view html, const html_text_options& options) {
        return html_to_text(html_document::parse(html), options);
    }
}
