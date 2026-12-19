//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/compress/tar.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/compress/bzip2.h>
#include <sgcl/compress/detail/block.h>
#include <sgcl/compress/detail/files.h>
#include <sgcl/compress/detail/stream.h>
#include <sgcl/compress/error.h>
#include <sgcl/compress/gzip.h>
#include <sgcl/compress/level.h>
#include <sgcl/compress/lz4.h>
#include <sgcl/compress/tar.h>
#include <sgcl/compress/xz.h>
#include <sgcl/compress/zstd.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/detail/keyed_hash.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/detail/tables.h>
#include <sgcl/io/error.h>
#include <sgcl/io/file.h>
#include <sgcl/io/fs.h>
#include <sgcl/io/functions.h>
#include <sgcl/io/path.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/writer.h>
#include <sgcl/time/datetime.h>
#include <src/compress/tar_state.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::compress::detail {
    bool tar_octal(const uint8_t* p, size_t n, int64_t& out) noexcept {
        size_t b = 0, e = n;
        while (b < e && (p[b] == ' ' || p[b] == 0)) {
            ++b;
        }
        while (e > b && (p[e - 1] == ' ' || p[e - 1] == 0)) {
            --e;
        }
        uint64_t x = 0;
        for (size_t i = b; i < e; ++i) {
            if (p[i] == 0) {
                break;   // the digits end at a NUL inside, as a string field would
            }
            if (p[i] < '0' || p[i] > '7' || (x >> 61)) {
                return false;
            }
            x = x << 3 | uint64_t(p[i] - '0');
        }
        out = int64_t(x);
        return true;
    }

    bool tar_numeric(const uint8_t* p, size_t n, int64_t& out) noexcept {
        if (n && (p[0] & 0x80)) {
            uint8_t inv = (p[0] & 0x40) ? 0xFF : 0;
            uint64_t x = 0;
            for (size_t i = 0; i < n; ++i) {
                uint8_t c = uint8_t(p[i] ^ inv);
                if (i == 0) {
                    c &= 0x7F;
                }
                if (x >> 56) {
                    return false;
                }
                x = x << 8 | c;
            }
            if (x >> 63) {
                return false;
            }
            out = inv ? ~int64_t(x) : int64_t(x);
            return true;
        }
        return tar_octal(p, n, out);
    }

    bool tar_decimal(std::string_view s, int64_t& out) noexcept {
        bool negative = false;
        if (!s.empty() && (s[0] == '-' || s[0] == '+')) {
            negative = s[0] == '-';
            s.remove_prefix(1);
        }
        if (s.empty()) {
            return false;
        }
        uint64_t x = 0;
        for (char c : s) {
            if (c < '0' || c > '9') {
                return false;
            }
            if (x > (uint64_t(INT64_MAX) + 1 - uint64_t(c - '0')) / 10) {
                return false;
            }
            x = x * 10 + uint64_t(c - '0');
        }
        if (!negative && x > uint64_t(INT64_MAX)) {
            return false;
        }
        out = negative ? int64_t(0 - x) : int64_t(x);
        return true;
    }

    bool tar_pax_time(std::string_view s, time::datetime& out) noexcept {
        auto dot = s.find('.');
        std::string_view whole = s.substr(0, dot);
        int64_t seconds;
        if (!tar_decimal(whole, seconds)) {
            return false;
        }
        int64_t nanos = 0;
        if (dot != std::string_view::npos) {
            std::string_view frac = s.substr(dot + 1);
            int digits = 0;
            for (char c : frac) {
                if (c < '0' || c > '9') {
                    return false;
                }
                if (digits < 9) {
                    nanos = nanos * 10 + (c - '0');
                    ++digits;
                }
            }
            for (; digits < 9; ++digits) {
                nanos *= 10;
            }
            if (whole[0] == '-') {
                nanos = -nanos;
            }
        }
        out = tar_time(seconds, nanos);
        return true;
    }

    std::string tar_format_pax_time(int64_t ns) noexcept {
        int64_t seconds = tar_floor_div(ns, 1000000000);
        // the fraction as the remainder brought into [0, 1e9): no product
        // of the seconds that could overflow near the ends of the range
        int64_t frac = ((ns % 1000000000) + 1000000000) % 1000000000;
        if (frac == 0) {
            return std::to_string(seconds);
        }
        std::string s;
        if (seconds < 0) {
            s = "-";
            seconds = -(seconds + 1);
            frac = 1000000000 - frac;
        }
        s += std::to_string(seconds);
        std::string f = std::to_string(frac);
        s += '.';
        s.append(9 - f.size(), '0');
        s += f;
        while (s.back() == '0') {
            s.pop_back();
        }
        return s;
    }

    bool tar_parse_records(const uint8_t* p, size_t n, TarRecords& out) noexcept {
        KeyIndex index;
        std::string_view s(reinterpret_cast<const char*>(p), n);
        while (!s.empty()) {
            auto space = s.find(' ');
            // at most 19 digits: a longer number could wrap in 64 bits (Go and Python refuse it too)
            if (space == std::string_view::npos || space == 0 || space > 19) {
                return false;
            }
            uint64_t len = 0;
            for (size_t i = 0; i < space; ++i) {
                if (s[i] < '0' || s[i] > '9') {
                    return false;
                }
                len = len * 10 + uint64_t(s[i] - '0');
            }
            if (len < 5 || len > s.size() || len <= space + 1) {
                return false;
            }
            std::string_view record = s.substr(space + 1, size_t(len) - space - 2);
            if (s[size_t(len) - 1] != '\n') {
                return false;
            }
            auto eq = record.find('=');
            if (eq == std::string_view::npos) {
                return false;
            }
            std::string_view k = record.substr(0, eq), v = record.substr(eq + 1);
            if (!tar_valid_record(k, v)) {
                return false;
            }
            auto [at, inserted] = index.insert(k, out.size());
            if (inserted) {
                out.emplace_back(std::string(k), std::string(v));
            } else {
                out[at].second = std::string(v);
            }
            s.remove_prefix(size_t(len));
        }
        return true;
    }

    namespace {
        // A string's block past its inline room
        size_t string_heap(const std::string& s) noexcept {
            return s.capacity() > std::string().capacity() ? s.capacity() + 1 : 0;
        }
    }

    // heap follows every string taken or let go of, at its own step (a
    // record's key in the list and in the index, its value): no walk but
    // the compaction's, which walks what it moves anyway
    void TarGlobals::merge(TarRecords& r) {
        for (auto& [k, v] : r) {
            auto it = index.find(std::string_view(k));
            if (it != index.end()) {
                auto& g = records[it->second];
                bytes -= g.first.size() + g.second.size();
                if (!v.empty()) {
                    heap -= string_heap(g.second);
                    g.second = std::move(v);
                    heap += string_heap(g.second);
                    bytes += g.first.size() + g.second.size();
                    continue;
                }
                g.second.clear();   // taken away: the place left (its blocks kept until the compaction), out of the index
                --live;
                heap -= string_heap(it->first);
                index.erase(it);
                continue;
            }
            if (v.empty()) {
                continue;   // nothing to take away
            }
            // a key taken away and given again goes last, as a new one
            bytes += k.size() + v.size();
            ++live;
            heap += string_heap(index.emplace(k, records.size()).first->first);
            records.emplace_back(std::move(k), std::move(v));
            heap += string_heap(records.back().first) + string_heap(records.back().second);
        }
        if (records.size() > 2 * live + 16) {
            TarRecords kept;
            kept.reserve(live);
            for (auto& g : records) {
                if (!g.second.empty()) {
                    kept.push_back(std::move(g));
                }
            }
            records = std::move(kept);
            index.clear();
            heap = 0;
            for (size_t i = 0; i < records.size(); ++i) {
                heap += string_heap(index.emplace(records[i].first, i).first->first) + string_heap(records[i].first) + string_heap(records[i].second);
            }
        }
    }

    void tar_append_record(std::string& out, std::string_view k, std::string_view v) noexcept {
        size_t size = k.size() + v.size() + 3;   // ' ', '=', '\n'
        size_t digits = std::to_string(size).size();
        size_t total = size + digits;
        if (std::to_string(total).size() != digits) {
            ++total;
        }
        out += std::to_string(total);
        out += ' ';
        out.append(k);
        out += '=';
        out.append(v);
        out += '\n';
    }

    bool tar_is_ascii(std::string_view s) noexcept {
        for (char c : s) {
            if (uint8_t(c) >= 0x80) {
                return false;
            }
        }
        return true;
    }
}

