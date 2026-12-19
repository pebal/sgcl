//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/encoding/csv.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/json_number.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/detail/value_ops.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/generator.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/mapper.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/detail/refill.h>
#include <sgcl/encoding/detail/text_scan.h>
#include <sgcl/encoding/error.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/detail/bytes.h>
#include <sgcl/io/error.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/writer.h>

#include <sgcl/encoding/csv.h>
#include <src/encoding/csv_state.h>
#include <src/encoding/detail/flush_turn.h>
#include <src/core/detail/text_simd.h>
#include <sgcl/core/detail/connection_buffer.h>
#include <algorithm>

#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <string>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::encoding {
    namespace detail {
        int csv_unicode_space(const char* p, const char* end) noexcept {
            auto b = uint8_t(*p);
            if (b != 0xC2 && b != 0xE1 && b != 0xE2 && b != 0xE3) {
                return 0;
            }
            auto at = [&](int k) -> int { return p + k < end ? uint8_t(p[k]) : -1; };
            int b1 = at(1);
            if (b1 < 0) {
                return -1;
            }
            if (b == 0xC2) {
                return b1 == 0x85 || b1 == 0xA0 ? 2 : 0;
            }
            int b2 = at(2);
            if (b2 < 0) {
                return -1;
            }
            if (b == 0xE1) {
                return b1 == 0x9A && b2 == 0x80 ? 3 : 0;   // U+1680
            }
            if (b == 0xE3) {
                return b1 == 0x80 && b2 == 0x80 ? 3 : 0;   // U+3000
            }
            // 0xE2: U+2000..U+200A, U+2028, U+2029, U+202F, U+205F
            if (b1 == 0x80 && ((b2 >= 0x80 && b2 <= 0x8A) || b2 == 0xA8 || b2 == 0xA9 || b2 == 0xAF)) {
                return 3;
            }
            if (b1 == 0x81 && b2 == 0x9F) {
                return 3;
            }
            return 0;
        }

        uint32_t code_points(const char* p, const char* end) noexcept {
            uint32_t n = 0;
            while (end - p >= 8) {
                uint64_t w = load_word(p);
                uint64_t continuation = w & ~(w << 1) & Highs;   // 10xxxxxx
                n += 8 - uint32_t(std::popcount(continuation));
                p += 8;
            }
            for (; p != end; ++p) {
                n += (uint8_t(*p) & 0xC0) != 0x80;
            }
            return n;
        }
    }

    expected<vector<csv::row>, csv::error> csv::parse(string_view text) noexcept {
        detail::CsvReaderState r(detail::CsvReaderState::viewed, text, csv::options());   // on this stack: no handle made, the text read where it lies
        vector<row> out;
        // next() throws nothing here (DESIGN 1151): its one call that may,
        // refill's read of a reader (an async_read waited for, its
        // exception rethrown), runs on Step::more alone, which _step answers
        // only before the end (_eof false), and a viewed state starts at
        // its end (_eof true, the whole text in place, no reader); the
        // default options pass _check
        // rules-lint: ok E7: a viewed state starts at its end: next() never refills (DESIGN 1151, the reason above)
        while (auto record = r.next()) {
            out.push_back(std::move(*record));
        }
        if (r._error) {
            return unexpected(*r._error);
        }
        return out;
    }

    expected<vector<csv::row>, csv::error> csv::parse(string_view text, const options& o) {
        detail::CsvReaderState r(detail::CsvReaderState::viewed, text, o);   // on this stack: no handle made, the text read where it lies
        vector<row> out;
        while (auto record = r.next()) {
            out.push_back(std::move(*record));
        }
        if (r._error) {
            return unexpected(*r._error);
        }
        return out;
    }
}

namespace sgcl::inline v1::encoding {
    void detail::CsvWriterCore::field(std::string_view f, bool first) noexcept {
        if (!first) {
            text += options.separator;
        } else {
            record_start = text.size();
        }
        fields = first ? 1 : fields + 1;
        // a record starting with the comment character would be passed
        // over by a reader of the same options: quoted; so is a first
        // field that starts with U+FEFF, which the reader passes over as a
        // byte order mark at the start of the text (the writer cannot tell
        // its text's start after a flush: every record's first field)
        bool comment = first && options.comment && !f.empty() && f[0] == options.comment;
        bool bom = first && f.substr(0, 3) == "\xEF\xBB\xBF";
        if (!comment && !bom && !needs_quotes(f)) {
            text.append(f);
            return;
        }
        text += '"';
        for (char c : f) {
            switch (c) {
                case '"':
                    text += "\"\"";
                    break;
                case '\r':
                    if (!crlf) {
                        text += '\r';
                    }
                    break;
                case '\n':
                    text += crlf ? "\r\n" : "\n";
                    break;
                default:
                    text += c;
            }
        }
        text += '"';
    }
}

