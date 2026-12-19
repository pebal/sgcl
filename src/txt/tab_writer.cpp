//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/txt/tab_writer.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/txt/tab_writer.h>
#include <src/txt/detail/text_out.h>
#include <src/txt/tab_writer_state.h>
#include <sgcl/core/utf8.h>
#include <sgcl/txt/properties.h>
#include <src/core/detail/text_simd.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace sgcl::inline v1::txt {
    namespace detail {
        long tab_text_width(std::string_view s) noexcept {
            long n = 0;
            size_t i = 0;
            while (i < s.size()) {
                size_t run = utf8::ascii_run(s, i);
                n += long(run);
                i += run;
                if (i >= s.size()) {
                    break;
                }
                auto [c, width] = utf8::decode(s, i);
                n += long(columns_fn(c));
                i += width;
            }
            return n;
        }

        template<template<class> class Vector>
        TabCoreOf<Vector>::TabCoreOf(const tab_options& o)
        : _o(o) {
            if (_o.pad_char == '\t') {
                _o.align_right = false;   // tab padding aligns left
            }
            _line_start.push_back(0);
            for (unsigned char c : {'\t', '\v', '\n', '\f', '\xFF'}) {
                _special.add(c);
            }
            if (_o.filter_html) {
                _special.add('<');
                _special.add('&');
            }
            _special.finish();
        }
    }

    string align_tabs(string_view text, const tab_options& o) {
        detail::TabCore core(o);
        detail::TextOut out;
        core.write(text, out);
        core.flush(out);
        return out.finish();
    }
}

namespace sgcl::inline v1::txt {
    tab_writer::tab_writer(const tab_options& o)
    : _state(make_tracked<detail::TabState>(o)) {
    }

    auto tab_writer::write(string_view text) -> string {
        detail::TextOut out;
        _state->core.write(text, out);
        return out.finish();
    }

    auto tab_writer::flush() -> string {
        detail::TextOut out;
        _state->core.flush(out);
        return out.finish();
    }
}

namespace sgcl::inline v1::txt {
    namespace detail {
        template<template<class> class Vector>
        void TabCoreOf<Vector>::write(std::string_view text, TextOut& out) {
            size_t n = 0;
            for (size_t i = 0; i < text.size(); ++i) {
                // to the next byte that means something here
                if (_end == 0) {
                    // sixteen bytes a step through the set's nibble tables
                    i = size_t(sgcl::detail::text_simd::find_in_class(text.data() + i, text.data() + text.size(), _special) -
                               text.data());
                } else {
                    size_t at = text.find(char(_end), i);
                    i = at == std::string_view::npos ? text.size() : at;
                }
                if (i == text.size()) {
                    break;
                }
                unsigned char ch = static_cast<unsigned char>(text[i]);
                if (_end == 0) {
                    if (ch == '\t' || ch == '\v' || ch == '\n' || ch == '\f') {
                        append(text.substr(n, i - n));
                        update_width();
                        n = i + 1;
                        size_t cells = terminate_cell(ch == '\t');
                        if (ch == '\n' || ch == '\f') {
                            _line_start.push_back(_cells.size());
                            if (ch == '\f' || cells == 1) {
                                // a line of one cell ends the block of columns; a form feed ends it always
                                flush(out);
                                if (ch == '\f' && _o.debug) {
                                    out.append("---\n");
                                }
                            }
                        }
                    } else if (ch == 0xFF) {
                        append(text.substr(n, i - n));
                        update_width();
                        n = _o.strip_escape ? i + 1 : i;
                        _end = 0xFF;
                    } else if (_o.filter_html && (ch == '<' || ch == '&')) {
                        append(text.substr(n, i - n));
                        update_width();
                        n = i;
                        _end = ch == '<' ? '>' : ';';
                    }
                } else if (ch == _end) {
                    size_t j = ch == 0xFF && _o.strip_escape ? i : i + 1;
                    append(text.substr(n, j - n));
                    n = i + 1;
                    end_escape();
                }
            }
            append(text.substr(n));
        }

        template<template<class> class Vector>
        void TabCoreOf<Vector>::flush(TextOut& out) {
            if (_cell.size > 0) {
                if (_end != 0) {
                    end_escape();
                }
                terminate_cell(false);
            }
            format(out);
            // A block past 64 KiB gives its memory back: a writer kept (or left
            // to the collector) holds no more than that between blocks
            constexpr size_t keep = size_t(64) << 10;
            if (_buf.capacity() > keep) {
                Vector<char>().swap(_buf);
            }
            _used = 0;
            if (_cells.capacity() * sizeof(TabCell) > keep) {
                Vector<TabCell>().swap(_cells);
            } else {
                _cells.clear();
            }
            if (_line_start.capacity() * sizeof(size_t) > keep) {
                Vector<size_t>().swap(_line_start);
            }
            _pos = 0;
            _cell = TabCell{};
            _end = 0;
            _line_start.assign(1, 0);
        }

        template<template<class> class Vector>
        void TabCoreOf<Vector>::append(std::string_view s) {
            // the block grows as an insert would grow it (twice its size,
            // or what is needed), zeroed only when it grows; the cells'
            // text copied in place: a cell is a few bytes, and an insert
            // into a std::vector calls memmove for each (DESIGN 1419)
            const size_t need = _used + s.size();
            if (need > _buf.size()) [[unlikely]] {
                _buf.resize(std::max(_buf.size() * 2, need));
            }
            sgcl::detail::copy_bytes(_buf.data() + _used, s.data(), s.size());
            _used = need;
            _cell.size += s.size();
        }

