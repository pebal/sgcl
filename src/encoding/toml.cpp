//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/encoding/toml.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/json_number.h>
#include <sgcl/core/detail/keyed_hash.h>
#include <sgcl/core/detail/maker.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/small_vector.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/utf8.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/detail/files.h>
#include <sgcl/encoding/detail/json_text.h>
#include <sgcl/encoding/detail/utf8_check.h>
#include <sgcl/encoding/error.h>
#include <sgcl/encoding/json.h>
#include <sgcl/encoding/mixin/document_ops.h>
#include <sgcl/io/reader.h>
#include <sgcl/time/date.h>
#include <sgcl/time/datetime.h>
#include <sgcl/time/zone.h>

#include <sgcl/encoding/toml.h>
#include <src/core/detail/text_simd.h>
#include <src/encoding/mixin/document_ops.h>
#include <cmath>
#include <charconv>

#include <algorithm>
#include <bit>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace sgcl::inline v1::encoding {
    namespace {
        namespace text_simd = sgcl::detail::text_simd;

        // The first byte at or after p that a TOML string looks at: its
        // quote q, a backslash, a control character or DEL; sixteen a step
        SGCL_INLINE_HOT const char* toml_string_stop(const char* p, const char* end, char q) noexcept {
            return text_simd::find_if(
                p, end,
#if defined(SGCL_TEXT_SIMD)
                [q](text_simd::Bytes16 v) { return v.eq(uint8_t(q)) | v.eq('\\') | v.below(0x20) | v.eq(0x7F); },
#else
                nullptr,
#endif
                [q](uint8_t b) { return b == uint8_t(q) || b == '\\' || b < 0x20 || b == 0x7F; });
        }
    }

    namespace detail {
        auto TomlAccess::collection(toml::kind k, tracked_ptr<const void> owner, size_t n) noexcept -> toml {
            toml t;
            t._kind = k;
            t._bits = n;
            t._ptr = std::move(owner);
            return t;
        }

        bool toml_moment(std::string_view s, TomlMoment& m) noexcept {
            size_t i = 0;
            auto two = [&](size_t at) { return (s[at] - '0') * 10 + (s[at + 1] - '0'); };
            auto digits = [&](size_t at, size_t n) {
                if (at + n > s.size()) {
                    return false;
                }
                for (size_t k = 0; k < n; ++k) {
                    if (!toml_digit(s[at + k])) {
                        return false;
                    }
                }
                return true;
            };
            if (digits(0, 4) && s.size() >= 10 && s[4] == '-' && digits(5, 2) && s[7] == '-' && digits(8, 2)) {
                m.has_date = true;
                m.year = two(0) * 100 + two(2);
                m.month = two(5);
                m.day = two(8);
                static constexpr int days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
                bool leap = (m.year % 4 == 0 && m.year % 100 != 0) || m.year % 400 == 0;
                if (m.month < 1 || m.month > 12 || m.day < 1 || m.day > days[m.month - 1] + (m.month == 2 && leap)) {
                    return false;
                }
                i = 10;
                if (i == s.size()) {
                    return true;
                }
                if (s[i] != 'T' && s[i] != 't' && s[i] != ' ') {
                    return false;
                }
                ++i;
            }
            if (!(digits(i, 2) && i + 8 <= s.size() && s[i + 2] == ':' && digits(i + 3, 2) && s[i + 5] == ':' && digits(i + 6, 2))) {
                return false;
            }
            m.has_time = true;
            m.hour = two(i);
            m.minute = two(i + 3);
            m.second = two(i + 6);
            if (m.hour > 23 || m.minute > 59 || m.second > 60) {
                return false;
            }
            i += 8;
            if (i < s.size() && s[i] == '.') {
                ++i;
                size_t first = i;
                uint32_t scale = 100000000;
                while (i < s.size() && toml_digit(s[i])) {
                    m.ns += uint32_t(s[i] - '0') * scale;
                    scale /= 10;
                    ++i;
                }
                if (i == first) {
                    return false;
                }
            }
            if (i == s.size()) {
                return true;
            }
            if (!m.has_date) {
                return false;   // a local time has no offset
            }
            if (s[i] == 'Z' || s[i] == 'z') {
                m.has_offset = true;
                return i + 1 == s.size();
            }
            if ((s[i] == '+' || s[i] == '-') && digits(i + 1, 2) && i + 6 == s.size() && s[i + 3] == ':' && digits(i + 4, 2)) {
                int h = two(i + 1), mi = two(i + 4);
                if (h > 23 || mi > 59) {
                    return false;
                }
                m.has_offset = true;
                m.offset = (s[i] == '-' ? -1 : 1) * (h * 3600 + mi * 60);
                return true;
            }
            return false;
        }

        bool toml_integer(std::string_view s, int64_t& out) noexcept {
            bool negative = false;
            size_t i = 0;
            int base = 10;
            if (!s.empty() && (s[0] == '+' || s[0] == '-')) {
                negative = s[0] == '-';
                i = 1;
            } else if (s.size() > 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'o' || s[1] == 'b')) {
                base = s[1] == 'x' ? 16 : s[1] == 'o' ? 8 : 2;
                i = 2;
            }
            unsigned __int128 v = 0;
            for (; i < s.size(); ++i) {
                char c = s[i];
                if (c == '_') {
                    continue;
                }
                int d = toml_digit(c) ? c - '0' : (c | 32) - 'a' + 10;
                v = v * unsigned(base) + unsigned(d);
                if (v > (unsigned __int128)INT64_MAX + 1) {
                    return false;
                }
            }
            if (!negative && v > (unsigned __int128)INT64_MAX) {
                return false;
            }
            out = negative ? int64_t(0 - uint64_t(v)) : int64_t(v);
            return true;
        }

        // The value of a float's text s; t its digits without the sign and
        // the _ (empty for inf and nan), a std::string built per call
        optional<double> toml_float(std::string_view s, std::string& t) noexcept {
            bool negative = false;
            size_t i = 0;
            if (!s.empty() && (s[0] == '+' || s[0] == '-')) {
                negative = s[0] == '-';
                i = 1;
            }
            std::string_view r = s.substr(i);
            if (r == "inf") {
                return negative ? -INFINITY : INFINITY;
            }
            if (r == "nan") {
                return negative ? -NAN : NAN;
            }
            for (char c : r) {
                if (c != '_') {
                    t += c;
                }
            }
            double d = 0;
            auto res = std::from_chars(t.data(), t.data() + t.size(), d);
            if (res.ec == std::errc::result_out_of_range) {
                // zero below the least double, infinity above the most: by
                // the value's magnitude (0.000...1 has no exponent at all)
                d = underflows(t) ? 0.0 : INFINITY;
            } else if (res.ec != std::errc()) {
                return nullopt;
            }
            return negative ? -d : d;
        }

        std::string toml_float_text(double d) noexcept {
            if (std::isnan(d)) {
                return "nan";
            }
            if (std::isinf(d)) {
                return d < 0 ? "-inf" : "inf";
            }
            char room[NumberTextSize];
            std::string t(room, number_text(room, d));
            if (t.find_first_of(".e") == std::string::npos) {
                t += ".0";
            }
            return t;
        }

        std::string toml_time_text(int64_t ns_of_day) {
            int64_t s = ns_of_day / 1000000000;
            uint32_t ns = uint32_t(ns_of_day % 1000000000);
            std::string t = toml_two(int(s / 3600)) + ":" + toml_two(int(s / 60 % 60)) + ":" + toml_two(int(s % 60));
            if (ns) {
                std::string f = std::to_string(ns + 1000000000).substr(1);
                while (f.back() == '0') {
                    f.pop_back();
                }
                t += "." + f;
            }
            return t;
        }
    }

    toml toml::local_time(duration since_midnight) {
        int64_t ns = since_midnight.nanoseconds();
        if (ns < 0 || ns >= int64_t(86400) * 1000000000) {
            throw invalid_argument("sgcl::encoding::toml::local_time: a time outside a day");
        }
        return toml(kind::local_time, string(detail::toml_time_text(ns)));
    }

    toml toml::local_datetime(const time::date& d, duration since_midnight) {
        int64_t ns = since_midnight.nanoseconds();
        if (ns < 0 || ns >= int64_t(86400) * 1000000000) {
            throw invalid_argument("sgcl::encoding::toml::local_datetime: a time outside a day");
        }
        return toml(kind::local_datetime, string(detail::toml_date_text(d) + "T" + detail::toml_time_text(ns)));
    }

    toml toml::table(std::initializer_list<member> members) noexcept {
        return detail::TomlAccess::collection(kind::table, detail::TomlAccess::buffer(members.begin(), members.size()), members.size());
    }

    toml toml::table(const vector<member>& members) noexcept {
        return detail::TomlAccess::collection(kind::table, detail::TomlAccess::buffer(members.data(), members.size()), members.size());
    }

    slice<const toml> toml::elements() const noexcept {
        if (_kind != kind::array || _bits == 0) {
            return slice<const toml>();
        }
        return slice<const toml>(_ptr, _elements(), size_t(_bits));
    }

    slice<const toml::member> toml::members() const noexcept {
        if (_kind != kind::table || _bits == 0) {
            return slice<const member>();
        }
        return slice<const member>(_ptr, _members(), size_t(_bits));
    }

    size_t toml::_find(std::string_view key) const noexcept {
        if (_kind != kind::table) {
            return size_t(-1);
        }
        const member* m = _members();
        for (size_t i = 0; i < _bits; ++i) {
            if (m[i].key.as_string_view() == key) {
                return i;
            }
        }
        return size_t(-1);
    }

    toml toml::set(const string& key, const toml& value) const noexcept {
        if (_kind != kind::table) {
            return *this;
        }
        vector<member> v(members().begin(), members().end());
        size_t i = _find(key.as_string_view());
        if (i == size_t(-1)) {
            v.push_back(member{key, value});
        } else {
            v[i].value = value;
        }
        return table(v);
    }

    toml toml::set(size_t index, const toml& value) const noexcept {
        if (_kind != kind::array || index > _bits) {
            return *this;
        }
        vector<toml> v(elements().begin(), elements().end());
        if (index == _bits) {
            v.push_back(value);
        } else {
            v[index] = value;
        }
        return array(v);
    }

    toml toml::erase(string_view key) const noexcept {
        size_t i = _find(key);
        if (i == size_t(-1)) {
            return *this;
        }
        vector<member> v(members().begin(), members().end());
        v.erase(v.begin() + ptrdiff_t(i));
        return table(v);
    }

    toml toml::push_back(const toml& value) const noexcept {
        if (_kind != kind::array) {
            return *this;
        }
        vector<toml> v(elements().begin(), elements().end());
        v.push_back(value);
        return array(v);
    }

    string toml::text() const noexcept {
        if (_kind == kind::table || _kind == kind::array) {
            return string();
        }
        return _text();
    }

    namespace detail {
        // A number of TOML's kind k and text t (an integer past 64 bits is
        // none: TOML's integers are 64-bit; a float past a double's range
        // the infinity of its sign, as the value reads)
        DocumentNumber toml_number(toml::kind k, std::string_view t) noexcept {
            if (k == toml::kind::integer) {
                int64_t v;
                return toml_integer(t, v) ? DocumentNumber::of_int(v) : DocumentNumber();
            }
            if (k == toml::kind::floating) {
                std::string digits;
                auto d = toml_float(t, digits);
                if (!d) {
                    return {};
                }
                // inf, nan, a value past a double's range (its infinity):
                // the double; a decimal the integer it is, else its double
                // rounded (9007199254740993.5 is no integer whole, DESIGN 720)
                if (digits.empty() || !std::isfinite(*d)) {
                    return DocumentNumber::of_double(*d);
                }
                return decimal_document_number(t[0] == '-', digits, *d);
            }
            return {};
        }
    }

    detail::DocumentNumber toml::_number() const noexcept {
        if (_kind == kind::boolean) {
            return detail::DocumentNumber::of_bool(_text().as_string_view() == "true");
        }
        return detail::toml_number(_kind, _text().as_string_view());
    }

    detail::DocumentNumber toml::_read_number(std::string_view text) noexcept {
        kind k;
        if (!detail::TomlParser::_scalar_kind(text, k)) {
            return {};
        }
        return detail::toml_number(k, text);
    }

    optional<time::datetime> toml::as_datetime() const noexcept {
        if (_kind != kind::offset_datetime) {
            return nullopt;
        }
        detail::TomlMoment m;
        if (!detail::toml_moment(_text().as_string_view(), m)) {
            return nullopt;
        }
        int64_t seconds = detail::toml_wall_seconds(m) - m.offset;
        if (!detail::toml_in_datetime_range(seconds)) {
            return nullopt;
        }
        // rules-lint: ok E5: the offset is less than a day (toml_moment checked it, at most 23:59): fixed does not throw
        auto zone = time::zone::fixed(duration(std::chrono::seconds(m.offset)));
        return time::datetime::from_unix_nano(seconds * 1000000000 + m.ns, zone);
    }

    optional<time::datetime> toml::as_datetime(const time::zone& z) const noexcept {
        if (_kind == kind::offset_datetime) {
            auto t = as_datetime();
            return t ? optional<time::datetime>(t->in(z)) : nullopt;
        }
        if (_kind != kind::local_datetime && _kind != kind::local_date) {
            return nullopt;
        }
        detail::TomlMoment m;
        if (!detail::toml_moment(_text().as_string_view(), m) || !detail::toml_in_datetime_range(detail::toml_wall_seconds(m))) {
            return nullopt;
        }
        // the wall clock in the zone (a time in a gap or an overlap as date::at takes it)
        return time::date(m.year, m.month, m.day).at(m.hour, m.minute, std::min(m.second, 59), z) + duration(std::chrono::nanoseconds(m.ns));
    }

    optional<time::date> toml::as_date() const noexcept {
        if (_kind != kind::offset_datetime && _kind != kind::local_datetime && _kind != kind::local_date) {
            return nullopt;
        }
        detail::TomlMoment m;
        if (!detail::toml_moment(_text().as_string_view(), m)) {
            return nullopt;
        }
        return time::date(m.year, m.month, m.day);
    }

    optional<duration> toml::as_time() const noexcept {
        if (_kind != kind::offset_datetime && _kind != kind::local_datetime && _kind != kind::local_time) {
            return nullopt;
        }
        detail::TomlMoment m;
        if (!detail::toml_moment(_text().as_string_view(), m)) {
            return nullopt;
        }
        return duration(std::chrono::nanoseconds((int64_t(m.hour) * 3600 + m.minute * 60 + m.second) * 1000000000 + m.ns));
    }

    namespace detail {
        pair<uint64_t, uint64_t> toml_key(const toml& t) noexcept {
            switch (t.type()) {
                case toml::kind::integer:
                    return {uint64_t(t.as_int(0)), 0};
                case toml::kind::floating: {
                    double d = t.as_double(0);
                    return {std::isnan(d) ? 0x7FF8000000000000ull : std::bit_cast<uint64_t>(d == 0 ? 0.0 : d), 1};
                }
                case toml::kind::boolean:
                    return {uint64_t(t.as_bool(false)), 2};
                case toml::kind::offset_datetime: {
                    TomlMoment m;
                    toml_moment(t.text().as_string_view(), m);
                    return {uint64_t(toml_wall_seconds(m) - m.offset), uint64_t(m.ns) << 8 | 3};
                }
                case toml::kind::local_datetime:
                case toml::kind::local_date:
                case toml::kind::local_time: {
                    TomlMoment m;
                    toml_moment(t.text().as_string_view(), m);
                    uint64_t a = uint64_t(m.year) << 32 | uint64_t(m.month) << 16 | uint64_t(m.day);
                    uint64_t b = (uint64_t(m.hour) * 3600 + uint64_t(m.minute) * 60 + uint64_t(m.second)) * 1000000000 + m.ns;
                    return {a ^ (b << 1), b};
                }
                default:
                    return {t.text().hash(), 4};
            }
        }
    }

    bool toml::_equals(const toml& top) const noexcept {
        std::vector<pair<const toml*, const toml*>> todo{{this, &top}};
        while (!todo.empty()) {
            auto [a, b] = todo.back();
            todo.pop_back();
            if (a->_kind != b->_kind) {
                return false;
            }
            if (a->_kind == kind::array) {
                if (a->_bits != b->_bits) {
                    return false;
                }
                for (size_t i = 0; i < a->_bits; ++i) {
                    todo.push_back({a->_elements() + i, b->_elements() + i});
                }
            } else if (a->_kind == kind::table) {
                if (a->_bits != b->_bits) {
                    return false;
                }
                for (size_t i = 0; i < a->_bits; ++i) {
                    const member& m = a->_members()[i];
                    size_t j = b->_members()[i].key == m.key ? i : b->_find(m.key.as_string_view());
                    if (j == size_t(-1)) {
                        return false;
                    }
                    todo.push_back({&m.value, &b->_members()[j].value});
                }
            } else if (a->_kind == kind::string) {
                if (a->_text() != b->_text()) {
                    return false;
                }
            } else if (detail::toml_key(*a) != detail::toml_key(*b)) {
                return false;
            } else if (a->_kind == kind::local_date || a->_kind == kind::local_time || a->_kind == kind::local_datetime) {
                detail::TomlMoment x, y;
                detail::toml_moment(a->_text().as_string_view(), x);
                detail::toml_moment(b->_text().as_string_view(), y);
                if (x.year != y.year || x.month != y.month || x.day != y.day || x.hour != y.hour || x.minute != y.minute || x.second != y.second || x.ns != y.ns) {
                    return false;
                }
            }
        }
        return true;
    }

    size_t toml::hash() const noexcept {
        // A value's hash folds the x of each value in its walk, an array's
        // elements in the walk after it; a table's x holds the sum over its
        // members of (key, hash of the value) mixed, each value's hash a
        // walk of its own. By frames (DESIGN 1456): a walk of a member's
        // value is a frame over the frame of its table, the tables and
        // arrays still to walk on one stack, each walk's from its frame's at
        struct Walk {
            uint64_t h;
            size_t at;              // its values to walk on todo from here
            const toml* table;      // a table whose members are being hashed
            size_t next;            // its member being hashed
            uint64_t sum;
        };
        auto scalar_x = [](const toml& t) noexcept {
            auto k = detail::toml_key(t);
            return (uint64_t(t._kind) * 0x9E3779B97F4A7C15ull) ^ (k.first * 0xff51afd7ed558ccdull + k.second);
        };
        std::vector<const toml*> todo{this};
        sgcl::detail::SmallVector<Walk, 8> walks;   // the first levels in this frame
        walks.push_back(Walk{0, 0, nullptr, 0, 0});
        uint64_t done = 0;        // the hash of the walk that just ended
        bool returned = false;    // whether one did: its table goes on
        for (;;) {
            Walk& w = walks[walks.size() - 1];
            if (w.table) {
                // the members of a table: scalars at once, a collection by a walk of its own
                if (returned) {
                    const member& m = w.table->_members()[w.next++];
                    w.sum += sgcl::detail::KeyedHash::combine(m.key.hash(), done);   // the pair mixed: not 31·k + v
                    returned = false;
                }
                while (w.next < w.table->_bits) {
                    const member& m = w.table->_members()[w.next];
                    if (m.value._kind == kind::array || m.value._kind == kind::table) {
                        break;
                    }
                    w.sum += sgcl::detail::KeyedHash::combine(m.key.hash(), sgcl::detail::KeyedHash::combine(0, scalar_x(m.value)));
                    ++w.next;
                }
                if (w.next < w.table->_bits) {
                    const size_t at = todo.size();
                    todo.push_back(&w.table->_members()[w.next].value);
                    walks.push_back(Walk{0, at, nullptr, 0, 0});
                    continue;
                }
                uint64_t x = uint64_t(kind::table) * 0x9E3779B97F4A7C15ull;
                x ^= w.sum + w.table->_bits;
                w.h = sgcl::detail::KeyedHash::combine(w.h, x);
                w.table = nullptr;
            }
            if (todo.size() == w.at) {
                done = w.h;
                walks.resize(walks.size() - 1);
                if (walks.empty()) {
                    return size_t(done);
                }
                returned = true;
                continue;
            }
            const toml* t = todo.back();
            todo.pop_back();
            if (t->_kind == kind::array) {
                uint64_t x = uint64_t(t->_kind) * 0x9E3779B97F4A7C15ull;
                x ^= t->_bits;
                for (size_t i = 0; i < t->_bits; ++i) {
                    todo.push_back(t->_elements() + i);
                }
                // through the per-process key, in order: an unkeyed, invertible
                // mix let n arrays [a, b] share one hash, b made from a
                w.h = sgcl::detail::KeyedHash::combine(w.h, x);
            } else if (t->_kind == kind::table) {
                w.table = t;
                w.next = 0;
                w.sum = 0;
            } else {
                w.h = sgcl::detail::KeyedHash::combine(w.h, scalar_x(*t));
            }
        }
    }

    namespace detail {
        auto TomlParser::run(std::string_view text) noexcept -> expected<toml, error> {
            size_t current = 0;
            if (!_document(current)) {
                error e = _e;
                return unexpected<error>(std::move(e.locate(text)));
            }
            return _freeze(0);
        }

        bool TomlParser::_fail(errc code, size_t at, const char* text) noexcept {
            if (!_failed) {
                _failed = true;
                _e = error(code, at, string(text));
            }
            return false;
        }

        bool TomlParser::_fail(errc code, size_t at, const std::string& text) noexcept {
            return _fail(code, at, text.c_str());
        }

        bool TomlParser::_line_end() noexcept {
            _spaces();
            if (_c() == '#') {
                if (!_comment()) {
                    return false;
                }
            }
            if (_end()) {
                return true;
            }
            if (_c() == '\n') {
                ++_at;
                return true;
            }
            if (_c() == '\r' && _c(1) == '\n') {
                _at += 2;
                return true;
            }
            return _fail(errc::syntax, _at, "more on the line than its key and value");
        }

        bool TomlParser::_comment() noexcept {
            while (!_end() && _c() != '\n') {
                auto b = uint8_t(_c());
                if ((b < 0x20 && b != '\t' && !(b == '\r' && _c(1) == '\n')) || b == 0x7F) {
                    return _fail(errc::invalid_character, _at, "a control character in a comment");
                }
                ++_at;
            }
            return true;
        }

        bool TomlParser::_skip_blank_lines() noexcept {
            for (;;) {
                _spaces();
                if (_c() == '#') {
                    if (!_comment()) {
                        return false;
                    }
                }
                if (_c() == '\n') {
                    ++_at;
                } else if (_c() == '\r' && _c(1) == '\n') {
                    _at += 2;
                } else {
                    return true;
                }
            }
        }

        bool TomlParser::_document(size_t& current) noexcept {
            for (;;) {
                if (!_skip_blank_lines()) {
                    return false;
                }
                if (_end()) {
                    return true;
                }
                if (_c() == '[') {
                    if (!_header(current)) {
                        return false;
                    }
                } else {
                    if (!_key_value(current, false) || !_line_end()) {
                        return false;
                    }
                }
            }
        }

        auto TomlParser::Key::name(size_t n) const -> std::string {
            std::string s;
            for (size_t i = 0; i < n; ++i) {
                if (i) {
                    s += '.';
                }
                s += (*this)[i];
            }
            return s;
        }

        bool TomlParser::_key() noexcept {
            for (;;) {
                _spaces();
                size_t from = _at;
                _places.push_back(from);
                char q = _c();
                if (q == '"' || q == '\'') {
                    size_t k = _at + 1;
                    while (k < _n) {
                        auto b = uint8_t(_p[k]);
                        if (b == uint8_t(q) || b == '\\' || (b < 0x20 && b != '\t') || b == 0x7F) {
                            break;
                        }
                        ++k;
                    }
                    if (_c(1) != q && k < _n && _p[k] == q) {
                        _parts.push_back(std::string_view(_p + from + 1, k - from - 1));
                        _at = k + 1;
                    } else {
                        std::string part;
                        bool multi = false;
                        if (!_string(part, multi)) {
                            return false;
                        }
                        if (multi) {
                            return _fail(errc::syntax, from, "a multi-line string as a key");
                        }
                        _parts.push_back(_keys.emplace_back(std::move(part)));
                    }
                } else {
                    while (_bare(_c())) {
                        ++_at;
                    }
                    if (_at == from) {
                        return _fail(errc::syntax, _at, "a key expected");
                    }
                    _parts.push_back(std::string_view(_p + from, _at - from));
                }
                _spaces();
                if (_c() != '.') {
                    return true;
                }
                ++_at;
            }
        }

        size_t TomlParser::_new(size_t depth) {
            if (_used == _nodes.size()) {
                _nodes.push_back(Node{});
            } else {
                Node& n = _nodes[_used];
                n.members.clear();
                n.index.clear();
                n.elements.clear();
                n.defined = n.by_dotted = n.table_array = false;
            }
            _nodes[_used].depth = depth;
            return _used++;
        }

        size_t TomlParser::_find(size_t table, std::string_view key) const noexcept {
            const Node& n = _nodes[table];
            if (!n.index.empty()) {
                auto i = n.index.find(key);
                return i == n.index.end() ? size_t(-1) : i->second;
            }
            for (auto& m : n.members) {
                if (m.first == key) {
                    return m.second;
                }
            }
            return size_t(-1);
        }

        void TomlParser::_add(size_t table, std::string_view k, size_t value) {
            Node& n = _nodes[table];
            n.members.push_back({k, value});
            if (n.members.size() > 8) {
                if (n.index.empty()) {
                    for (auto& m : n.members) {
                        n.index.emplace(m.first, m.second);
                    }
                } else {
                    n.index.emplace(k, value);
                }
            }
        }

        bool TomlParser::_depth(size_t depth, size_t at) noexcept {
            if (depth > _o.max_depth) {
                return _fail(errc::depth_limit, at, "tables and arrays nested deeper than max_depth");
            }
            return true;
        }

        bool TomlParser::_header(size_t& current) noexcept {
            size_t start = _at;
            bool array = _c(1) == '[';
            _at += array ? 2 : 1;
            Key parts(*this);
            if (!_key()) {
                return false;
            }
            _spaces();
            if (_c() != ']' || (array && _c(1) != ']')) {
                return _fail(errc::syntax, _at, array ? "no ']]' after the key of an array of tables" : "no ']' after the key of a table");
            }
            _at += array ? 2 : 1;
            if (!_line_end()) {
                return false;
            }
            size_t t = 0;
            for (size_t i = 0; i + 1 < parts.size(); ++i) {
                size_t next = _find(t, parts[i]);
                if (next == size_t(-1)) {
                    if (!_depth(_nodes[t].depth + 1, parts.place(i))) {
                        return false;
                    }
                    next = _new(_nodes[t].depth + 1);
                    _add(t, parts[i], next);
                } else if (next & Value) {
                    return _fail(errc::syntax, parts.place(i), "a table header through " + parts.name(i + 1) + ", which is no table");
                } else if (_nodes[next].table_array) {
                    next = _nodes[next].elements.back();
                }
                t = next;
            }
            std::string_view last = parts[parts.size() - 1];
            size_t node = _find(t, last);
            if (array) {
                if (node == size_t(-1)) {
                    if (!_depth(_nodes[t].depth + 2, parts.place(parts.size() - 1))) {
                        return false;
                    }
                    node = _new(_nodes[t].depth + 1);
                    _nodes[node].table_array = true;
                    _add(t, last, node);
                } else if ((node & Value) || !_nodes[node].table_array) {
                    return _fail(errc::syntax, start, "[[" + parts.name(parts.size()) + "]] where a value of another kind is");
                }
                size_t element = _new(_nodes[node].depth + 1);
                _nodes[element].defined = true;
                _nodes[node].elements.push_back(element);
                current = element;
                return true;
            }
            if (node == size_t(-1)) {
                if (!_depth(_nodes[t].depth + 1, parts.place(parts.size() - 1))) {
                    return false;
                }
                node = _new(_nodes[t].depth + 1);
                _add(t, last, node);
            } else if ((node & Value) || _nodes[node].table_array || _nodes[node].defined || _nodes[node].by_dotted) {
                return _fail(errc::duplicate_key, start, "the table " + parts.name(parts.size()) + " defined twice");
            }
            _nodes[node].defined = true;
            current = node;
            return true;
        }

        bool TomlParser::_key_value(size_t table, bool in_inline) noexcept {
            Key parts(*this);
            size_t t;
            if (!_member_key(table, parts, t)) {
                return false;
            }
            toml value;
            if (!_value(value, _nodes[t].depth + 1)) {
                return false;
            }
            _values.push_back(value);
            _add(t, parts[parts.size() - 1], Value | (_values.size() - 1));
            (void)in_inline;
            return true;
        }

        bool TomlParser::_member_key(size_t table, const Key& parts, size_t& into) noexcept {
            if (!_key()) {
                return false;
            }
            _spaces();
            if (_c() != '=') {
                return _fail(errc::syntax, _at, "no '=' after a key");
            }
            ++_at;
            _spaces();
            size_t t = table;
            for (size_t i = 0; i + 1 < parts.size(); ++i) {
                size_t next = _find(t, parts[i]);
                if (next == size_t(-1)) {
                    if (!_depth(_nodes[t].depth + 1, parts.place(i))) {
                        return false;
                    }
                    next = _new(_nodes[t].depth + 1);
                    _nodes[next].by_dotted = true;
                    _add(t, parts[i], next);
                } else if ((next & Value) || _nodes[next].table_array || _nodes[next].defined) {
                    return _fail(errc::duplicate_key, parts.place(i), "a dotted key through " + parts.name(i + 1) + ", defined already");
                } else {
                    _nodes[next].by_dotted = true;   // a table made by a header's path, defined now by dotted keys
                }
                t = next;
            }
            if (_find(t, parts[parts.size() - 1]) != size_t(-1)) {
                return _fail(errc::duplicate_key, parts.place(parts.size() - 1), "the key " + parts.name(parts.size()) + " defined twice");
            }
            into = t;
            return true;
        }

        void TomlParser::_member(size_t table, const toml& value, size_t key_base) {
            _values.push_back(value);
            _add(table, _parts.back(), Value | (_values.size() - 1));
            _parts.resize(key_base);
            _places.resize(key_base);
        }

        bool TomlParser::_string(std::string& out, bool& multi) noexcept {
            size_t start = _at;
            char q = _c();
            multi = _c(1) == q && _c(2) == q;
            _at += multi ? 3 : 1;
            if (multi) {
                // a newline right after the opening is trimmed
                if (_c() == '\n') {
                    ++_at;
                } else if (_c() == '\r' && _c(1) == '\n') {
                    _at += 2;
                }
            }
            for (;;) {
                // a run of plain characters at once
                size_t run = size_t(toml_string_stop(_p + _at, _p + _n, q) - _p);
                if (run > _at) {
                    out.append(_p + _at, run - _at);
                    _at = run;
                }
                if (_end()) {
                    return _fail(errc::unexpected_end, start, "a string without its closing quote");
                }
                char c = _c();
                if (c == q) {
                    if (!multi) {
                        ++_at;
                        return true;
                    }
                    if (_c(1) == q && _c(2) == q) {
                        // up to two more quotes belong to the content
                        size_t k = 3;
                        while (k < 5 && _c(k) == q) {
                            ++k;
                        }
                        out.append(k - 3, q);
                        _at += k;
                        return true;
                    }
                    out += c;
                    ++_at;
                    continue;
                }
                if (c == '\n' || (c == '\r' && _c(1) == '\n')) {
                    if (!multi) {
                        return _fail(errc::syntax, _at, "a newline in a one-line string");
                    }
                    if (c == '\r') {
                        ++_at;
                    }
                    out += '\n';
                    ++_at;
                    continue;
                }
                auto b = uint8_t(c);
                if ((b < 0x20 && c != '\t') || b == 0x7F) {
                    return _fail(errc::invalid_character, _at, "a control character in a string");
                }
                if (c == '\\' && q == '"') {
                    char e = _c(1);
                    if (multi && (e == ' ' || e == '\t' || e == '\n' || e == '\r')) {
                        // a line-ending backslash: the whitespace up to the next content trimmed
                        size_t k = _at + 1;
                        while (k < _n && (_p[k] == ' ' || _p[k] == '\t')) {
                            ++k;
                        }
                        if (k < _n && (_p[k] == '\n' || (_p[k] == '\r' && k + 1 < _n && _p[k + 1] == '\n'))) {
                            _at = k;
                            while (!_end() && (_c() == ' ' || _c() == '\t' || _c() == '\n' || (_c() == '\r' && _c(1) == '\n'))) {
                                _at += _c() == '\r' ? 2 : 1;
                            }
                            continue;
                        }
                        return _fail(errc::invalid_escape, _at, "a backslash before white space that is not the line's end");
                    }
                    _at += 2;
                    switch (e) {
                        case 'b': out += '\b'; break;
                        case 't': out += '\t'; break;
                        case 'n': out += '\n'; break;
                        case 'f': out += '\f'; break;
                        case 'r': out += '\r'; break;
                        case '"': out += '"'; break;
                        case '\\': out += '\\'; break;
                        case 'u':
                        case 'U': {
                            size_t digits = e == 'u' ? 4 : 8;
                            uint32_t v = 0;
                            for (size_t i = 0; i < digits; ++i) {
                                char h = _c(i);
                                int d = toml_digit(h) ? h - '0' : (h | 32) >= 'a' && (h | 32) <= 'f' ? (h | 32) - 'a' + 10 : -1;
                                if (d < 0 || _end()) {
                                    return _fail(errc::invalid_escape, _at - 2, "an escape without its hex digits");
                                }
                                v = v * 16 + uint32_t(d);
                            }
                            if (!sgcl::utf8::valid(char32_t(v))) {
                                return _fail(errc::invalid_escape, _at - 2, "an escape of no Unicode scalar value");
                            }
                            char b4[4];
                            out.append(b4, sgcl::utf8::encode(char32_t(v), b4));
                            _at += digits;
                            break;
                        }
                        default:
                            return _fail(errc::invalid_escape, _at - 2, "an unknown escape in a string");
                    }
                    continue;
                }
                out += c;
                ++_at;
            }
        }

        bool TomlParser::_digits(std::string_view s, bool (*ok)(char)) noexcept {
            if (s.empty() || s.front() == '_' || s.back() == '_') {
                return false;
            }
            for (size_t i = 0; i < s.size(); ++i) {
                if (s[i] == '_') {
                    if (s[i + 1] == '_') {
                        return false;
                    }
                } else if (!ok(s[i])) {
                    return false;
                }
            }
            return true;
        }

        bool TomlParser::_scalar_kind(std::string_view s, toml::kind& k) noexcept {
            if (s == "true" || s == "false") {
                k = toml::kind::boolean;
                return true;
            }
            std::string_view r = s;
            if (!r.empty() && (r[0] == '+' || r[0] == '-')) {
                r.remove_prefix(1);
            }
            if (r == "inf" || r == "nan") {
                k = toml::kind::floating;
                return true;
            }
            TomlMoment m;
            if (s.size() >= 8 && (s[2] == ':' || (s.size() >= 10 && s[4] == '-')) && toml_moment(s, m)) {
                k = m.has_date ? (m.has_time ? (m.has_offset ? toml::kind::offset_datetime : toml::kind::local_datetime) : toml::kind::local_date) : toml::kind::local_time;
                return true;
            }
            auto dec = [](char c) { return toml_digit(c); };
            if (s.size() > 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'o' || s[1] == 'b')) {
                std::string_view d = s.substr(2);
                bool ok = s[1] == 'x' ? _digits(d, [](char c) { return toml_digit(c) || ((c | 32) >= 'a' && (c | 32) <= 'f'); })
                        : s[1] == 'o' ? _digits(d, [](char c) { return c >= '0' && c <= '7'; })
                                      : _digits(d, [](char c) { return c == '0' || c == '1'; });
                if (!ok) {
                    return false;
                }
                k = toml::kind::integer;
                return true;
            }
            // [+-]? int (frac)? (exp)?
            size_t e = r.find_first_of("eE");
            std::string_view mant = r.substr(0, e);
            std::string_view exp = e == std::string_view::npos ? std::string_view() : r.substr(e + 1);
            size_t dot = mant.find('.');
            std::string_view ip = mant.substr(0, dot);
            std::string_view fp = dot == std::string_view::npos ? std::string_view() : mant.substr(dot + 1);
            if (!_digits(ip, dec) || (ip.size() > 1 && ip[0] == '0')) {
                return false;
            }
            if (dot != std::string_view::npos && !_digits(fp, dec)) {
                return false;
            }
            if (e != std::string_view::npos) {
                if (!exp.empty() && (exp[0] == '+' || exp[0] == '-')) {
                    exp.remove_prefix(1);
                }
                if (!_digits(exp, dec)) {
                    return false;
                }
            }
            k = dot == std::string_view::npos && e == std::string_view::npos ? toml::kind::integer : toml::kind::floating;
            return true;
        }

        bool TomlParser::_value(toml& out, size_t depth) noexcept {
            if (_c() != '[' && _c() != '{') {
                return _scalar(out);
            }
            // a container: read by frames, each value made handed to the
            // frame under it, until the outer one ends
            const size_t floor = _open.size();
            if (!_begin(depth)) {
                return false;
            }
            toml v;
            for (;;) {
                const int step = _open[_open.size() - 1].array ? _array_step(v) : _table_step(v);
                if (step == 0) {
                    return false;
                }
                if (step == 1) {
                    continue;
                }
                if (_open.size() == floor) {
                    out = v;
                    return true;
                }
                Open& f = _open[_open.size() - 1];
                if (f.array) {
                    _stack.push_back(v);
                } else {
                    _member(f.table, v, f.key_base);
                }
                f.state = After;
            }
        }

        bool TomlParser::_begin(size_t depth) noexcept {
            if (!_depth(depth, _at)) {
                return false;
            }
            if (_c() == '[') {
                ++_at;
                _open.push_back(Open{_stack.size(), depth, 0, 0, true, Start});
                return true;
            }
            ++_at;
            size_t node = _new(depth);
            _spaces();
            _open.push_back(Open{node, depth, 0, 0, false, Start});
            return true;
        }

        int TomlParser::_array_step(toml& v) noexcept {
            Open& f = _open[_open.size() - 1];
            for (;;) {
                if (f.state == After) {
                    if (!_skip_blank_lines()) {
                        return 0;
                    }
                    if (_c() == ',') {
                        ++_at;
                        f.state = Want;
                        continue;
                    }
                    if (_c() == ']') {
                        break;
                    }
                    _fail(_end() ? errc::unexpected_end : errc::syntax, _at, "no ',' or ']' after an element of an array");
                    return 0;
                }
                if (!_skip_blank_lines()) {
                    return 0;
                }
                if (_c() == ']') {
                    break;
                }
                if (_c() == '[' || _c() == '{') {
                    return _begin(f.depth + 1) ? 1 : 0;   // f is not read after the push
                }
                toml e;
                if (!_scalar(e)) {
                    return 0;
                }
                _stack.push_back(e);
                f.state = After;
            }
            ++_at;
            const size_t at = f.at;
            const size_t n = _stack.size() - at;
            v = TomlAccess::collection(toml::kind::array, TomlAccess::buffer(_stack.data() + at, n), n);
            _stack.resize(at);
            _open.resize(_open.size() - 1);
            return 2;
        }

        int TomlParser::_table_step(toml& v) noexcept {
            Open& f = _open[_open.size() - 1];
            for (;;) {
                if (f.state == After) {
                    _spaces();
                    if (_c() == ',') {
                        ++_at;
                        _spaces();
                        if (_c() == '}') {
                            _fail(errc::syntax, _at, "a trailing ',' in an inline table");
                            return 0;
                        }
                        f.state = Want;
                        continue;
                    }
                    if (_c() == '}') {
                        break;
                    }
                    _fail(_end() ? errc::unexpected_end : errc::syntax, _at, "no ',' or '}' after a member of an inline table (one line)");
                    return 0;
                }
                if (f.state == Start && _c() == '}') {
                    break;
                }
                Key parts(*this);
                parts.keep = true;   // taken off by _member, once the value is read
                size_t t;
                if (!_member_key(f.at, parts, t)) {
                    return 0;
                }
                if (_c() == '[' || _c() == '{') {
                    f.table = t;
                    f.key_base = parts.base;
                    return _begin(_nodes[t].depth + 1) ? 1 : 0;   // f is not read after the push
                }
                toml e;
                if (!_scalar(e)) {
                    return 0;
                }
                _member(t, e, parts.base);
                f.state = After;
            }
            ++_at;
            const size_t node = f.at;
            _open.resize(_open.size() - 1);
            v = _freeze(node);
            _used = node;   // its nodes and the ones under it, free again
            return 2;
        }

        bool TomlParser::_scalar(toml& out) noexcept {
            size_t start = _at;
            char c = _c();
            if (c == '"' || c == '\'') {
                // a one-line string of plain characters: taken as it stands
                if (_c(1) != c) {
                    size_t k = _at + 1;
                    while (k < _n) {
                        auto b = uint8_t(_p[k]);
                        if (b == uint8_t(c) || b == '\\' || (b < 0x20 && b != '\t') || b == 0x7F) {
                            break;
                        }
                        ++k;
                    }
                    if (k < _n && _p[k] == c) {
                        out = TomlAccess::scalar(toml::kind::string, string(std::string_view(_p + _at + 1, k - _at - 1)));
                        _at = k + 1;
                        return true;
                    }
                }
                std::string s;
                bool multi;
                if (!_string(s, multi)) {
                    return false;
                }
                out = TomlAccess::scalar(toml::kind::string, string(s));
                return true;
            }
            // a number, a boolean, a date or a time: to the next
            // delimiter (a date-time's space followed by a time joins)
            size_t from = _at;
            while (!_delimiter(_c())) {
                ++_at;
            }
            if (_at - from == 10 && _c() == ' ' && toml_digit(_c(1)) && toml_digit(_c(2)) && _c(3) == ':') {
                ++_at;
                while (!_delimiter(_c())) {
                    ++_at;
                }
            }
            std::string_view s(_p + from, _at - from);
            if (s.empty()) {
                return _fail(errc::syntax, start, "a value expected");
            }
            toml::kind k;
            if (!_scalar_kind(s, k)) {
                return _fail(errc::syntax, start, "a value that is no string, number, boolean, date or time: " + std::string(s.substr(0, 40)));
            }
            if (k == toml::kind::integer) {
                int64_t v;
                if (!toml_integer(s, v)) {
                    return _fail(errc::out_of_range, start, "an integer past 64 bits");
                }
            }
            out = TomlAccess::scalar(k, string(s));
            return true;
        }

        auto TomlParser::_freeze(size_t top) noexcept -> toml {
            // post-order by frames: a node's frozen nodes on _stack in its
            // order, its values taken from _values where it is made
            const size_t floor = _freezing.size();
            _freezing.push_back(Freezing{top, 0, _stack.size()});
            for (;;) {
                Freezing& f = _freezing[_freezing.size() - 1];
                const Node& n = _nodes[f.node];
                const size_t count = n.table_array ? n.elements.size() : n.members.size();
                size_t child = size_t(-1);
                while (f.next < count) {
                    const size_t ref = n.table_array ? n.elements[f.next] : n.members[f.next].second;
                    ++f.next;
                    if (n.table_array || !(ref & Value)) {
                        child = ref;
                        break;
                    }
                }
                if (child != size_t(-1)) {
                    _freezing.push_back(Freezing{child, 0, _stack.size()});
                    continue;
                }
                const size_t node = f.node;
                const size_t at = f.at;
                _freezing.resize(_freezing.size() - 1);
                toml v = _made(node, at);
                _stack.resize(at);
                if (_freezing.size() == floor) {
                    return v;
                }
                _stack.push_back(v);
            }
        }

        auto TomlParser::_made(size_t node, size_t at) noexcept -> toml {
            const Node& nd = _nodes[node];
            size_t n = nd.table_array ? nd.elements.size() : nd.members.size();
            tracked_ptr<const void> owner;
            if (nd.table_array) {
                if (n) {
                    toml* p = json_buffer<toml>(n, owner);
                    for (size_t i = 0; i < n; ++i) {
                        Maker<toml>::construct(p + i, _stack[at + i]);
                    }
                }
                return TomlAccess::collection(toml::kind::array, std::move(owner), n);
            }
            if (n) {
                toml::member* p = json_buffer<toml::member>(n, owner);
                size_t frozen = at;
                for (size_t i = 0; i < n; ++i) {
                    auto [key, ref] = nd.members[i];
                    Maker<toml::member>::construct(p + i, toml::member{string(key), ref & Value ? _values[ref & ~Value] : _stack[frozen++]});
                }
            }
            return TomlAccess::collection(toml::kind::table, std::move(owner), n);
        }
    }

    expected<toml, toml::error> toml::parse(string_view text) noexcept {
        return parse(text, options());
    }

    expected<toml, toml::error> toml::parse(string_view text, const options& o) noexcept {
        auto v = text;
        if (v.size() > o.max_size) {
            error e(errc::limit_exceeded, 0, string("a text past max_size"));
            return unexpected<error>(std::move(e.locate(text)));
        }
        if (!detail::utf8_text_valid(v.data(), v.data() + v.size())) {
            size_t at = 0;
            while (at < v.size()) {
                int k = detail::utf8_sequence(v.data() + at, v.data() + v.size());
                if (k <= 0) {
                    break;
                }
                at += size_t(k);
            }
            error e(errc::invalid_utf8, at, string("invalid UTF-8"));
            return unexpected<error>(std::move(e.locate(text)));
        }
        return detail::TomlParser(v, o).run(text);
    }

    expected<toml, toml::error> toml::parse(const io::reader& in) {
        return parse(in, options());
    }

    expected<toml, toml::error> toml::parse(const io::reader& in, const options& o) {
        auto all = detail::read_bounded(in, o.max_size);   // max_size + 1 bytes at most read and held
        if (!all) {
            return unexpected<error>(std::move(all.error()));
        }
        return parse(*all, o);
    }

    async::task<expected<toml, toml::error>> toml::async_parse(io::reader in, options o) noexcept {
        auto all = co_await detail::async_read_bounded(in, o.max_size);
        if (!all) {
            co_return unexpected<error>(std::move(all.error()));
        }
        co_return parse(*all, o);
    }

    namespace detail {
        bool TomlWriter::bare(std::string_view k) noexcept {
            if (k.empty()) {
                return false;
            }
            for (char c : k) {
                if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) {
                    return false;
                }
            }
            return true;
        }

        void TomlWriter::quoted(std::string_view s) {
            static constexpr char digits[] = "0123456789ABCDEF";
            out += '"';
            const char* p = s.data();
            const char* end = p + s.size();
            for (;;) {
                // the bytes written as they are, at once
                const char* r = toml_string_stop(p, end, '"');
                out.append(p, size_t(r - p));
                if (r == end) {
                    break;
                }
                p = r;
                char c = *p++;
                auto b = uint8_t(c);
                switch (c) {
                    case '"': out += "\\\""; continue;
                    case '\\': out += "\\\\"; continue;
                    case '\n': out += "\\n"; continue;
                    case '\t': out += "\\t"; continue;
                    case '\r': out += "\\r"; continue;
                    case '\b': out += "\\b"; continue;
                    case '\f': out += "\\f"; continue;
                    default: break;
                }
                if (b < 0x20 || b == 0x7F) {
                    out += "\\u00";
                    out += digits[b >> 4];
                    out += digits[b & 15];
                } else {
                    out += c;
                }
            }
            out += '"';
        }

        void TomlWriter::key(std::string_view k) {
            if (bare(k)) {
                out.append(k);
            } else {
                quoted(k);
            }
        }

        void TomlWriter::path(const std::vector<std::string>& keys) {
            for (size_t i = 0; i < keys.size(); ++i) {
                if (i) {
                    out += '.';
                }
                key(keys[i]);
            }
        }

        void TomlWriter::inline_value(const toml& top, size_t depth) {
            struct Frame {
                const toml* v;
                size_t at;
            };
            std::vector<Frame> stack;
            auto one = [&](const toml& v) {
                // a collection at its depth (a scalar has none)
                if ((v.is_array() || v.is_table()) && stack.size() + depth > 512) {
                    throw invalid_argument("sgcl::encoding::toml::to_string: a value deeper than 512 levels");
                }
                if (v.is_array()) {
                    out += '[';
                    stack.push_back({&v, 0});
                } else if (v.is_table()) {
                    out += '{';
                    stack.push_back({&v, 0});
                } else if (v.is_string()) {
                    quoted(v.text().as_string_view());
                } else {
                    out.append(v.text().as_string_view());
                }
            };
            one(top);
            while (!stack.empty()) {
                Frame& f = stack.back();
                const toml* v = f.v;
                if (f.at == v->size()) {
                    out += v->is_array() ? "]" : (v->size() ? " }" : "}");
                    stack.pop_back();
                    continue;
                }
                size_t i = f.at++;
                if (v->is_array()) {
                    if (i) {
                        out += ", ";
                    }
                    one(v->elements()[i]);
                } else {
                    out += i ? ", " : " ";
                    key(v->members()[i].key.as_string_view());
                    out += " = ";
                    one(v->members()[i].value);
                }
            }
        }

        bool TomlWriter::table_array(const toml& v) noexcept {
            if (!v.is_array() || v.empty()) {
                return false;
            }
            for (auto& e : v.elements()) {
                if (!e.is_table()) {
                    return false;
                }
            }
            return true;
        }

        bool TomlWriter::only_tables(const toml& t) noexcept {
            if (t.empty()) {
                return false;
            }
            for (auto& m : t.members()) {
                if (!m.value.is_table() && !table_array(m.value)) {
                    return false;
                }
            }
            return true;
        }

        void TomlWriter::table(const toml& top, std::vector<std::string>& keys, bool header_written) {
            // Each table: its values, then its tables and its arrays of
            // tables in its order, each under its header. By frames: a
            // table written is a frame at its member to go on from (and in
            // an array of tables, its element), the path in keys, one key
            // a table under the top one. The first levels' frames lie in
            // this call's frame; a deeper document's frames in one block
            // of the room the depth limit allows, so that none moves again
            // A frame's members and an array of tables' elements are read
            // through raw pointers: the document, which the caller holds
            // for the whole call, keeps them (taken once a table or a
            // member, not a slice made at each step)
            struct Frame {
                const toml::member* members;
                size_t count;
                size_t next;              // the member to go on from
                const toml* elements;     // of an array of tables, told once a member
                size_t elements_count;
                size_t element;           // in an array of tables, the element to write next (1 for a table written)
                uint8_t member;           // the member's kind, told once: 0 not yet, 1 a table, 2 an array of tables
            };
            (void)header_written;
            sgcl::detail::SmallVector<Frame, 8> frames;
            const toml* open = &top;   // a table to write next: its values, then a frame for its tables
            for (;;) {
                if (open) {
                    if (keys.size() > 512) {
                        throw invalid_argument("sgcl::encoding::toml::to_string: a value deeper than 512 levels");
                    }
                    // its values (the members that are no table and no
                    // array of tables), its keys' count its depth; a frame
                    // only for a table with tables to write under it
                    size_t count = 0;
                    const toml::member* members = TomlAccess::members(*open, count);
                    bool tables = false;
                    for (size_t i = 0; i < count; ++i) {
                        const toml::member& m = members[i];
                        if (m.value.is_table() || table_array(m.value)) {
                            tables = true;
                            continue;
                        }
                        key(m.key.as_string_view());
                        out += " = ";
                        inline_value(m.value, keys.size() + 1);
                        out += '\n';
                    }
                    open = nullptr;
                    if (tables) {
                        if (frames.size() == frames.capacity() && frames.size() == 8) {
                            frames.reserve(514);   // past the inline levels: all the depth limit lets the walk reach
                        }
                        frames.push_back(Frame{members, count, 0, nullptr, 0, 0, 0});
                    }
                }
                if (frames.empty()) {
                    break;
                }
                Frame& f = frames[frames.size() - 1];
                if (f.member == 0) {
                    // the next table or array of tables, the values (which
                    // values() wrote) passed over in one loop; its kind told
                    // once, not at every element of an array of tables
                    // (that would read the array again each time)
                    size_t i = f.next;
                    uint8_t kind = 0;
                    for (; i < f.count; ++i) {
                        const toml& v = f.members[i].value;
                        kind = v.is_table() ? 1 : table_array(v) ? 2 : 0;
                        if (kind) {
                            break;
                        }
                    }
                    f.next = i;
                    if (i == f.count) {
                        frames.resize(frames.size() - 1);   // its key is taken off by the frame under it
                        continue;
                    }
                    f.member = kind;
                }
                const toml::member& m = f.members[f.next];
                if (f.element == 0 && f.elements == nullptr) {
                    // the member's first visit: its key on the path
                    keys.push_back(std::string(m.key.as_string_view()));
                    if (f.member == 2) {
                        const auto elements = m.value.elements();
                        f.elements = elements.data();
                        f.elements_count = elements.size();
                    } else {
                        f.element = 1;
                        if (!only_tables(m.value)) {
                            _header(keys, false);
                        }
                        open = &m.value;   // f is not read after the push
                        continue;
                    }
                }
                if (f.member == 2 && f.element < f.elements_count) {
                    open = &f.elements[f.element++];
                    _header(keys, true);
                    continue;
                }
                keys.pop_back();
                f.member = 0;
                f.element = 0;
                f.elements = nullptr;
                ++f.next;
            }
        }

        void TomlWriter::_header(const std::vector<std::string>& keys, bool array) {
            if (!out.empty()) {
                out += '\n';
            }
            if (array) {
                out += "[[";
                path(keys);
                out += "]]\n";
            } else {
                out += '[';
                path(keys);
                out += "]\n";
            }
        }
    }

    string toml::_collection_text() const {
        if (_kind == kind::table) {
            return to_string();
        }
        detail::TomlWriter w;
        w.inline_value(*this, 0);
        return string(w.out);
    }

    string toml::to_string() const {
        if (!is_table()) {
            throw invalid_argument("sgcl::encoding::toml::to_string: a document is a table");
        }
        detail::TomlWriter w;
        std::vector<std::string> keys;
        w.table(*this, keys, false);
        return string(w.out);
    }

    toml toml::from_json(const json& top) noexcept {
        struct Frame {
            const json* src;
            size_t next;
            vector<toml> items;
            std::vector<size_t> kept;   // the members of an object kept (null dropped)
        };
        auto scalar = [](const json& j, int& what) -> toml {
            what = 0;
            switch (j.type()) {
                case json::kind::null: what = 2; return toml();
                case json::kind::boolean: return toml(j.as_bool(false));
                case json::kind::number:
                    if (j.is_int()) {
                        return toml(j.as_int(0));
                    }
                    return toml(j.as_double(0.0));
                case json::kind::string: return toml(j.as_string());
                default:
                    what = 1;
                    return toml();
            }
        };
        int what;
        toml first = scalar(top, what);
        if (what != 1) {
            return first;
        }
        vector<Frame> stack;
        stack.push_back(Frame{&top, 0, {}, {}});
        toml result;
        while (!stack.empty()) {
            Frame& f = stack.back();
            size_t n = f.src->size();
            if (f.next == n) {
                toml made;
                if (f.src->type() == json::kind::array) {
                    made = array(f.items);
                } else {
                    vector<member> ms;
                    auto src = f.src->members();
                    for (size_t i = 0; i < f.kept.size(); ++i) {
                        ms.push_back(member{src[f.kept[i]].key, f.items[i]});
                    }
                    made = table(ms);
                }
                stack.pop_back();
                if (stack.empty()) {
                    result = made;
                } else {
                    stack.back().items.push_back(made);
                }
                continue;
            }
            size_t index = f.next++;
            const json& child = f.src->type() == json::kind::array ? f.src->elements()[index] : f.src->members()[index].value;
            toml c = scalar(child, what);
            if (what == 2) {
                continue;   // null: no TOML
            }
            if (f.src->type() == json::kind::object) {
                f.kept.push_back(index);
            }
            if (what == 1) {
                stack.push_back(Frame{&child, 0, {}, {}});
            } else {
                f.items.push_back(c);
            }
        }
        return result;
    }

    json toml::to_json() const noexcept {
        struct Frame {
            const toml* src;
            size_t next;
            vector<json> items;
        };
        auto scalar = [](const toml& t, bool& container) -> json {
            container = false;
            switch (t.type()) {
                case kind::string: return json(t.as_string());
                case kind::integer: return json(t.as_int(0));
                case kind::floating: {
                    double d = t.as_double(0);
                    return std::isfinite(d) ? json(d) : json();
                }
                case kind::boolean: return json(t.as_bool(false));
                case kind::table:
                case kind::array:
                    container = true;
                    return json();
                default:
                    return json(t.text());
            }
        };
        bool container;
        // rules-lint: ok E5: scalar calls as_string() on a string alone, which returns its text and throws nothing
        json first = scalar(*this, container);
        if (!container) {
            return first;
        }
        vector<Frame> stack;
        stack.push_back(Frame{this, 0, {}});
        json result;
        while (!stack.empty()) {
            Frame& f = stack.back();
            size_t n = f.src->size();
            if (f.next == n) {
                json made;
                if (f.src->is_array()) {
                    made = json::array(f.items);
                } else if (n == 0) {
                    made = json::object({});
                } else {
                    json::builder b;
                    auto ms = f.src->members();
                    for (size_t i = 0; i < n; ++i) {
                        // rules-lint: ok E5: a fresh builder given set() alone: its logic_error is push_back's mode
                        b.set(ms[i].key, f.items[i]);
                    }
                    made = b.build();
                }
                stack.pop_back();
                if (stack.empty()) {
                    result = made;
                } else {
                    stack.back().items.push_back(made);
                }
                continue;
            }
            const toml* child = f.src->is_array() ? f.src->_elements() + f.next : &f.src->_members()[f.next].value;
            ++f.next;
            // rules-lint: ok E5: scalar calls as_string() on a string alone, which returns its text and throws nothing
            json j = scalar(*child, container);
            if (container) {
                stack.push_back(Frame{child, 0, {}});
            } else {
                f.items.push_back(j);
            }
        }
        return result;
    }
}