namespace sgcl::inline v1::encoding {
    bool detail::CsvWriterCore::needs_quotes(std::string_view f) const noexcept {
        if (f.empty()) {
            return false;
        }
        if (f == "\\.") {
            return true;
        }
        for (char c : f) {
            if (c == options.separator || c == '"' || c == '\r' || c == '\n') {
                return true;
            }
        }
        if (detail::csv_ascii_space(f[0]) || f[0] == '\r' || f[0] == '\n') {
            return true;
        }
        return detail::csv_unicode_space(f.data(), f.data() + f.size()) > 0;
    }
}

namespace sgcl::inline v1::encoding {
    const char* detail::CsvReaderState::_next_stop(char sep) noexcept {
#if defined(SGCL_TEXT_SIMD)
        namespace text_simd = sgcl::detail::text_simd;
        size_t at = _pos;
        if (_scan_at != NoScan && at >= _scan_at && at - _scan_at < 64) {
            if (uint64_t m = _scan_mask & (~uint64_t(0) << (at - _scan_at))) {
                return _d + _scan_at + std::countr_zero(m);
            }
            at = _scan_at + 64;
        }
        auto stops = [sep](text_simd::Bytes16 v) { return v.eq(uint8_t(sep)) | v.eq('"') | v.eq('\n') | v.eq('\r'); };
        auto continuations = [](text_simd::Bytes16 v) { return v.in_range(0x80, 0xBF); };
        while (_n - at >= 64) {
            const char* p = _d + at;
            auto a = text_simd::Bytes16::load(p), b = text_simd::Bytes16::load(p + 16);
            auto c = text_simd::Bytes16::load(p + 32), d = text_simd::Bytes16::load(p + 48);
            uint64_t m = text_simd::mask64(stops(a), stops(b), stops(c), stops(d));
            _scan_at = at;
            _scan_mask = m;
            _scan_continuations = text_simd::mask64(continuations(a), continuations(b), continuations(c), continuations(d));
            if (m) {
                return p + std::countr_zero(m);
            }
            at += 64;
        }
        return detail::find_any_of(_d + at, _d + _n, sep, '"', '\n', '\r');
#else
        return detail::find_any_of(_d + _pos, _d + _n, sep, '"', '\n', '\r');
#endif
    }

    void detail::CsvReaderState::_advance_scanned(size_t q) noexcept {
        if (_scan_at != NoScan && _pos >= _scan_at && q - _scan_at <= 64 && q > _pos) {
            size_t from = _pos - _scan_at, to = q - _scan_at;
            uint64_t range = (to == 64 ? ~uint64_t(0) : (uint64_t(1) << to) - 1) & (~uint64_t(0) << from);
            _ended_line = false;
            _column += uint32_t(q - _pos) - uint32_t(std::popcount(_scan_continuations & range));
            _pos = q;
            return;
        }
        _advance(q);
    }

    void detail::CsvReaderState::_received(const expected<size_t, io::error>& r) noexcept {
        if (_error) {
            return;
        }
        if (!r) {
            error e(r.error(), _base + _n);
            e.set_position(_line, _column);
            _error = std::move(e);
            return;
        }
        if (*r == 0) {
            _eof = true;
        } else {
            _block.resize(_block.size() + *r);
        }
        _refresh();
    }
}

namespace sgcl::inline v1::encoding {
    auto detail::CsvReaderState::_room() noexcept -> slice<byte> {
        if (_pos > 0) {
            _block.drop_front(_pos);
            _base += _pos;
            _pos = 0;
        }
        // a record of a stream longer than the bound already, more
        // asked for: what is left in the block is no more than a byte
        // or two the scan waits on (a '\r', a space cut short)
        if (_held() > _options.max_record_size) {
            _refresh();
            _error = _too_long();
            _error->set_position(_line, _column);
            return slice<byte>();
        }
        if (_block.size() == _block.capacity()) {
            _block.reserve(_block.capacity() + 1);
        }
        _refresh();
        return slice<byte>(_block.owner(), reinterpret_cast<byte*>(_block.data() + _block.size()), _block.capacity() - _block.size());
    }
}