namespace sgcl::inline v1::compress::tar {
    bool entry::is_local() const noexcept {
        std::string_view n = name.as_string_view();
        if (!compress::detail::tar_is_local(n)) {
            return false;
        }
        std::string_view l = link_name.as_string_view();
        if (type == tar::kind::symlink) {
            if (l.empty() || l[0] == '/') {
                return false;
            }
            // the target is found from the link's directory ("a/link/" is
            // the link "a/link")
            std::string_view link = n;
            while (!link.empty() && link.back() == '/') {
                link.remove_suffix(1);
            }
            auto slash = link.rfind('/');
            std::string joined(slash == std::string_view::npos ? std::string_view() : link.substr(0, slash + 1));
            joined.append(l);
            return compress::detail::tar_is_local(joined);
        }
        if (type == tar::kind::hardlink) {
            return compress::detail::tar_is_local(l);
        }
        return true;
    }

}

namespace sgcl::inline v1::compress {
    auto detail::TarReaderState::_result(Step s) -> expected<optional<entry>, error> {
        switch (s) {
            case Step::found:
                return optional<entry>(std::move(_found));
            case Step::end:
                _let_go();   // the archive ended
                return optional<entry>();
            default:
                if (_stopped) {
                    _let_go();   // a failure that stops the reader
                }
                return unexpected<error>(*_error);
        }
    }

    auto detail::TarReaderState::next() -> expected<optional<entry>, error> {
        for (;;) {
            Step s = _step();
            if (s != Step::need) {
                return _result(s);
            }
            _fill();
        }
    }

    auto detail::TarReaderState::co_next(tracked_ptr<TarReaderState> keep) noexcept -> async::task<expected<optional<entry>, error>> {
        for (;;) {
            Step s = _step();
            if (s != Step::need) {
                co_return _result(s);
            }
            co_await _async_fill();
        }
    }

    auto detail::TarReaderState::read(span<byte> out) -> expected<size_t, io::error> {
        if (_stopped) {
            return io::detail::fail(_stream_error());
        }
        if (_phase != Phase::data || _remaining == 0 || out.empty()) {
            return size_t(0);
        }
        size_t want = size_t(std::min<uint64_t>(out.size(), _remaining));
        if (size_t n = _hand_out(out, want)) {
            return n;
        }
        if (_source_ended) {
            _truncated();
            return _read_failed();
        }
        if (source_bounces(_in, want)) [[unlikely]] {
            return _read_waited(out, want);
        }
        auto r = _in.read(out.first(want));
        return _took_data(r, want);
    }

    // Over a source that bounces, the caller's memory is not handed on: a
    // bounce would make a block of the request for every piece the source
    // gives, and read_all's or read_full's loop over read would grow with
    // the square of the entry. The buffer is filled by the source's task
    // (the buffer managed, its one block for the whole archive) and the
    // data handed out of it, a copy, as io's bounce copies out of its block
    auto detail::TarReaderState::_read_waited(span<byte> out, size_t want) -> expected<size_t, io::error> {
        _fill_waited();
        if (_stopped) {
            return _read_failed();
        }
        if (size_t n = _hand_out(out, want)) {
            return n;
        }
        _truncated();   // the source ended within the entry's data
        return _read_failed();
    }

    auto detail::TarReaderState::co_read(tracked_ptr<TarReaderState> keep, slice<byte> out) noexcept -> async::task<expected<size_t, io::error>> {
        if (_stopped) {
            co_return io::detail::fail(_stream_error());
        }
        if (_phase != Phase::data || _remaining == 0 || out.empty()) {
            co_return size_t(0);
        }
        size_t want = size_t(std::min<uint64_t>(out.size(), _remaining));
        if (size_t n = _hand_out(out, want)) {
            co_return n;
        }
        if (_source_ended) {
            _truncated();
            co_return _read_failed();
        }
        auto r = co_await _in.async_read(out.first(want));
        co_return _took_data(r, want);
    }

    void detail::TarReaderState::_let_go() noexcept {
        _buf.release();
        _b = _e = 0;
        _long_name = string();
        _long_link = string();
        _local = TarRecords();
        _globals = TarGlobals();
        _note_records();
        _engine = false;
    }

    size_t detail::TarReaderState::_records_bytes() const noexcept {
        using Record = TarRecords::value_type;
        auto heap = [](const std::string& s) noexcept {
            return s.capacity() > std::string().capacity() ? s.capacity() + 1 : 0;
        };
        size_t n = _local.capacity() * sizeof(Record);
        for (const auto& [k, v] : _local) {
            n += heap(k) + heap(v);
        }
        // the list, the blocks of its keys and values and of the index's
        // keys (TarGlobals::heap), the index's nodes and buckets
        n += _globals.records.capacity() * sizeof(Record) + _globals.heap +
             _globals.index.size() * (sizeof(std::pair<const std::string, size_t>) + 2 * sizeof(void*)) + _globals.index.bucket_count() * sizeof(void*);
        return n;
    }

    void detail::TarReaderState::_close() noexcept {
        _let_go();
        if (!_stopped) {
            error e(io::error(io::errc::closed, "read", "tar"), 0);
            _error = std::move(ErrorAccess::without_place(e));
            _stopped = true;
            _phase = Phase::ended;
        }
    }

    auto detail::TarReaderState::_stream_error() const noexcept -> io::error {
        if (_error && _error->io_error()) {
            return *_error->io_error();
        }
        std::string where = "tar";
        if (!_name.empty()) {
            where += " entry ";
            where += _name.as_string_view();
        }
        return io::error(make_error_code(_error ? _error->code() : errc::corrupt), "read", string(where));
    }

    auto detail::TarReaderState::_took_data(const expected<size_t, io::error>& r, size_t want) noexcept -> expected<size_t, io::error> {
        if (!r) {
            _error = error(r.error(), _at);
            _stopped = true;
            _let_go();   // a failure that stops the reader
            return io::detail::fail(r.error());
        }
        if (*r == 0) {
            _source_ended = true;
            _truncated();
            return _read_failed();
        }
        const size_t n = std::min(*r, want);   // a source that answers past the room: counted within it (review F5)
        _at += n;
        _remaining -= n;
        return n;
    }

    size_t detail::TarReaderState::_make_room() noexcept {
        if (_b) {
            sgcl::detail::move_bytes(_buf.data(), _buf.data() + _b, _e - _b);
            _e -= _b;
            _b = 0;
        }
        size_t want = std::max(BufferBytes, _phase == Phase::special ? size_t(_special_size) : size_t(0));
        if (_buf.size() < want || (_buf.size() > want && _e <= want)) {
            _buf.resize(want, _e);
        }
        return _buf.size() - _e;
    }