        template<template<class> class Vector>
        void TabCoreOf<Vector>::update_width() {
            _cell.width += tab_text_width(std::string_view(_buf.data() + _pos, _used - _pos));
            _pos = _used;
        }

        template<template<class> class Vector>
        void TabCoreOf<Vector>::end_escape() {
            if (_end == 0xFF) {
                update_width();
                if (!_o.strip_escape) {
                    _cell.width -= 2;   // the escape bytes take no room
                }
            } else if (_end == ';') {
                ++_cell.width;          // an entity is one character
            }                           // a tag takes none
            _pos = _used;
            _end = 0;
        }

        template<template<class> class Vector>
        size_t TabCoreOf<Vector>::terminate_cell(bool htab) {
            _cell.htab = htab;
            _cells.push_back(_cell);
            _cell = TabCell{};
            return _cells.size() - _line_start.back();
        }

        template<template<class> class Vector>
        size_t TabCoreOf<Vector>::pad_size(long text, long cell, bool tabs) const noexcept {
            if (_o.pad_char == '\t' || tabs) {
                if (_o.tab_width == 0) {
                    return 0;   // tabs of no width pad nothing
                }
                long tw = long(_o.tab_width);
                cell = (cell + tw - 1) / tw * tw;
                long n = cell - text;
                return n > 0 ? size_t((n + tw - 1) / tw) : 0;
            }
            return cell > text ? size_t(cell - text) : 0;
        }

        template<template<class> class Vector>
        void TabCoreOf<Vector>::format(TextOut& out) {
            size_t lines = _line_start.size();
            auto cells_of = [&](size_t i) {
                return (i + 1 < lines ? _line_start[i + 1] : _cells.size()) - _line_start[i];
            };
            struct Block {
                long width;
                bool discardable;
            };
            std::vector<Block> blocks;
            std::vector<uint32_t> block_of(_cells.size(), 0);   // of a tab-ended cell
            std::vector<size_t> open;                          // the block of each column, by column
            auto close = [&](size_t keep) {
                while (open.size() > keep) {
                    Block& b = blocks[open.back()];
                    if (b.discardable && _o.discard_empty_columns) {
                        b.width = 0;
                    }
                    open.pop_back();
                }
            };
            for (size_t i = 0; i < lines; ++i) {
                size_t n = cells_of(i), columns = n > 0 ? n - 1 : 0;
                close(columns);
                for (size_t j = 0; j < columns; ++j) {
                    if (j == open.size()) {
                        open.push_back(blocks.size());
                        blocks.push_back(Block{long(_o.min_width), true});
                    }
                    const TabCell& c = _cells[_line_start[i] + j];
                    Block& b = blocks[open[j]];
                    b.width = std::max(b.width, c.width + long(_o.padding));
                    if (c.width > 0 || c.htab) {
                        b.discardable = false;
                    }
                    block_of[_line_start[i] + j] = uint32_t(open[j]);
                }
            }
            close(0);
            // the lines written, twice: first only their size counted, so
            // that the output is written once into an object of its size
            // (TextOut::expect): a block's output is its widest cell times
            // its lines, and it is held once, not grown and copied
            struct Count {
                size_t n = 0;
                void push_back(char) noexcept {
                    ++n;
                }
                void append(std::string_view t) noexcept {
                    n += t.size();
                }
                void append(size_t k, char) noexcept {
                    n += k;
                }
            };
            auto lines_out = [&](auto& sink) {
                size_t pos = 0;
                auto text = [&](size_t size) {
                    sink.append(std::string_view(_buf.data() + pos, size));
                    pos += size;
                };
                auto padding = [&](long width, long cell, bool tabs) {
                    sink.append(pad_size(width, cell, tabs), _o.pad_char == '\t' || tabs ? '\t' : _o.pad_char);
                };
                for (size_t i = 0; i < lines; ++i) {
                    size_t n = cells_of(i), columns = n > 0 ? n - 1 : 0;
                    bool tabs = _o.tab_indent;   // leading empty cells padded with tabs
                    for (size_t j = 0; j < n; ++j) {
                        size_t k = _line_start[i] + j;
                        const TabCell& c = _cells[k];
                        if (j > 0 && _o.debug) {
                            sink.push_back('|');
                        }
                        if (c.size == 0) {
                            if (j < columns) {
                                padding(c.width, blocks[block_of[k]].width, tabs);
                            }
                            continue;
                        }
                        tabs = false;
                        if (!_o.align_right) {
                            text(c.size);
                            if (j < columns) {
                                padding(c.width, blocks[block_of[k]].width, false);
                            }
                        } else {
                            if (j < columns) {
                                padding(c.width, blocks[block_of[k]].width, false);
                            }
                            text(c.size);
                        }
                    }
                    if (i + 1 == lines) {
                        text(_cell.size);   // the cell being read, which has no line break yet
                    } else {
                        sink.push_back('\n');
                    }
                }
            };
            Count count;
            lines_out(count);
            out.expect(count.n);
            lines_out(out);
        }

        template class TabCoreOf<TabCallVector>;
        template class TabCoreOf<TabHeldVector>;
    }
}