namespace sgcl::inline v1::encoding {
    auto detail::CsvReaderState::_result(Step s) -> optional<row> {
        if (s != Step::record || !_counted() || !_bounded() || !_fits()) {
            _let_go_room();   // the end, or an error the reader keeps: the work ended (RULES 3.6 e)
            return nullopt;
        }
        // the row's one string: the fields, then their places, each copied
        // once into it. A record with line breaks in its fields (it spans
        // more lines than its own ending's) keeps between them the breaks
        // before each field, 4 bytes a field, so that position() is O(1)
        // (_held weighs 12 bytes a field, so the 32 bits still hold it)
        const size_t text_size = _text_out.size();
        const size_t fields = _meta.size() / 2;
        const bool breaks = _line != _record_line + (_ended_line ? 1 : 0);
        const size_t lines = breaks ? fields * sizeof(uint32_t) : 0;
        const size_t places = _meta.size() * sizeof(uint32_t);
        row r;
        r._text = sgcl::detail::StringAccess::filled<string>(text_size + lines + places, [&](char* chars) {
            sgcl::detail::copy_bytes(chars, _text_out.data(), text_size);
            if (lines) {
                uint32_t before = 0;
                size_t from = 0;
                for (size_t i = 0; i < fields; ++i) {
                    std::memcpy(chars + text_size + i * sizeof(uint32_t), &before, sizeof before);
                    const size_t to = _meta[i * 2];
                    before += uint32_t(std::count(_text_out.data() + from, _text_out.data() + to, '\n'));
                    from = to;
                }
            }
            sgcl::detail::copy_bytes(chars + text_size + lines, _meta.data(), places);
        });
        r._text_size = uint32_t(text_size + lines);
        r._line = _record_line;
        r._header = _header;
        return r;
    }
}

namespace sgcl::inline v1::encoding {
    auto csv::row::position(size_t index) const noexcept -> pair<uint32_t, uint32_t> {
        if (index >= size()) {
            return {0, 0};
        }
        // the line breaks before each field kept after the fields' text
        // when the row has any (the last field's end is then short of
        // _text_size); none otherwise
        const uint32_t fields_end = _meta((size() - 1) * 2);
        uint32_t breaks = 0;
        if (fields_end != _text_size) {
            std::memcpy(&breaks, _text.data() + fields_end + index * sizeof(uint32_t), sizeof breaks);
        }
        return {_line + breaks, _meta(index * 2 + 1)};
    }

    auto detail::CsvReaderState::_place(size_t c) const noexcept -> pair<uint32_t, uint32_t> {
        const size_t from = c ? _meta[(c - 1) * 2] : 0;
        const auto breaks = std::count(_text_out.data(), _text_out.data() + from, '\n');
        return {_record_line + uint32_t(breaks), _meta[c * 2 + 1]};
    }
}

namespace sgcl::inline v1::encoding {
    bool detail::CsvReaderState::_counted() noexcept {
        size_t fields = _meta.size() / 2;
        if (_options.same_field_count) {
            if (_fields == 0) {
                _fields = fields;
            } else if (fields != _fields) {
                error e(errc::field_count, _base + _pos, string("wrong number of fields: " + std::to_string(fields) + ", the first record has " + std::to_string(_fields)));
                e.set_position(_record_line, 1);
                _error = std::move(e);
                return false;
            }
        }
        return true;
    }
}

namespace sgcl::inline v1::encoding {
    auto detail::CsvReaderState::_at_end() noexcept -> Step {
        switch (_state) {
            case State::line_start:
            case State::comment:
                return Step::end;   // the record's blocks given back by the caller of _step at its end (RULES 3.6 e)
            case State::quoted:
            case State::quoted_cr:
                if (!_options.lazy_quotes) {
                    // Go's place: past the last line read, the line
                    // ending counted, when the input ends with one
                    error e(errc::unexpected_end, _base + _pos, string("extraneous or missing \" in a quoted field"));
                    if (_ended_line) {
                        e.set_position(_line - 1, _last_line_end);
                    } else {
                        e.set_position(_line, _column);
                    }
                    _error = std::move(e);
                    return Step::failed;
                }
                if (_state == State::quoted_cr) {
                    _text_out.push_back('\r');   // a '\r' no '\n' followed: a byte of the field
                }
                break;
            case State::after_cr:
                _text_out.push_back('\r');
                break;
            default:
                break;
        }
        if (_state == State::field_start) {
            _begin_field();
        }
        _end_field();
        _state = State::line_start;
        return Step::record;
    }
}