    auto detail::TarReaderState::_step() noexcept -> Step {
        for (;;) {
            if (_stopped) {
                return Step::failed;
            }
            switch (_phase) {
                case Phase::ended:
                    return Step::end;
                case Phase::data:
                    _phase = Phase::skip;
                    break;
                case Phase::sparse: {
                    if (_avail() < compress::detail::TarBlock) {
                        if (_source_ended) {
                            return _fail(errc::unexpected_end, compress::detail::tar_entry_text(_name.as_string_view()) + "unexpected end in its sparse map");
                        }
                        return Step::need;
                    }
                    bool more = _buf.data()[_b + 504] != 0;
                    _take(compress::detail::TarBlock);
                    if (!more) {
                        _phase = Phase::skip;
                    }
                    break;
                }
                case Phase::skip: {
                    size_t n = size_t(std::min<uint64_t>(_avail(), _remaining));
                    _take(n);
                    _remaining -= n;
                    if (_remaining) {
                        if (_source_ended) {
                            return _fail(errc::unexpected_end, compress::detail::tar_entry_text(_name.as_string_view()) + "unexpected end of data");
                        }
                        return Step::need;
                    }
                    n = size_t(std::min<uint64_t>(_avail(), _padding));
                    _take(n);
                    _padding -= n;
                    if (_padding) {
                        if (_source_ended) {
                            // the padding cut short: the end of the archive, as Go takes it
                            _phase = Phase::ended;
                            return Step::end;
                        }
                        return Step::need;
                    }
                    _phase = Phase::header;
                    break;
                }
                case Phase::header: {
                    if (_avail() < compress::detail::TarBlock) {
                        if (!_source_ended) {
                            return Step::need;
                        }
                        if (_avail() == 0) {
                            _phase = Phase::ended;
                            return Step::end;
                        }
                        return _fail(errc::unexpected_end, "tar: unexpected end in a header");
                    }
                    if (auto s = _header(_buf.data() + _b)) {
                        return *s;
                    }
                    break;
                }
                case Phase::special: {
                    if (_avail() < _special_size) {
                        if (_source_ended) {
                            return _fail(errc::unexpected_end, "tar: unexpected end in an extended header");
                        }
                        return Step::need;
                    }
                    if (auto s = _special(_buf.data() + _b, size_t(_special_size))) {
                        return *s;
                    }
                    _take(size_t(_special_size));
                    _remaining = 0;
                    _padding = compress::detail::tar_padding(_special_size);
                    _phase = Phase::skip;
                    break;
                }
            }
        }
    }

    auto detail::TarReaderState::_special(const uint8_t* p, size_t n) noexcept -> optional<Step> {
        switch (_special_flag) {
            case 'x': {
                compress::detail::TarRecords r;
                if (!compress::detail::tar_parse_records(p, n, r)) {
                    return _fail(errc::invalid_header, "tar: malformed pax record");
                }
                _local = std::move(r);   // a second extended header before an entry replaces the first, as Go takes it
                _note_records();
                return nullopt;
            }
            case 'g': {
                compress::detail::TarRecords r;
                if (!compress::detail::tar_parse_records(p, n, r)) {
                    return _fail(errc::invalid_header, "tar: malformed pax record in a global header");
                }
                // an empty value takes the global record away
                _globals.merge(r);
                _note_records();
                if (_globals.bytes > compress::detail::TarMaxSpecial) {
                    return _fail(errc::too_large, "tar: global pax records longer than 1 MiB");
                }
                return nullopt;
            }
            case 'L':
                _long_name = string(compress::detail::tar_string(p, n));
                return nullopt;
            default:
                _long_link = string(compress::detail::tar_string(p, n));
                return nullopt;
        }
    }

    auto detail::TarReaderState::_header(const uint8_t* h) noexcept -> optional<Step> {
        if (std::all_of(h, h + compress::detail::TarBlock, [](uint8_t c) { return c == 0; })) {
            _take(compress::detail::TarBlock);
            if (_zero_block) {
                _phase = Phase::ended;
                return Step::end;
            }
            _zero_block = true;
            return nullopt;
        }
        if (_zero_block) {
            return _fail(errc::invalid_header, "tar: a header after a block of zeros");
        }
        int64_t sum;
        if (!compress::detail::tar_octal(h + 148, 8, sum)) {
            return _fail(errc::invalid_header, "tar: header checksum not a number");
        }
        int64_t unsigned_sum = 0, signed_sum = 0;
        for (size_t i = 0; i < compress::detail::TarBlock; ++i) {
            uint8_t c = i >= 148 && i < 156 ? uint8_t(' ') : h[i];
            unsigned_sum += c;
            signed_sum += int8_t(c);
        }
        if (sum != unsigned_sum && sum != signed_sum) {
            return _fail(errc::invalid_header, "tar: header checksum mismatch");
        }
        Format format = Format::v7;
        if (std::memcmp(h + 257, "ustar\0", 6) == 0) {
            format = std::memcmp(h + 508, "tar\0", 4) == 0 ? Format::star : Format::ustar;
        } else if (std::memcmp(h + 257, "ustar  \0", 8) == 0) {
            format = Format::gnu;
        }
        uint8_t flag = h[156];
        int64_t size;
        if (!compress::detail::tar_numeric(h + 124, 12, size)) {
            return _fail(errc::invalid_header, "tar: size not a number");
        }
        if (size < 0) {
            return _fail(errc::invalid_header, "tar: negative size");
        }
        if (flag == 'x' || flag == 'g' || flag == 'L' || flag == 'K') {
            if (uint64_t(size) > compress::detail::TarMaxSpecial) {
                return _fail(errc::too_large, flag == 'L' || flag == 'K' ? "tar: GNU long name longer than 1 MiB" : "tar: pax header longer than 1 MiB");
            }
            _take(compress::detail::TarBlock);
            _special_flag = flag;
            _special_size = uint64_t(size);
            _phase = Phase::special;
            return nullopt;
        }
        return _entry(h, format, flag, size);
    }