namespace sgcl::inline v1::encoding {
    namespace detail {
        std::string toml_date_text(const time::date& d) {
            int y = d.year();
            std::string t = std::to_string(y + 10000).substr(1);
            return t + "-" + toml_two(int(d.month())) + "-" + toml_two(d.day());
        }
    }

    toml::toml(double d) noexcept
    : toml(kind::floating, string(detail::toml_float_text(d))) {
    }

    toml::toml(const time::datetime& t) noexcept
    : toml(kind::offset_datetime, string([&] {
          int64_t offset = t.offset().nanoseconds() / 1000000000;
          std::string s = detail::toml_date_text(t.date()) + "T" + detail::toml_time_text(int64_t(t.hour()) * 3600000000000 + int64_t(t.minute()) * 60000000000 + int64_t(t.second()) * 1000000000 + t.nanosecond());
          if (offset == 0) {
              s += 'Z';
          } else {
              int64_t a = offset < 0 ? -offset : offset;
              s += offset < 0 ? '-' : '+';
              s += detail::toml_two(int(a / 3600)) + ":" + detail::toml_two(int(a / 60 % 60));
          }
          return s;
      }())) {
    }

    toml::toml(const time::date& d) noexcept
    : toml(kind::local_date, string(detail::toml_date_text(d))) {
    }