namespace sgcl::inline v1::encoding {
    auto detail::CsvReaderState::_step() noexcept -> Step {
        if (_error) {
            return Step::failed;
        }
        if (!_past_bom) [[unlikely]] {
            // a UTF-8 byte order mark at the input's start passed over
            // (Excel writes one), as INI and dotenv pass it over: else
            // the first column's name would begin with it
            if (_n < 3 && !_eof && std::string_view(_d, _n) == std::string_view("\xEF\xBB\xBF", _n)) {
                return Step::more;
            }
            if (_n >= 3 && std::string_view(_d, 3) == "\xEF\xBB\xBF") {
                _pos = 3;
            }
            _past_bom = true;
        }
        const char sep = _options.separator;
        for (;;) {
            if (_pos == _n) {
                if (!_eof) {
                    return Step::more;
                }
                return _at_end();
            }
            char c = _d[_pos];
            if (c == '\r' && _pos + 1 == _n) {
                // a '\r' that ends the input is dropped, as Go drops
                // it: one that ends the data so far waits for the next
                if (!_eof) {
                    return Step::more;
                }
                _pos = _n;
                continue;
            }
            switch (_state) {
                case State::line_start:
                    if (c == '\n') {
                        _advance(_pos + 1);
                        _newline();
                        continue;
                    }
                    if (c == '\r' && _d[_pos + 1] == '\n') {
                        // an empty line ended with "\r\n"
                        _advance(_pos + 2);
                        _newline();
                        continue;
                    }
                    if (_options.comment && c == _options.comment) {
                        _state = State::comment;
                        continue;
                    }
                    _record_line = _line;
                    // a record's buffers emptied, the room of a long one
                    // before it given back (DESIGN 561 (2))
                    _text_out.clear_keeping(sgcl::detail::BufferKeep);
                    _meta.clear_keeping(sgcl::detail::BufferKeep);
                    _state = State::field_start;
                    [[fallthrough]];
                case State::field_start:
                    if (_options.trim_leading_space) {
                        if (detail::csv_ascii_space(c)) {
                            _advance(_pos + 1);
                            continue;
                        }
                        if (c == '\r' && _d[_pos + 1] != '\n') {
                            // a space to Go too, unless it is a line ending's
                            _advance(_pos + 1);
                            continue;
                        }
                        int u = detail::csv_unicode_space(_d + _pos, _d + _n);
                        if (u < 0 && !_eof) {
                            return Step::more;
                        }
                        if (u > 0) {
                            _advance(_pos + size_t(u));
                            continue;
                        }
                    }
                    _begin_field();
                    if (c == '"') {
                        _advance(_pos + 1);
                        _state = State::quoted;
                        continue;
                    }
                    _state = State::unquoted;
                    continue;
                case State::unquoted: {
                    const char* q = _next_stop(sep);
                    size_t at = size_t(q - _d);
                    _text_out.append(_d + _pos, at - _pos);
                    _advance_scanned(at);
                    if (at == _n) {
                        continue;
                    }
                    if (*q == sep) {
                        _end_field();
                        _advance(at + 1);
                        _state = State::field_start;
                        continue;
                    }
                    if (*q == '"') {
                        if (!_options.lazy_quotes) {
                            return _fail(errc::syntax, "bare \" in a field without quotes");
                        }
                        _text_out.push_back('"');
                        _advance(at + 1);
                        continue;
                    }
                    if (*q == '\r') {
                        if (at + 1 == _n) {
                            continue;   // the last byte so far: the loop's start decides
                        }
                        _state = State::after_cr;
                        _advance(at + 1);
                        continue;
                    }
                    // '\n': the record ends
                    _end_field();
                    _advance(at + 1);
                    _newline();
                    _state = State::line_start;
                    return Step::record;
                }
                case State::after_cr:
                    // "\r\n" ends the record; a '\r' alone is a byte of the field
                    if (c == '\n') {
                        _end_field();
                        _advance(_pos + 1);
                        _newline();
                        _state = State::line_start;
                        return Step::record;
                    }
                    _text_out.push_back('\r');
                    _state = State::unquoted;
                    continue;
                case State::quoted: {
                    const char* q = detail::find_any_of(_d + _pos, _d + _n, '"', '\n', '\r', '"');
                    size_t at = size_t(q - _d);
                    _text_out.append(_d + _pos, at - _pos);
                    _advance(at);
                    if (at == _n) {
                        continue;
                    }
                    if (*q == '"') {
                        _advance(at + 1);
                        _state = State::quote;
                        continue;
                    }
                    if (*q == '\r') {
                        if (at + 1 == _n) {
                            continue;
                        }
                        _advance(at + 1);
                        _state = State::quoted_cr;
                        continue;
                    }
                    _text_out.push_back('\n');
                    _advance(at + 1);
                    _newline();
                    continue;
                }
                case State::quoted_cr:
                    // "\r\n" inside quotes is read as '\n'; a '\r' alone stays
                    if (c == '\n') {
                        _text_out.push_back('\n');
                        _advance(_pos + 1);
                        _newline();
                        --_last_line_end;   // Go's line has the "\r\n" as one '\n'
                    } else {
                        _text_out.push_back('\r');
                    }
                    _state = State::quoted;
                    continue;
                case State::quote:
                    if (c == '"') {
                        _text_out.push_back('"');
                        _advance(_pos + 1);
                        _state = State::quoted;
                        continue;
                    }
                    if (c == sep) {
                        _end_field();
                        _advance(_pos + 1);
                        _state = State::field_start;
                        continue;
                    }
                    if (c == '\n') {
                        _end_field();
                        _advance(_pos + 1);
                        _newline();
                        _state = State::line_start;
                        return Step::record;
                    }
                    if (c == '\r' && _d[_pos + 1] == '\n') {
                        _end_field();
                        _advance(_pos + 2);
                        _newline();
                        _state = State::line_start;
                        return Step::record;
                    }
                    if (_options.lazy_quotes) {
                        // the quote was a byte of the field
                        _text_out.push_back('"');
                        _state = State::quoted;
                        continue;
                    }
                    // at the quote, which is where Go says it is
                    return _fail(errc::syntax, "extraneous or missing \" in a quoted field", 1);
                case State::comment: {
                    const char* q = static_cast<const char*>(std::memchr(_d + _pos, '\n', _n - _pos));
                    if (!q) {
                        _advance(_n);
                        continue;
                    }
                    _advance(size_t(q - _d) + 1);
                    _newline();
                    _state = State::line_start;
                    continue;
                }
            }
        }
    }
}