    auto detail::TarReaderState::_entry(const uint8_t* h, Format format, uint8_t flag, int64_t size) noexcept -> optional<Step> {
        entry e;
        std::string name(compress::detail::tar_string(h, 100));
        std::string link(compress::detail::tar_string(h + 157, 100));
        std::string uname, gname;
        int64_t mode, uid, gid, mtime, major = 0, minor = 0;
        if (!compress::detail::tar_numeric(h + 100, 8, mode) || !compress::detail::tar_numeric(h + 108, 8, uid) || !compress::detail::tar_numeric(h + 116, 8, gid) || !compress::detail::tar_numeric(h + 136, 12, mtime)) {
            return _fail(errc::invalid_header, compress::detail::tar_entry_text(name) + "a numeric field of its header not a number");
        }
        e.modified = compress::detail::tar_time(mtime, 0);
        if (format != Format::v7) {
            uname = compress::detail::tar_string(h + 265, 32);
            gname = compress::detail::tar_string(h + 297, 32);
            if (!compress::detail::tar_numeric(h + 329, 8, major) || !compress::detail::tar_numeric(h + 337, 8, minor)) {
                return _fail(errc::invalid_header, compress::detail::tar_entry_text(name) + "a device number not a number");
            }
            std::string prefix;
            if (format == Format::ustar) {
                prefix = compress::detail::tar_string(h + 345, 155);
            } else if (format == Format::star) {
                prefix = compress::detail::tar_string(h + 345, 131);
                int64_t a = 0, c = 0;
                if ((h[476] && !compress::detail::tar_numeric(h + 476, 12, a)) || (h[488] && !compress::detail::tar_numeric(h + 488, 12, c))) {
                    return _fail(errc::invalid_header, compress::detail::tar_entry_text(name) + "a time of its star header not a number");
                }
                if (h[476]) {
                    e.accessed = compress::detail::tar_time(a, 0);
                }
                if (h[488]) {
                    e.changed = compress::detail::tar_time(c, 0);
                }
            } else {
                // GNU's times, when there are any. Go before 1.8 wrote
                // a ustar prefix there in a GNU header: text that is no
                // number is taken as that prefix, as Go takes it now.
                int64_t a = 0, c = 0;
                bool ok = (!h[345] || compress::detail::tar_numeric(h + 345, 12, a)) && (!h[357] || compress::detail::tar_numeric(h + 357, 12, c));
                if (ok && h[345]) {
                    e.accessed = compress::detail::tar_time(a, 0);
                }
                if (ok && h[357]) {
                    e.changed = compress::detail::tar_time(c, 0);
                }
                if (!ok && compress::detail::tar_is_ascii(compress::detail::tar_string(h + 345, 155))) {
                    prefix = compress::detail::tar_string(h + 345, 155);
                }
            }
            if (!prefix.empty()) {
                name = prefix + "/" + name;
            }
        }
        if (major < 0 || major > int64_t(UINT32_MAX) || minor < 0 || minor > int64_t(UINT32_MAX)) {
            return _fail(errc::invalid_header, compress::detail::tar_entry_text(name) + "a device number out of range");
        }

        // the pax records: the global ones in their order, an entry's
        // own over them in their place, then the entry's others; an
        // empty value leaves the header's field as it is. The copies of
        // the global records are held to the archive's size
        // (TarGlobalCopyRatio): checked once an entry, before the copy
        if (_globals.live) {
            const uint64_t allowed = compress::detail::TarGlobalCopyRatio * (_at + compress::detail::TarBlock) + compress::detail::TarMaxSpecial;
            _globals_copied += _globals.cost();
            if (_globals_copied > allowed) {
                return _fail(errc::too_large, compress::detail::tar_entry_text(name) + "global pax records copied into more entries than the archive's size allows");
            }
        }
        sgcl::detail::KeyIndex own;   // the entry's own records by key (views of _local's strings, unchanged below)
        for (size_t i = 0; i < _local.size(); ++i) {
            own.insert(std::string_view(_local[i].first), i);
        }
        std::vector<uint8_t> applied(_local.size(), 0);
        bool sparse = false;
        std::string sparse_name;
        // one record into the entry's fields or its pax; false for a value not valid
        auto apply = [&](const std::string& k, const std::string& v) -> bool {
            if (v.empty()) {
                return true;
            }
            bool ok = true;
            if (k == "path") {
                name = v;
            } else if (k == "linkpath") {
                link = v;
            } else if (k == "uname") {
                uname = v;
            } else if (k == "gname") {
                gname = v;
            } else if (k == "uid") {
                ok = compress::detail::tar_decimal(v, uid);
            } else if (k == "gid") {
                ok = compress::detail::tar_decimal(v, gid);
            } else if (k == "size") {
                ok = compress::detail::tar_decimal(v, size) && size >= 0;
            } else if (k == "mtime") {
                ok = compress::detail::tar_pax_time(v, e.modified);
            } else if (k == "atime") {
                time::datetime t;
                ok = compress::detail::tar_pax_time(v, t);
                e.accessed = t;
            } else if (k == "ctime") {
                time::datetime t;
                ok = compress::detail::tar_pax_time(v, t);
                e.changed = t;
            } else if (k.starts_with("GNU.sparse.")) {
                sparse = true;
                if (k == "GNU.sparse.name") {
                    sparse_name = v;   // the file's name, the header's being GNUSparseFile.0/...
                }
            } else {
                e.pax.push_back(pair<string, string>(string(k), string(v)));
            }
            return ok;
        };
        auto invalid = [&](const std::string& k) noexcept {
            return _fail(errc::invalid_header, compress::detail::tar_entry_text(name) + "pax record " + k + " not a valid value");
        };
        for (auto& [k, v] : _globals.records) {
            if (v.empty()) {
                continue;   // taken away
            }
            const size_t* i = own.find(k);
            if (i) {
                applied[*i] = 1;
            }
            if (!apply(k, i ? _local[*i].second : v)) {
                return invalid(k);
            }
        }
        for (size_t i = 0; i < _local.size(); ++i) {
            if (!applied[i] && !apply(_local[i].first, _local[i].second)) {
                return invalid(_local[i].first);
            }
        }
        _local.clear();
        _note_records();
        // GNU's long names over everything
        if (!_long_name.empty()) {
            name = std::string(_long_name.as_string_view());
        }
        if (!_long_link.empty()) {
            link = std::string(_long_link.as_string_view());
        }
        _long_name = string();
        _long_link = string();

        _take(compress::detail::TarBlock);
        _name = string(name);
        switch (flag) {
            case '1': e.type = tar::kind::hardlink; break;
            case '2': e.type = tar::kind::symlink; break;
            case '3': e.type = tar::kind::char_device; break;
            case '4': e.type = tar::kind::block_device; break;
            case '5': case 'D': e.type = tar::kind::directory; break;
            case '6': e.type = tar::kind::fifo; break;
            case 0: e.type = !name.empty() && name.back() == '/' ? tar::kind::directory : tar::kind::file; break;   // v7 marks a directory by its slash
            default: e.type = tar::kind::file; break;
        }
        // the types that are a header alone have no data, whatever their size says
        bool header_only = flag >= '1' && flag <= '6';
        _remaining = header_only ? 0 : uint64_t(size);
        _padding = compress::detail::tar_padding(_remaining);
        if (flag == 'S' || flag == 'M' || sparse) {
            // stepped over by the next call: the extension blocks of a
            // GNU sparse map first, then the data
            if (!sparse_name.empty()) {
                _name = string(sparse_name);
            }
            _phase = format == Format::gnu && flag == 'S' && h[482] ? Phase::sparse : Phase::skip;
            return _fail(errc::unsupported, compress::detail::tar_entry_text(_name.as_string_view()) + (flag == 'M' ? "GNU multi-volume parts are not supported" : "sparse files are not supported"), false);
        }
        // a GNU dump directory's data (the names in it, for an
        // incremental dump) is no file's: stepped over, as a
        // directory has none
        bool dump_dir = flag == 'D';
        e.name = string(name);
        e.link_name = string(link);
        e.size = dump_dir ? 0 : _remaining;
        e.mode = io::permissions(unsigned(uint64_t(mode) & 07777));
        e.uid = uid;
        e.gid = gid;
        e.user_name = string(uname);
        e.group_name = string(gname);
        e.dev_major = uint32_t(major);
        e.dev_minor = uint32_t(minor);
        _found = std::move(e);
        _phase = dump_dir ? Phase::skip : Phase::data;
        return Step::found;
    }

    auto detail::TarWriterState::co_write_header(tracked_ptr<TarWriterState> keep, entry e) noexcept -> async::task<expected<void, error>> {
        if (_header_kept(e) || co_await _async_drain()) {
            co_return unexpected<error>(*_error);
        }
        co_return expected<void, error>();
    }

    auto detail::TarWriterState::co_write(tracked_ptr<TarWriterState> keep, slice<const byte> data) noexcept -> async::task<expected<size_t, io::error>> {
        if (auto x = _check_write(data.size())) {
            co_return io::detail::fail(*x);
        }
        if (data.empty()) {
            co_return size_t(0);
        }
        co_return _wrote(co_await _out.async_write(data), data.size());
    }