    toml toml::operator[](string_view key) const noexcept {
        size_t i = _find(key);
        return i == size_t(-1) ? toml() : _members()[i].value;
    }

    namespace detail {
        int64_t toml_wall_seconds(const TomlMoment& m) noexcept {
            int64_t days = std::chrono::sys_days(time::date(m.year, m.month, m.day)).time_since_epoch().count();
            return days * 86400 + m.hour * 3600 + m.minute * 60 + std::min(m.second, 59);
        }

        TomlParser::TomlParser(std::string_view text, const toml::options& o) noexcept
        : _p(text.data()), _n(text.size()), _o(o) {
            _new(0);   // the root
            _nodes[0].defined = true;
        }

        void TomlParser::_spaces() noexcept {
            while (_c() == ' ' || _c() == '\t') {
                ++_at;
            }
        }

        auto TomlParser::Key::operator[](size_t i) const noexcept -> std::string_view {
            return p._parts[base + i];
        }
    }
}

namespace sgcl::inline v1::encoding::detail {
    TomlParser::Key::~Key() {
        if (!keep) {
            p._parts.resize(base);
            p._places.resize(base);
        }
    }
}

namespace sgcl::inline v1::encoding {
    toml toml::array(const vector<toml>& elements) noexcept {
        return detail::TomlAccess::collection(kind::array, detail::TomlAccess::buffer(elements.data(), elements.size()), elements.size());
    }

    async::task<expected<toml, toml::error>> toml::async_parse(io::reader in) noexcept {
        return async_parse(std::move(in), options());
    }
}