namespace sgcl::inline v1::encoding {
    auto detail::CsvReaderState::_fail(errc code, std::string detail, uint32_t back) noexcept -> Step {
        error e(code, _base + _pos - back, string(detail));
        e.set_position(_line, _column - back);
        _error = std::move(e);
        return Step::failed;
    }
}

namespace sgcl::inline v1::encoding {
    void detail::CsvReaderState::_take_header(const optional<row>& r) noexcept {
        if (!r) {
            return;
        }
        auto h = make_tracked<detail::CsvHeader>();
        vector<string> names;
        names.reserve(r->size());
        for (size_t i = 0; i < r->size(); ++i) {
            string name((*r)[i]);
            names.push_back(name);
            h->index.try_emplace(name, uint32_t(i));
        }
        h->names = sgcl::detail::VectorRelease::release(names);
        _header = tracked_ptr<const detail::CsvHeader>(std::move(h));
        if (CsvTypedColumns* typed = _typed_on_stack ? _typed_on_stack : _typed_columns.get()) {
            typed->of = nullptr;
            typed->table = nullptr;
        }
    }
}

namespace sgcl::inline v1::encoding {
    auto detail::CsvReaderState::co_read_header(tracked_ptr<CsvReaderState> keep) noexcept -> async::task<optional<row>> {
        (void)keep;   // the handle's word: the state lives while the task runs
        auto r = co_await co_next({});
        _take_header(r);
        co_return r;
    }
}

namespace sgcl::inline v1::encoding {
    auto detail::CsvReaderState::co_next(tracked_ptr<CsvReaderState> keep) noexcept -> async::task<optional<row>> {
        (void)keep;   // the handle's word: the state lives while the task runs
        for (;;) {
            Step s = _step();
            if (s == Step::more) {
                auto room = _room();
                _received(co_await _in.async_read(room));
                continue;
            }
            co_return _result(s);
        }
    }
}

namespace sgcl::inline v1::encoding {
    auto detail::CsvReaderState::next() -> optional<row> {
        for (;;) {
            Step s = _step();
            if (s == Step::more) {
                auto room = _room();
                _received(detail::refill(_in, room));   // over a bouncing source, its async_read on the block
                continue;
            }
            return _result(s);
        }
    }
}