    auto detail::TarWriterState::co_close(tracked_ptr<TarWriterState> keep) noexcept -> async::task<expected<void, io::error>> {
        _close_ran = true;
        if (auto x = _check_close()) {
            co_return x->ok ? expected<void, io::error>() : io::detail::fail(x->e);
        }
        if (auto x = co_await _async_drain()) {
            co_return io::detail::fail(*x);
        }
        _closed = true;
        _release();
        co_return expected<void, io::error>();
    }

    void detail::TarWriterState::_release() noexcept {
        _names.clear();
        _pending = ManagedOutput();
        _engine = false;
    }

    auto detail::TarWriterState::_check_write(size_t n) noexcept -> optional<io::error> {
        if (_error) {
            return _stream_error;
        }
        if (_closed) {
            return _keep(io::error(io::errc::closed, "write", "tar"));
        }
        if (n > _remaining) {
            // before any header there is no entry to name ("tar: entry : ..." it said)
            std::string what = _name.empty() ? std::string("tar: a write before any header") : compress::detail::tar_entry_text(_name.as_string_view()) + "a write past its size";
            return _keep(compress::detail::no_place(errc::invalid_argument, string(what)),
                         io::error(make_error_code(errc::invalid_argument), "write", string(_where())));
        }
        return nullopt;
    }

    auto detail::TarWriterState::_check_close() noexcept -> optional<Closing> {
        if (_error) {
            return Closing{false, *_stream_error};
        }
        if (_closed) {
            return Closing{true, {}};
        }
        if (_remaining) {
            return Closing{false, _keep(compress::detail::no_place(errc::invalid_argument, string(compress::detail::tar_entry_text(_name.as_string_view()) + std::to_string(_remaining) + " bytes of its data not written")),
                                        io::error(make_error_code(errc::invalid_argument), "close", string(_where())))};
        }
        _pending.clear();
        _zeros(size_t(_padding) + 2 * compress::detail::TarBlock);
        _padding = 0;
        return nullopt;
    }

    void detail::TarWriterState::_octal(uint8_t* field, size_t width, uint64_t v) noexcept {
        // width - 1 digits and a NUL
        for (size_t i = width - 1; i-- > 0;) {
            field[i] = uint8_t('0' + (v & 7));
            v >>= 3;
        }
        field[width - 1] = 0;
    }

    size_t detail::TarWriterState::_split(std::string_view s) noexcept {
        if (s.size() <= 100) {
            return 0;
        }
        size_t i = std::min<size_t>(155, s.size() - 2);
        for (; i > 0 && s[i] != '/'; --i) {
        }
        return i > 0 && s.size() - i - 1 <= 100 ? i : 0;
    }

    void detail::TarWriterState::_plain(uint8_t* field, size_t width, std::string_view s) noexcept {
        std::string t;
        for (char c : s) {
            if (uint8_t(c) < 0x80 && c != 0) {
                t += c;
            }
        }
        if (t.size() > width) {
            t.resize(width);
            if (t.back() == '/') {
                while (!t.empty() && t.back() == '/') {
                    t.pop_back();
                }
            }
        }
        _text(field, width, t);
    }

    void detail::TarWriterState::_checksum(uint8_t* h) noexcept {
        std::memset(h + 148, ' ', 8);
        unsigned sum = 0;
        for (size_t i = 0; i < compress::detail::TarBlock; ++i) {
            sum += h[i];
        }
        _octal(h + 148, 7, sum);
        h[155] = ' ';
    }

