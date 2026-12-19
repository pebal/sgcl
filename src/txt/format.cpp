//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/txt/format.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/utf8.h>
#include <sgcl/txt/format.h>
#include <sgcl/txt/segment.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::txt {
    namespace detail {
        SGCL_COLD size_t pad_into_wide(char* at, char32_t fill, size_t n) noexcept {
            char unit[utf8::max_width];
            size_t w = utf8::encode(fill, unit);
            for (size_t i = 0; i < n; ++i) {
                sgcl::detail::copy_bytes(at + i * w, unit, w);
            }
            return n * w;
        }

        // past 32 bits: two or three groups of eight, the first as short as it is
        char* write_decimal_wide(char* to, uint64_t v) noexcept {
            if (v < 10000000000000000ull) {
                char* at = write_decimal(to, uint32_t(v / 100000000ull));
                write_eight(at, uint32_t(v % 100000000ull));
                return at + 8;
            }
            uint64_t rest = v % 10000000000000000ull;
            char* at = write_decimal(to, uint32_t(v / 10000000000000000ull));
            write_eight(at, uint32_t(rest / 100000000ull));
            write_eight(at + 8, uint32_t(rest % 100000000ull));
            return at + 16;
        }

        void write_whole_with_zeros(format_sink& out, uint64_t whole,
                                           std::string_view head, const format_spec& spec) noexcept {
            char digits[24];
            char* end = write_decimal(digits, whole);
            unsigned n = unsigned(end - digits);
            unsigned p = n;
            while (p > 1 && digits[p - 1] == '0') {
                --p;
            }
            unsigned x = n - 1;
            unsigned exponential = p + (p > 1 ? 1 : 0) + 2 + (x < 100 ? 2 : 3);
            if (n <= exponential) {
                put_padded(out, {digits, n}, spec, head, '>');
                return;
            }
            char room[24];
            char* at = room;
            *at++ = digits[0];
            if (p > 1) {
                *at++ = '.';
                sgcl::detail::copy_bytes(at, digits + 1, p - 1);
                at += p - 1;
            }
            *at++ = 'e';
            *at++ = '+';
            if (x >= 100) {
                *at++ = char('0' + x / 100);
                x %= 100;
            }
            *at++ = char('0' + x / 10);
            *at++ = char('0' + x % 10);
            put_padded(out, {room, size_t(at - room)}, spec, head, '>');
        }

        void FieldArena::_reseat(size_t was) noexcept {
            for (level* l = _open; l; l = l->_under) {
                size_t counted = l->_sink.size();
                size_t written = l->_written(was);
                if (counted > written) {
                    l->_lost = true;
                }
                l->_sink.reseat(_room + l->_mark + written,
                                _cap - l->_mark - written, counted);
            }
        }
    }
}

namespace sgcl::inline v1::txt {
    void growing_sink::_grow(size_t n, size_t mark) noexcept {
        std::unique_ptr<char[]> room(new char[n]);
        sgcl::detail::copy_bytes(room.get(), _at, mark);
        _owned = std::move(room);
        _at = _owned.get();
        _cap = n;
        _room = n;
        _sink.reseat(_at + mark, n - mark, mark);
    }

    namespace detail {
        SGCL_COLD void put_in_wide_field(format_sink& out, std::string_view body, const format_spec& spec,
                                                std::string_view head, char align, size_t body_width) noexcept {
            put_field_with(out, body, spec, head, align, body_width,
                           [&](size_t n) { pad_with_wide(out, spec.fill, n); });
        }

        void write_debug_text(format_sink& out, std::string_view text,
                                     const format_spec& spec, char quote) noexcept {
            if (!spec.width && spec.precision < 0) {
                escape_text(out, text, quote);
                return;
            }
            char none;
            format_sink counter(&none, 0);
            escape_text(counter, text, quote);
            size_t n = counter.size();
            char room[256];
            if (n <= sizeof room) {
                format_sink again(room, sizeof room);
                escape_text(again, text, quote);
                write_text(out, std::string_view(room, n), spec);
                return;
            }
            std::string wider(n, '\0');
            format_sink again(wider.data(), wider.size());
            escape_text(again, text, quote);
            write_text(out, std::string_view(wider.data(), n), spec);
        }

        constinit thread_local FieldArena this_threads_field_arena;

        void FieldArena::_grow(size_t want) noexcept {
            static thread_local FieldArenaReaper reaper;
            (void)reaper;
            size_t doubled = _cap * 2;
            size_t n = want > doubled ? want : doubled;
            if (n < FieldArenaFirst) {
                n = FieldArenaFirst;
            }
            char* room = new char[n];
            size_t was = _cap;
            size_t keep = _held(was);
            if (keep) {
                sgcl::detail::copy_bytes(room, _room, keep);
            }
            delete[] _room;
            _room = room;
            _cap = n;
            _reseat(was);
        }