namespace sgcl::inline v1::encoding {
    // A record as a value of the program, from the fields of the record just
    // read (no row is made): the columns of its type's fields found once for
    // the type and kept (read<T>)
    bool detail::CsvReaderState::_typed(void* value, const ValueOps* type, CallView view) {
        if (_typed_into(value, type, view)) {
            return true;
        }
        _let_go_room();   // an error the reader keeps: the work ended (RULES 3.6 e)
        return false;
    }

    bool detail::CsvReaderState::_typed_into(void* value, const ValueOps* type, CallView view) {
        if (!_counted() || !_bounded() || !_fits()) {
            return false;
        }
        CsvTypedColumns* here = _typed_on_stack;
        if (!here) {
            if (!_typed_columns) {
                _typed_columns = tracked_ptr<CsvTypedColumns>(make_tracked<CsvTypedColumns>());
            }
            here = _typed_columns.get();
        }
        CsvTypedColumns& typed = *here;   // the state holds it, or the parse's stack
        const detail::MapperTable* table = view.table;
        if (!table) {
            if (!type->default_view) {
                error e(errc::unsupported_value, _base + _pos, string(detail::no_view_message(type)));
                e.set_position(_record_line, 1);
                _error = std::move(e);
                return false;
            }
            // the list kept from record to record: no allocation a record
            // for a type described object by object
            table = type->default_view(value, &typed.fields);
        }
        const detail::MapperTable& list = *table;
        if (typed.of != type || typed.table != table || typed.columns.size() != list.size()) {
            typed.columns.clear();
            for (auto& f : list) {
                auto it = (f.flags & detail::NoSet) ? _header->index.end() : _header->index.find(string(f.name));
                typed.columns.push_back(it == _header->index.end() ? UINT32_MAX : it->second);
            }
            typed.of = type;
            typed.table = table;
        }
        size_t count = _meta.size() / 2;
        for (size_t k = 0; k < list.size(); ++k) {
            auto& f = list[k];
            uint32_t c = typed.columns[k];
            if (c == UINT32_MAX || c >= count) {
                if ((f.flags & detail::Required) && !(f.flags & detail::NoSet)) {
                    error e(errc::missing_field, _base + _pos, string("missing column"));
                    e.set_position(_record_line, 1);
                    e.set_path(string("/" + std::string(f.name)));
                    _error = std::move(e);
                    return false;
                }
                continue;
            }
            uint32_t from = c ? _meta[(c - 1) * 2] : 0;
            std::string_view field(_text_out.data() + from, _meta[c * 2] - from);
            int s = 0;
            if (!(f.flags & (detail::SetsThrough | detail::Viewed))) [[likely]] {
                s = detail::csv_set_field(f.at(value), f.ops, list, f, field, nullptr);
            } else {
                const detail::MapperTable* cell = (f.flags & detail::Viewed) ? list.accessors[f.accessor - 1].view : nullptr;
                auto fill = [&](void* v, const detail::ValueOps* o) -> bool {
                    s = detail::csv_set_field(v, o, list, f, field, cell);
                    return s == 0;
                };
                std::string refused;
                if (detail::fill_entry(list, f, value, fill, refused) == detail::SetRefused) {
                    error e(errc::invalid_value, _base + _pos, string(refused.empty() ? std::string("the value was refused") : refused));
                    const auto [line, column] = _place(c);
                    e.set_position(line, column);
                    e.set_path(string("/" + std::string(f.name)));
                    _error = std::move(e);
                    return false;
                }
            }
            if (s) {
                errc code = s == 2 ? errc::out_of_range : s == 3 ? errc::unsupported_value : errc::type_mismatch;
                std::string what = s == 3 ? "a field CSV has no text for" : s == 2 ? "\"" + std::string(field.substr(0, 40)) + "\" is out of the field's range" : "\"" + std::string(field.substr(0, 40)) + "\" is not " + f.ops->name;
                error e(code, _base + _pos, string(what));
                const auto [line, column] = _place(c);
                e.set_position(line, column);
                e.set_path(string("/" + std::string(f.name)));
                _error = std::move(e);
                return false;
            }
        }
        return true;
    }
}

namespace sgcl::inline v1::encoding {
    namespace detail {
        // The records of a parse into the sink, to the end or the first error
        static optional<csv::error> csv_parse_with(CsvReaderState& r, const CsvSink& sink) {
            while (CsvReaderAccess::record(r)) {
                void* v = sink.emplace(sink.out);
                if (!r._typed(v, sink.type, sink.view)) {
                    sink.drop(sink.out);
                    break;
                }
            }
            return r._error;
        }