    auto detail::TarWriterState::_header(const entry& e) noexcept -> optional<error> {
        if (_closed) {
            return compress::detail::no_place(io::error(io::errc::closed, "write_header", "tar"));
        }
        if (_remaining) {
            return compress::detail::no_place(errc::invalid_argument, string(compress::detail::tar_entry_text(_name.as_string_view()) + std::to_string(_remaining) + " bytes of its data not written"));
        }
        std::string_view name = e.name.as_string_view(), link = e.link_name.as_string_view(), uname = e.user_name.as_string_view(), gname = e.group_name.as_string_view();
        if (name.empty()) {
            return compress::detail::no_place(errc::invalid_argument, string("tar: an entry with no name"));
        }
        for (auto s : {name, link, uname, gname}) {
            if (s.find('\0') != std::string_view::npos) {
                return _invalid(name, "a NUL in a name");
            }
        }
        if (uint8_t(e.type) > uint8_t(tar::kind::fifo)) {
            return _invalid(name, "an unknown type");
        }
        // what extract refuses is not written either (audit compress-enc 10)
        if (!e.is_local()) {
            return _invalid(name, "a name or a link that leaves the directory (absolute, a '..' above the start, a '\\')");
        }
        bool has_data = e.type == tar::kind::file;
        if (!has_data && e.size) {
            return _invalid(name, "a size for a type that has no data");
        }
        if (e.size > uint64_t(INT64_MAX)) {
            return _invalid(name, "a size past 2^63 - 1");
        }
        if (e.dev_major > compress::detail::TarMaxOctal7 || e.dev_minor > compress::detail::TarMaxOctal7) {
            return _invalid(name, "a device number past 2097151");
        }
        for (size_t i = 0; i < e.pax.size(); ++i) {
            auto k = e.pax[i].first.as_string_view();
            if (!compress::detail::tar_valid_record(k, e.pax[i].second.as_string_view()) || compress::detail::tar_known_key(k) || k.starts_with("GNU.sparse.")) {
                return _invalid(name, "a pax record that is malformed or one of the entry's fields");
            }
            for (size_t j = 0; j < i; ++j) {
                if (e.pax[j].first.as_string_view() == k) {
                    return _invalid(name, "a pax record given twice");
                }
            }
        }
        uint8_t h[compress::detail::TarBlock] = {};
        compress::detail::TarRecords records;
        if (!compress::detail::tar_is_ascii(link) || link.size() > 100) {
            records.emplace_back("linkpath", link);
        }
        _plain(h + 157, 100, link);
        if (e.size > uint64_t(compress::detail::TarMaxOctal11)) {
            records.emplace_back("size", std::to_string(e.size));
        }
        for (auto [key, id] : {pair<const char*, int64_t>("uid", e.uid), pair<const char*, int64_t>("gid", e.gid)}) {
            if (id < 0 || id > compress::detail::TarMaxOctal7) {
                records.emplace_back(key, std::to_string(id));
            }
        }
        for (auto [key, s] : {pair<const char*, std::string_view>("uname", uname), pair<const char*, std::string_view>("gname", gname)}) {
            if (!compress::detail::tar_is_ascii(s) || s.size() > 32) {
                records.emplace_back(key, s);
            }
        }
        int64_t mtime_ns = e.modified.unix_nano();
        int64_t mtime = compress::detail::tar_floor_div(mtime_ns, 1000000000);
        bool mtime_fits = mtime_ns % 1000000000 == 0 && mtime >= 0 && mtime <= compress::detail::TarMaxOctal11;
        if (!mtime_fits) {
            records.emplace_back("mtime", compress::detail::tar_format_pax_time(mtime_ns));
        }
        if (e.accessed) {
            records.emplace_back("atime", compress::detail::tar_format_pax_time(e.accessed->unix_nano()));
        }
        if (e.changed) {
            records.emplace_back("ctime", compress::detail::tar_format_pax_time(e.changed->unix_nano()));
        }
        for (auto& [k, v] : e.pax) {
            records.emplace_back(k.as_string_view(), v.as_string_view());
        }
        // The name: in the name field, or split into the prefix and
        // the name at a slash when there is no extended header anyway;
        // with one, a long name goes into a record, as Go writes it
        size_t split = compress::detail::tar_is_ascii(name) && records.empty() ? _split(name) : 0;
        if (compress::detail::tar_is_ascii(name) && name.size() <= 100) {
            _text(h, 100, name);
        } else if (split) {
            _text(h + 345, 155, name.substr(0, split));
            _text(h, 100, name.substr(split + 1));
        } else {
            records.emplace_back("path", name);
            _plain(h, 100, name);
        }
        // in the order of the keys, as Go writes them
        std::sort(records.begin(), records.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        std::string pax;
        for (auto& [k, v] : records) {
            compress::detail::tar_append_record(pax, k, v);
        }
        if (pax.size() > compress::detail::TarMaxSpecial) {
            return _invalid(name, "pax records longer than 1 MiB");
        }
        // a name or a link's target through a symbolic link of the
        // archive (written before it or after it), as extract refuses
        // them, the name and the target held to 1 MiB above; counted
        // once the header is taken
        using Kind = compress::detail::WrittenNames::Kind;
        const Kind k = e.type == tar::kind::symlink ? Kind::symlink : e.type == tar::kind::hardlink ? Kind::hardlink : Kind::other;
        if (const char* why = _names.take(name, k, link)) {
            return _invalid(name, why);
        }

        int64_t field_mtime = mtime >= 0 && mtime <= compress::detail::TarMaxOctal11 ? mtime : 0;
        _octal(h + 100, 8, unsigned(e.mode) & 07777);
        _octal(h + 108, 8, uint64_t(e.uid >= 0 && e.uid <= compress::detail::TarMaxOctal7 ? e.uid : 0));
        _octal(h + 116, 8, uint64_t(e.gid >= 0 && e.gid <= compress::detail::TarMaxOctal7 ? e.gid : 0));
        _octal(h + 124, 12, e.size <= uint64_t(compress::detail::TarMaxOctal11) ? e.size : 0);
        _octal(h + 136, 12, uint64_t(field_mtime));
        static constexpr char flags[] = {'0', '5', '2', '1', '3', '4', '6'};
        h[156] = uint8_t(flags[size_t(e.type)]);
        _magic(h);
        _plain(h + 265, 32, uname);
        _plain(h + 297, 32, gname);
        _octal(h + 329, 8, e.dev_major);
        _octal(h + 337, 8, e.dev_minor);
        _checksum(h);

        _pending.clear();
        _zeros(size_t(_padding));
        if (!pax.empty()) {
            // the extended header: named after the entry, in a
            // directory of its own (what a reader of ustar alone
            // unpacks), everything else zero, as Go writes it
            std::string base(name);
            while (base.size() > 1 && base.back() == '/') {
                base.pop_back();
            }
            auto slash = base.find_last_of('/');
            std::string xname = (slash == std::string::npos ? std::string() : base.substr(0, slash + 1)) + "PaxHeaders.0/" + (slash == std::string::npos ? base : base.substr(slash + 1));
            uint8_t x[compress::detail::TarBlock] = {};
            _plain(x, 100, xname);
            _octal(x + 100, 8, 0);
            _octal(x + 108, 8, 0);
            _octal(x + 116, 8, 0);
            _octal(x + 124, 12, pax.size());
            _octal(x + 136, 12, 0);
            x[156] = 'x';
            _magic(x);
            _checksum(x);
            _pending.insert(_pending.end(), x, x + compress::detail::TarBlock);
            _pending.insert(_pending.end(), pax.begin(), pax.end());
            _zeros(size_t(compress::detail::tar_padding(pax.size())));
        }
        _pending.insert(_pending.end(), h, h + compress::detail::TarBlock);
        _name = string(name);
        _remaining = e.size;
        _padding = compress::detail::tar_padding(e.size);
        return nullopt;
    }
}


namespace sgcl::inline v1::compress::detail {
    TarWrap tar_wrap_of(const unsigned char* head, size_t got) noexcept {
        if (got >= 2 && head[0] == 0x1f && head[1] == 0x8b) {
            return TarWrap::gzip;
        }
        if (got >= 6 && head[0] == 0xfd && head[1] == '7' && head[2] == 'z' && head[3] == 'X' && head[4] == 'Z' && head[5] == 0) {
            return TarWrap::xz;
        }
        if (got >= 3 && head[0] == 'B' && head[1] == 'Z' && head[2] == 'h') {
            return TarWrap::bzip2;
        }
        if (got >= 4 && head[0] == 0x28 && head[1] == 0xb5 && head[2] == 0x2f && head[3] == 0xfd) {
            return TarWrap::zstd;
        }
        if (got >= 4 && ((head[0] == 0x04 && head[1] == 0x22 && head[2] == 0x4d && head[3] == 0x18) || (head[0] == 0x02 && head[1] == 0x21 && head[2] == 0x4c && head[3] == 0x18))) {
            return TarWrap::lz4;
        }
        return TarWrap::none;
    }

    expected<TarWrap, error> tar_wrap_of(const io::file& f) {
        if (auto at = f.seek(0); !at) {
            return unexpected(no_place(at.error()));
        }
        unsigned char head[6] = {};
        size_t got = 0;
        while (got < sizeof head) {
            auto n = f.read(span<byte>(reinterpret_cast<byte*>(head + got), sizeof head - got));
            if (!n) {
                return unexpected(error(n.error(), got));
            }
            if (*n == 0) {
                break;
            }
            got += *n;
        }
        return tar_wrap_of(head, got);
    }

    TarWrap tar_wrap_by_name(std::string_view name) noexcept {
        auto ends = [&](std::string_view s) { return name.size() >= s.size() && name.substr(name.size() - s.size()) == s; };
        if (ends(".tar.gz") || ends(".tgz")) {
            return TarWrap::gzip;
        }
        if (ends(".tar.xz") || ends(".txz")) {
            return TarWrap::xz;
        }
        if (ends(".tar.bz2") || ends(".tbz2") || ends(".tbz")) {
            return TarWrap::bzip2;
        }
        if (ends(".tar.zst") || ends(".tzst")) {
            return TarWrap::zstd;
        }
        if (ends(".tar.lz4")) {
            return TarWrap::lz4;
        }
        return TarWrap::none;
    }

    auto TarExtractCheck::operator()(const tar::entry& e, const ArchiveLinks& links) noexcept -> expected<void, error> {
        if (e.type == tar::kind::symlink && e.link_name.size() > MaxTarget) {
            return unexpected(no_place(errc::too_large, string("tar: a link's target of more than 4096 bytes: ") + e.name));
        }
        if (!e.is_local()) {
            return unexpected(no_place(errc::insecure_path, string("tar: an entry's name or link leaves the directory: ") + e.name));
        }
        if (links.through_link(e.name.as_string_view())) {
            return unexpected(no_place(errc::insecure_path, string("tar: an entry's name goes through a symbolic link of the archive: ") + e.name));
        }
        if (max_entries && ++count > max_entries) {
            return unexpected(no_place(errc::too_large, string("tar: more entries than max_entries")));
        }
        // against what is left of the bound: a sum past 2^64 would wrap below it
        if (max_size && e.size > max_size - total) {
            return unexpected(no_place(errc::too_large, string("tar: the files are larger than max_size")));
        }
        total += e.size;
        return {};
    }

    expected<void, error> tar_extract(string_view archive_path, string_view directory, uint64_t max_size, uint64_t max_entries) {
        auto file = io::open(string(archive_path));   // closed before the return: the path's copy beside the open (DESIGN 967)
        if (!file) {
            return unexpected(no_place(file.error()));
        }
        struct Close {
            io::file& f;
            ~Close() {
                (void)f.close();
            }
        } close{*file};
        auto w = tar_wrap_of(*file);
        if (!w) {
            return unexpected(w.error());
        }
        return tar_extract_passes([&](int) -> expected<TarPass, error> {
            if (auto at = file->seek(0); !at) {
                return unexpected(no_place(at.error()));
            }
            return TarPass{tar_input(io::reader(*file), *w), *w != TarWrap::none};
        }, directory, max_size, max_entries);
    }