        // estimated_width(text) counted only until it reaches `limit`: a
        // body as wide as its field or wider is not padded, and how much
        // wider does not matter. Counted in full, a nest of fields counted
        // at every level all the levels under it, the depth times the
        // page: sixteen levels of three hundred bytes each did 7.4 times
        // the work of four (StencilTest.AFieldMadeOfLargeFieldsIsWritten
        // OnceAtEveryLevel, 2026-10-17), where the page is four times as
        // long. Now a level counts at most its field's width.
        //
        // The ASCII runs are looked at only as far as the columns still
        // wanted, a byte being at most one column; a run cut there goes
        // on as a cluster that starts with an ASCII byte, which counts
        // what estimated_width does (one, a CR before an LF taking it
        // along, the marks after a letter none). The same number as
        // estimated_width below the limit, at least the limit at it.
        static size_t estimated_width_reaching(std::string_view text, size_t limit) noexcept {
            size_t n = 0;
            for (size_t i = 0; i < text.size() && n < limit;) {
                size_t want = limit - n;
                std::string_view near = want < text.size() - i ? text.substr(0, i + want) : text;
                size_t run = utf8::ascii_run(near, i);
                for (size_t k = 0; k < run; ++k) {
                    n += text[i + k] == '\n' && i + k > 0 && text[i + k - 1] == '\r' ? 0 : 1;
                }
                i += run;
                if (i >= text.size() || n >= limit) {
                    break;
                }
                if (run) {
                    size_t end = cluster_end(text, i - 1);
                    if (end > i) {
                        i = end;
                        continue;
                    }
                }
                n += estimated_width_of(utf8::decode(text, i).first);
                i = cluster_end(text, i);
            }
            return n;
        }

        void FieldArena::level::close(const format_spec& spec) noexcept {
            // What is there and not what was counted. The two are one
            // number for a body that says the same thing twice, which
            // is every body this header writes; a format_value of the
            // caller's that answers longer the second time is asked
            // for garbage and gets it, but not memory past the room.
            size_t n = _written(_arena._cap);
            char* base = _arena._room;
            size_t cols = estimated_width_reaching(std::string_view(base + _mark, n), spec.width);
            size_t pad = spec.width > cols ? spec.width - cols : 0;
            char how = spec.align ? spec.align : '<';
            size_t left = how == '>' ? pad : how == '^' ? pad / 2 : 0;
            if (!_under || _into != &_under->_sink) {
                _arena._open = _under;
                // Somebody else's sink: the padding goes straight into
                // it round the body, which is one copy of the body and
                // not a move inside the arena followed by a copy
                pad_with(*_into, spec.fill, left);
                _into->put(base + _mark, n);
                pad_with(*_into, spec.fill, pad - left);
                if (!_under && _arena._cap > FieldArenaKeep) {
                    _arena._release();
                }
                return;
            }
            if (pad) {
                // in bytes: a fill above ASCII takes more than one
                size_t unit = fill_bytes_of(spec.fill);
                size_t before = left * unit;
                size_t bytes = pad * unit;
                if (_arena._cap - _mark < n + bytes) {
                    _arena._grow(_mark + n + bytes);
                    base = _arena._room;
                }
                if (left) {
                    sgcl::detail::move_bytes(base + _mark + before, base + _mark, n);
                    pad_into(base + _mark, spec.fill, left);
                }
                if (pad - left) {
                    pad_into(base + _mark + before + n, spec.fill, pad - left);
                }
                n += bytes;
            }
            // Only now, the growth above having had to carry this
            // level's body over with the rest
            _arena._open = _under;
            // The field stands exactly where the level under it is
            // writing, so there is nothing to copy: that sink is moved
            // past what this one left there
            _under->_sink.reseat(base + _mark + n, _arena._cap - _mark - n,
                                 _under->_sink.size() + n);
        }
    }
}

namespace sgcl::inline v1::txt {
    void formatter<char32_t>::write(format_sink& out, char32_t value, const format_spec& spec) noexcept {
        if (!spec.type || spec.type == 'c' || spec.type == '?') {
            char buf[utf8::max_width];
            size_t n = utf8::encode(value, buf);
            if (spec.type == '?') {
                detail::write_debug_text(out, {buf, n}, spec, '\'');
                return;
            }
            detail::put_padded(out, {buf, n}, spec);
            return;
        }
        detail::write_integer<uint32_t>(out, uint32_t(value), spec);
    }
}