        bool CsvReaderAccess::record(CsvReaderState& s) {
            using Step = CsvReaderState::Step;
            if (!s._header) {
                s.read_header();
                if (!s._header) {
                    return false;
                }
            }
            for (;;) {
                Step st = s._step();
                if (st == Step::more) {
                    auto room = s._room();
                    s._received(refill(s._in, room));   // over a bouncing source, its async_read on the block
                    continue;
                }
                if (st != Step::record) {
                    s._let_go_room();   // the end, or an error the reader keeps: the work ended (RULES 3.6 e)
                    return false;
                }
                return true;
            }
        }

        void CsvReaderAccess::report(const CsvReaderState& s, BlockReport& r) noexcept {
            s._text_out.report(r);
            s._meta.report(r);
        }

        bool CsvReaderAccess::needs_header(const CsvReaderState& s) noexcept {
            return !s._header;
        }

        auto CsvReaderAccess::async_header(const tracked_ptr<CsvReaderState>& s) -> async::task<optional<csv::row>> {
            return s->co_read_header(s);
        }

        auto CsvReaderAccess::step(CsvReaderState& s) noexcept -> Typed {
            using Step = CsvReaderState::Step;
            Step st = s._step();
            if (st == Step::end || st == Step::failed) {
                s._let_go_room();   // the end, or an error the reader keeps: the work ended (RULES 3.6 e)
                return Typed::stop;
            }
            return st == Step::more ? Typed::more : Typed::ready;
        }

        slice<byte> CsvReaderAccess::room(CsvReaderState& s) noexcept {
            return s._room();
        }

        void CsvReaderAccess::received(CsvReaderState& s, const expected<size_t, io::error>& r) noexcept {
            s._received(r);
        }

        const io::reader& CsvReaderAccess::source(const CsvReaderState& s) noexcept {
            return s._in;
        }

        bool CsvReaderAccess::typed(CsvReaderState& s, void* value, const ValueOps* type, CallView view) {
            return s._typed(value, type, view);
        }

        optional<csv::error> CsvReaderAccess::parse_typed(string_view text, const csv::options& o, const CsvSink& sink) {
            CsvReaderState r(CsvReaderState::viewed, text, o);   // on this stack: no handle made, the text read where it lies
            CsvTypedColumns typed;
            r._typed_on_stack = &typed;
            return csv_parse_with(r, sink);
        }

        optional<csv::error> CsvReaderAccess::parse_typed(const io::reader& in, const csv::options& o, const CsvSink& sink) {
            CsvReaderState r(in, o);   // on this stack: no handle made
            CsvTypedColumns typed;
            r._typed_on_stack = &typed;
            return csv_parse_with(r, sink);
        }

        // The state of csv::writer: the core its inline writes touch, and
        // the stream and the stage of a task's write
        struct CsvWriterState final : CsvWriterCore {
            CsvWriterState(const io::writer& o, const csv::options& opts) noexcept
            : CsvWriterCore(opts), out(o) {
            }

            // One flush at a time, in order (DESIGN 879): with no task's
            // write in flight, one load of the turn's count and the flush;
            // else the turn waited for, so the text gathered since that
            // write is sent after it, and its failure answered
            expected<void, io::error> flush() {
                if (!turn.idle()) [[unlikely]] {
                    return flush_in_turn();
                }
                return send();
            }

            SGCL_NOINLINE expected<void, io::error> flush_in_turn() {
                if (!turn.enter()) {
                    turn.wait();
                }
                FlushTurn::Held held(turn);
                return send();
            }

            expected<void, io::error> send() {
                if (error) {
                    return io::detail::fail(*error);
                }
                if (!text.empty()) {
                    auto w = out.write(span<const byte>(reinterpret_cast<const byte*>(text.data()), text.size()));
                    if (!w) {
                        error = w.error();
                        text.clear_keeping(0);   // never written now: let go
                        return io::detail::fail(w);
                    }
                    text.clear_keeping(sgcl::config::io_buffer_size);   // room past an io block given back (DESIGN 561 (2), 870): a writer let go of keeps no more
                }
                return {};
            }