    expected<void, error> tar_create(string_view directory, string_view archive_path, const optional<compress::level>& level) {
        const TarWrap w = tar_wrap_by_name(archive_path);
        auto tree = list_tree(directory);
        if (!tree) {
            return unexpected(tree.error());
        }
        auto file = io::create(string(archive_path));   // closed before the return: the path's copy beside the system call (DESIGN 967)
        if (!file) {
            return unexpected(no_place(file.error()));
        }
        auto write_all = [&](const io::writer& sink) -> expected<void, error> {
            tar::writer tw(sink);
            for (const auto& t : *tree) {
                tar::entry e;
                e.mode = io::permissions(unsigned(t.mode) & 07777);
                e.modified = datetime_of(t.modified);
                if (t.type == io::file_type::directory) {
                    e.name = string(t.name + "/");
                    e.type = tar::kind::directory;
                } else if (t.type == io::file_type::symlink) {
                    e.name = string(t.name);
                    e.type = tar::kind::symlink;
                    e.link_name = string(t.target);
                } else {
                    e.name = string(t.name);
                    e.size = t.size;
                }
                if (auto h = tw.write_header(e); !h) {
                    return h;
                }
                if (t.type == io::file_type::regular) {
                    auto in = io::open(string(t.path));
                    if (!in) {
                        return unexpected(no_place(in.error()));
                    }
                    auto copied = tw.copy_from(*in);
                    (void)in->close();
                    if (!copied) {
                        return unexpected(archive_error(copied.error()));
                    }
                    if (uint64_t(*copied) != t.size) {   // the file changed while it was read
                        return unexpected(no_place(errc::invalid_argument, string("tar: a file changed size while it was archived: ") + string(t.name)));
                    }
                }
            }
            if (auto c = tw.close(); !c) {
                return unexpected(c.error());   // the archive's kept error
            }
            return {};
        };
        // the archive written through a compressor (a handle: the value
        // binds its state), closed after it
        auto through = [&](const auto& z) -> expected<void, error> {
            auto done = write_all(io::writer(z));
            if (auto c = z.close(); done && !c) {
                done = unexpected(archive_error(c.error()));
            }
            return done;
        };
        const compress::level standard = level.value_or(compress::level());
        expected<void, error> r;
        switch (w) {
            case TarWrap::gzip:
                r = through(gzip::writer(*file, gzip::options{standard, {}}));
                break;
            case TarWrap::xz:
                // xz has no huffman_only: its 0 (audit compress-enc 8)
                r = through(xz::writer(*file, xz::options{.level = standard.value() < 0 ? compress::level(compress::level::store) : standard}));
                break;
            case TarWrap::bzip2:
                r = through(bzip2::writer(*file, bzip2::options{.level = tar_tool_level(level, bzip2::level::standard)}));
                break;
            case TarWrap::zstd:
                r = through(zstd::writer(*file, zstd::options{.level = tar_tool_level(level, zstd::level::standard)}));
                break;
            case TarWrap::lz4:
                r = through(lz4::writer(*file, lz4::options{.level = tar_tool_level(level, lz4::level::standard)}));
                break;
            default:
                r = write_all(io::writer(*file));
                break;
        }
        if (auto c = file->close(); r && !c) {
            r = unexpected(no_place(c.error()));
        }
        if (!r) {
            (void)io::remove(archive_path);   // no half archive left behind
        }
        return r;
    }
}

namespace sgcl::inline v1::compress {
    auto detail::TarReaderState::_fail(errc code, std::string text, bool stop) noexcept -> Step {
        _error = error(code, _at, string(text));
        _stopped = stop;
        return Step::failed;
    }

    auto detail::TarReaderState::_async_fill() noexcept -> async::task<void> {
        size_t room = _make_room();
        _took(co_await _in.async_read(_buf.managed_room(_e, room)), room);   // the read may run on the pool: into managed memory, which the slice holds
    }

    void detail::TarReaderState::_fill_waited() {
        size_t room = _make_room();
        _took(read_waited(_in, _buf.managed_room(_e, room)), room);
    }

    auto detail::TarWriterState::_async_drain() noexcept -> async::task<optional<io::error>> {
        auto w = co_await _out.async_write(_pending.bytes());   // a task's write may run on the pool: the bytes are the managed block's
        co_return _drained(w);
    }
}

namespace sgcl::inline v1::compress::tar {
    // The handles: each operation over the state its word holds, an empty
    // handle's logic_error at the call (an async form's before its task)
    reader::reader(const io::reader& in)
    : _s(make_tracked<compress::detail::TarReaderState>(io::detail::kept_by_stream(in, "compress", "tar", "reader"))) {
    }

    auto reader::next() const -> expected<optional<entry>, error> {
        return io::detail::held(_s, "compress::tar::reader")->next();
    }

    auto reader::async_next() const -> async::task<expected<optional<entry>, error>> {
        const auto& s = io::detail::held(_s, "compress::tar::reader");
        return s->co_next(s);
    }

    auto reader::read(span<byte> out) const -> expected<size_t, io::error> {
        return io::detail::held(_s, "compress::tar::reader")->read(out);
    }

    auto reader::async_read(slice<byte> out) const -> async::task<expected<size_t, io::error>> {
        const auto& s = io::detail::held(_s, "compress::tar::reader");
        return s->co_read(s, std::move(out));
    }

    auto reader::close() const -> expected<void, io::error> {
        return io::detail::held(_s, "compress::tar::reader")->close();
    }

    auto reader::async_close() const -> async::task<expected<void, io::error>> {
        return io::detail::held(_s, "compress::tar::reader")->async_close();
    }

    auto reader::last_error() const -> const optional<error>& {
        return io::detail::held(_s, "compress::tar::reader")->last_error();
    }

    writer::writer(const io::writer& out)
    : _s(make_tracked<compress::detail::TarWriterState>(io::detail::kept_by_stream(out, "compress", "tar", "writer"))) {
    }

    auto writer::write_header(const entry& e) const -> expected<void, error> {
        return io::detail::held(_s, "compress::tar::writer")->write_header(e);
    }

    auto writer::async_write_header(entry e) const -> async::task<expected<void, error>> {
        const auto& s = io::detail::held(_s, "compress::tar::writer");
        return s->co_write_header(s, std::move(e));
    }

    auto writer::write(span<const byte> data) const -> expected<size_t, io::error> {
        return io::detail::held(_s, "compress::tar::writer")->write(data);
    }

    auto writer::async_write(slice<const byte> data) const -> async::task<expected<size_t, io::error>> {
        const auto& s = io::detail::held(_s, "compress::tar::writer");
        return s->co_write(s, std::move(data));
    }

    namespace {
        // The writer's kept error, as the archive's operations answer it
        expected<void, error> kept(const compress::detail::TarWriterState& s) noexcept {
            if (s.last_error()) {
                return unexpected<error>(*s.last_error());
            }
            return {};
        }

        // The archive's close in a task: the state's (io's form, the
        // table's), answered with the archive's kept error
        async::task<expected<void, error>> co_close_archive(tracked_ptr<compress::detail::TarWriterState> s) noexcept {
            (void)co_await s->co_close(s);
            co_return kept(*s);
        }

        // The entry add() writes: a file of the data's size, 0644, now; a
        // name ending in '/' a directory, 0755
        entry entry_named(const string& name, uint64_t size) noexcept {
            entry e;
            e.name = name;
            // now to the whole second: a time with nanoseconds does not fit
            // the header's mtime field and costs a pax record (a header and
            // its data, 1024 bytes an entry) nothing the caller gave asks
            // for (Go's archive/tar writes a 64-byte entry of time.Now() in
            // 2048 bytes, no pax record either). add_file keeps the file's
            // own time as it is
            e.modified = time::now().truncate(second);
            const std::string_view n = name.as_string_view();
            if (!n.empty() && n.back() == '/') {
                e.type = kind::directory;
                e.mode = io::permissions(0755);
            } else {
                e.type = kind::file;
                e.size = size;
                e.mode = io::permissions(0644);
            }
            return e;
        }
    }

    auto writer::close() const -> expected<void, error> {
        auto& s = *io::detail::held(_s, "compress::tar::writer");
        (void)s.close();   // a failure kept, in both forms
        return kept(s);
    }

    auto writer::async_close() const -> async::task<expected<void, error>> {
        return co_close_archive(io::detail::held(_s, "compress::tar::writer"));
    }

    bool writer::is_closed() const {
        return io::detail::held(_s, "compress::tar::writer")->close_ran();
    }

    auto writer::add(const string& name, span<const byte> data) const -> expected<void, error> {
        auto& s = *io::detail::held(_s, "compress::tar::writer");
        const entry e = entry_named(name, data.size());
        if (e.type == kind::directory && !data.empty() && !s._error) {
            s._keep(compress::detail::no_place(errc::invalid_argument, string("tar: data for a directory: " + std::string(name.as_string_view()))),
                    io::error(make_error_code(errc::invalid_argument), "add", "tar"));
        }
        if (auto h = s.write_header(e); !h) {
            return h;
        }
        if (!data.empty()) {
            (void)s.write(data);   // a failure kept
        }
        return kept(s);
    }

    auto writer::async_add(string name, slice<const byte> data) const -> async::task<expected<void, error>> {
        const auto& s = io::detail::held(_s, "compress::tar::writer");
        return _co_add(s, std::move(name), std::move(data));
    }

    auto writer::last_error() const -> const optional<error>& {
        return io::detail::held(_s, "compress::tar::writer")->last_error();
    }

    auto writer::_co_add(tracked_ptr<compress::detail::TarWriterState> keep, string name, slice<const byte> data) noexcept -> async::task<expected<void, error>> {
        auto& s = *keep;
        const entry e = entry_named(name, data.size());
        if (e.type == kind::directory && !data.empty() && !s._error) {
            s._keep(compress::detail::no_place(errc::invalid_argument, string("tar: data for a directory: " + std::string(name.as_string_view()))),
                    io::error(make_error_code(errc::invalid_argument), "add", "tar"));
        }
        if (auto h = co_await s.co_write_header(keep, e); !h) {
            co_return h;
        }
        if (!data.empty()) {
            (void)co_await s.co_write(keep, std::move(data));   // a failure kept
        }
        co_return kept(s);
    }

    auto writer::async_add_file(string path) const -> async::task<expected<void, error>> {
        const auto& s = io::detail::held(_s, "compress::tar::writer");
        string name(io::path::detail::base_view(path.as_string_view()));
        return _co_add_file(s, std::move(path), std::move(name));
    }

    auto writer::async_add_file(string path, string name) const -> async::task<expected<void, error>> {
        const auto& s = io::detail::held(_s, "compress::tar::writer");
        return _co_add_file(s, std::move(path), std::move(name));
    }

    auto writer::_co_add_file(tracked_ptr<compress::detail::TarWriterState> keep, string path, string name) noexcept -> async::task<expected<void, error>> {
        auto& s = *keep;
        if (s._error || s._closed || s._remaining) {
            entry refused;
            refused.name = name;
            co_return co_await s.co_write_header(keep, refused);   // the kept error, or the one this header is refused with
        }
        auto source = co_await compress::detail::async_open_source(path, name, "tar");
        if (!source) {
            co_return unexpected<error>(source.error());
        }
        entry e;
        e.name = name;
        e.size = source->info.size;
        e.mode = io::permissions(unsigned(source->info.mode) & 07777);
        e.modified = compress::detail::datetime_of(source->info.modified);
        if (auto h = co_await s.co_write_header(keep, e); !h) {
            (void)source->file.close();
            co_return h;
        }
        auto copied = co_await io::async_copy(io::writer(writer(sgcl::detail::FromWord(), keep)), source->file);   // into this entry, through the state
        (void)source->file.close();
        if (!copied && !s._error) {
            s._keep(copied.error());   // the read failed
        } else if (copied && !s._error && uint64_t(*copied) != e.size) {
            s._keep(compress::detail::no_place(errc::invalid_argument, string("tar: a file changed size while it was archived: " + std::string(path.as_string_view()))),
                    io::error(make_error_code(errc::invalid_argument), "add_file", path));
        }
        co_return kept(s);
    }

    auto writer::add_file(string_view path) const -> expected<void, error> {
        return add_file(path, string(io::path::detail::base_view(path)));   // the name a string of its own, as the entry's
    }

    auto writer::add_file(string_view path, const string& name) const -> expected<void, error> {
        auto& s = *io::detail::held(_s, "compress::tar::writer");
        if (s._error || s._closed || s._remaining) {
            entry refused;
            refused.name = name;
            return write_header(refused);   // the kept error, or the one this header is refused with
        }
        auto source = compress::detail::open_source(path, name, "tar");
        if (!source) {
            return unexpected<error>(source.error());
        }
        entry e;
        e.name = name;
        e.size = source->info.size;
        e.mode = io::permissions(unsigned(source->info.mode) & 07777);
        e.modified = compress::detail::datetime_of(source->info.modified);
        if (auto h = write_header(e); !h) {
            (void)source->file.close();
            return h;
        }
        auto copied = copy_from(source->file);   // the provider's form, through this handle
        (void)source->file.close();
        if (!copied && !s._error) {
            s._keep(copied.error());   // the read failed
        } else if (copied && !s._error && uint64_t(*copied) != e.size) {
            s._keep(compress::detail::no_place(errc::invalid_argument, string("tar: a file changed size while it was archived: " + std::string(path))),
                    io::error(make_error_code(errc::invalid_argument), "add_file", string(path)));
        }
        if (s._error) {
            return unexpected<error>(*s._error);
        }
        return {};
    }
}

namespace sgcl::inline v1::io::detail {
    template<>
    const ReaderTable& reader_table<compress::detail::TarReaderState>() noexcept {
        return make_reader_table<compress::detail::TarReaderState>();
    }

    template<>
    const WriterTable& writer_table<compress::detail::TarWriterState>() noexcept {
        return make_writer_table<compress::detail::TarWriterState>();
    }
}


namespace sgcl::inline v1::compress::tar {
    expected<void, error> extract(string_view archive_path, string_view directory, const options& o) {
        return compress::detail::tar_extract(archive_path, directory, o.max_size, o.max_entries);
    }

    async::task<expected<void, error>> async_extract(string archive_path, string directory, options o) noexcept {
        return detail::tar_extract_task(std::move(archive_path), std::move(directory), o.max_size, o.max_entries);
    }

    expected<void, error> create(string_view directory, string_view archive_path, const options& o) {
        return compress::detail::tar_create(directory, archive_path, o.level);
    }

    async::task<expected<void, error>> async_create(string directory, string archive_path, options o) noexcept {
        return detail::tar_create_task(std::move(directory), std::move(archive_path), o.level);
    }
}