            // keep: the handle's word, holding the state while the task runs.
            // The turn held for the whole flush, waited for when a write of
            // an earlier task's flush is in flight (DESIGN 879)
            async::task<expected<void, io::error>> co_flush(tracked_ptr<CsvWriterCore> keep) noexcept {
                (void)keep;
                const bool first = turn.enter();
                FlushTurn::Held held(turn);
                if (!first) [[unlikely]] {
                    (void)co_await turn.acquire();
                }
                if (error) {
                    co_return io::detail::fail(*error);
                }
                if (!text.empty()) {
                    // a copy the write's slice holds: the stream may write on the
                    // pool, past the frame of a task let go of (io::detail::AsyncStage);
                    // what was staged let go of before the write, so what is
                    // written meanwhile is all a later flush finds (DESIGN 879),
                    // room past an io block given back (DESIGN 561 (2), 870): a
                    // writer let go of keeps no more
                    const slice<const byte> staged = stage.stage(span<const byte>(reinterpret_cast<const byte*>(text.data()), text.size()));
                    text.clear_keeping(sgcl::config::io_buffer_size);
                    auto w = co_await out.async_write(staged);
                    stage.done();
                    if (!w) {
                        error = w.error();
                        text.clear_keeping(0);   // never written now: let go
                        co_return io::detail::fail(w);
                    }
                }
                co_return expected<void, io::error>();
            }

            io::writer out;
            io::detail::AsyncStage stage;   // the text a task's write is given
            FlushTurn turn;                 // one flush at a time, in order
        };

        // The options, checked as a reader and a writer check them
        static const csv::options& csv_checked(const csv::options& o) {
            csv_check(o);
            return o;
        }

        static generator<csv::row> csv_rows(tracked_ptr<CsvReaderState> s) {
            while (auto r = s->next()) {
                co_yield std::move(*r);
            }
        }
    }

    // --- the handles ---

    csv::reader::reader(const string& text) noexcept
    : reader(text, options()) {
    }

    csv::reader::reader(const string& text, const options& o)
    : _s(make_tracked<detail::CsvReaderState>(text, detail::csv_checked(o))) {
        _s->make_counted();   // a handle's state: the collector destroys it (DESIGN 1418)
    }

    csv::reader::reader(const io::reader& in)
    : reader(in, options()) {
    }

    csv::reader::reader(const io::reader& in, const options& o)
    : _s((void(io::detail::kept(in, "encoding::csv::reader", "reader")), make_tracked<detail::CsvReaderState>(in, detail::csv_checked(o)))) {
        _s->make_counted();   // a handle's state: the collector destroys it (DESIGN 1418)
    }

    auto csv::reader::read_header() const -> optional<row> {
        return _held()->read_header();
    }

    auto csv::reader::next() const -> optional<row> {
        return _held()->next();
    }

    auto csv::reader::rows() const -> generator<row> {
        return detail::csv_rows(_held());
    }

    auto csv::reader::async_next() const -> async::task<optional<row>> {
        auto& s = _held();
        return s->co_next(s);
    }

    auto csv::reader::async_read_header() const -> async::task<optional<row>> {
        auto& s = _held();
        return s->co_read_header(s);
    }

    auto csv::reader::last_error() const -> const optional<error>& {
        return _held()->last_error();
    }

    slice<const string> csv::reader::header() const {
        return _held()->header();
    }

    uint32_t csv::reader::line() const {
        return _held()->line();
    }

    csv::writer::writer(const io::writer& out)
    : writer(out, options()) {
    }

    csv::writer::writer(const io::writer& out, const options& o)
    : _s((void(io::detail::kept(out, "encoding::csv::writer", "writer")), make_tracked<detail::CsvWriterState>(out, detail::csv_checked(o)))) {
    }

    auto csv::writer::write(std::initializer_list<string> fields) const -> const writer& {
        detail::CsvWriterCore& c = _core();
        if (c.error) {
            return *this;   // nothing more reaches the stream: nothing is gathered
        }
        bool first = true;
        for (auto& f : fields) {
            c.field(f.as_string_view(), first);
            first = false;
        }
        c.end_record();
        return *this;
    }

    auto csv::writer::write(const row& r) const -> const writer& {
        detail::CsvWriterCore& c = _core();
        if (c.error) {
            return *this;
        }
        bool first = true;
        for (auto f : r) {
            c.field(f.as_string_view(), first);
            first = false;
        }
        c.end_record();
        return *this;
    }

    auto csv::writer::flush() const -> expected<void, io::error> {
        return static_cast<detail::CsvWriterState&>(_core()).flush();
    }

    auto csv::writer::async_flush() const -> async::task<expected<void, io::error>> {
        auto& s = io::detail::held(_s, "encoding::csv::writer");
        return static_cast<detail::CsvWriterState&>(*s).co_flush(s);
    }
}
