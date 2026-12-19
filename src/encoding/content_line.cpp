//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/encoding/content_line.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/content_line.h>
#include <sgcl/encoding/detail/utf8_check.h>
#include <sgcl/encoding/error.h>
#include <sgcl/encoding/recurrence.h>
#include <sgcl/time/date.h>
#include <sgcl/time/datetime.h>
#include <sgcl/time/zone.h>
#include <src/core/detail/text_simd.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::encoding {
    namespace {
        namespace text_simd = sgcl::detail::text_simd;

        // The first byte a value may not hold (cl_value_char: a control
        // but tab, DEL) at or after p, sixteen a step; end when none
        SGCL_INLINE_HOT const char* cl_first_control(const char* p, const char* end) noexcept {
            return text_simd::find_if(p, end,
#if defined(SGCL_TEXT_SIMD)
                                      [](text_simd::Bytes16 v) { return v.below(0x20).but_not(v.eq('\t')) | v.eq(0x7F); },
#else
                                      nullptr,
#endif
                                      [](uint8_t b) { return !detail::cl_value_char(b); });
        }
    }

    namespace detail {
        std::string cl_upper(std::string_view s) {
            std::string u(s);
            for (char& c : u) {
                c = c >= 'a' && c <= 'z' ? char(c - 32) : c;
            }
            return u;
        }

        bool cl_valid_name(std::string_view s) noexcept {
            if (s.empty()) {
                return false;
            }
            for (char c : s) {
                if (!cl_name_char(c)) {
                    return false;
                }
            }
            return true;
        }

        // the parse's: its vector's buffer taken over in place, no second call
        auto ContentLineAccess::make(string group, string name, vector<content_line::parameter> params, string value) noexcept -> content_line {
            auto d = make_tracked<ContentLineData>();
            d->group = std::move(group);
            d->name = std::move(name);
            if (!params.empty()) {
                d->params = sgcl::detail::VectorRelease::release(params);
            }
            d->value = std::move(value);
            return content_line(tracked_ptr<const ContentLineData>(std::move(d)));
        }

        auto ContentLineAccess::make(string group, string name, slice<const content_line::parameter> params, string value) noexcept -> content_line {
            auto d = make_tracked<ContentLineData>();
            d->group = std::move(group);
            d->name = std::move(name);
            d->params = std::move(params);
            d->value = std::move(value);
            return content_line(tracked_ptr<const ContentLineData>(std::move(d)));
        }

        string ClNames::of(std::string_view upper) {
            uint32_t h = 2166136261u;
            for (char c : upper) {
                h = (h ^ uint8_t(c)) * 16777619u;
            }
            string& slot = slots[(h ^ (h >> 16)) & (Size - 1)];
            if (slot.as_string_view() != upper) {
                slot = string(upper);
            }
            return slot;
        }

        bool cl_parse(std::string_view s, bool vcard, string& group, string& name, vector<content_line::parameter>& params, string& value,
                             ContentLineParse& e, ClNames* names) noexcept {
            // a name in capitals: the cache's string when there is one
            auto upper = [names](std::string_view n) {
                const std::string u = cl_upper(n);
                return names ? names->of(u) : string(u);
            };
            auto fail = [&](size_t at, const char* why, errc code = errc::syntax) {
                e.error_at = at;
                e.why = why;
                e.code = code;
                return false;
            };
            size_t i = 0;
            while (i < s.size() && cl_name_char(s[i])) {
                ++i;
            }
            if (i == 0) {
                return fail(0, "a line that does not start with a name");
            }
            if (i < s.size() && s[i] == '.') {
                if (!vcard) {
                    return fail(i, "a '.' in a name (a group is vCard's)");
                }
                group = string(std::string(s.substr(0, i)));
                size_t from = ++i;
                while (i < s.size() && cl_name_char(s[i])) {
                    ++i;
                }
                if (i == from) {
                    return fail(i, "a group without its name");
                }
                name = upper(s.substr(from, i - from));
            } else {
                name = upper(s.substr(0, i));
            }
            while (i < s.size() && s[i] == ';') {
                size_t from = ++i;
                while (i < s.size() && cl_name_char(s[i])) {
                    ++i;
                }
                if (i == from) {
                    return fail(i, "a parameter without its name");
                }
                content_line::parameter p;
                p.name = upper(s.substr(from, i - from));
                if (i >= s.size() || s[i] != '=') {
                    if (vcard && i < s.size() && (s[i] == ';' || s[i] == ':')) {
                        // vCard 3.0 and 2.1: a bare value is a TYPE
                        p.values.push_back(p.name);
                        p.name = names ? names->of("TYPE") : string("TYPE");
                        params.push_back(std::move(p));
                        continue;
                    }
                    return fail(i, "no '=' after a parameter's name");
                }
                ++i;
                for (;;) {
                    std::string v;
                    if (i < s.size() && s[i] == '"') {
                        size_t q = ++i;
                        while (i < s.size() && s[i] != '"') {
                            if (!cl_value_char(uint8_t(s[i]))) {
                                return fail(i, "a control character in a parameter", errc::invalid_character);
                            }
                            ++i;
                        }
                        if (i >= s.size()) {
                            return fail(q - 1, "a quoted parameter value without its closing quote", errc::unexpected_end);
                        }
                        v.assign(s.substr(q, i - q));
                        ++i;
                    } else {
                        size_t q = i;
                        while (i < s.size() && s[i] != ';' && s[i] != ':' && s[i] != ',' && s[i] != '"') {
                            if (!cl_value_char(uint8_t(s[i]))) {
                                return fail(i, "a control character in a parameter", errc::invalid_character);
                            }
                            ++i;
                        }
                        if (i < s.size() && s[i] == '"') {
                            return fail(i, "a '\"' inside a parameter value");
                        }
                        v.assign(s.substr(q, i - q));
                    }
                    // RFC 6868: ^n a line break, ^^ a caret, ^' a quote
                    std::string r;
                    for (size_t k = 0; k < v.size(); ++k) {
                        if (v[k] == '^' && k + 1 < v.size() && (v[k + 1] == 'n' || v[k + 1] == '^' || v[k + 1] == '\'')) {
                            r += v[k + 1] == 'n' ? '\n' : v[k + 1] == '^' ? '^' : '"';
                            ++k;
                        } else {
                            r += v[k];
                        }
                    }
                    p.values.push_back(string(r));
                    if (i < s.size() && s[i] == ',') {
                        ++i;
                        continue;
                    }
                    break;
                }
                params.push_back(std::move(p));
            }
            if (i >= s.size() || s[i] != ':') {
                return fail(i, "no ':' before the value");
            }
            ++i;
            if (const char* bad = cl_first_control(s.data() + i, s.data() + s.size()); bad != s.data() + s.size()) {
                return fail(size_t(bad - s.data()), "a control character in a value", errc::invalid_character);
            }
            value = string(std::string(s.substr(i)));
            return true;
        }

        std::string cl_unescape(std::string_view s) {
            std::string out;
            out.reserve(s.size());
            size_t i = 0;
            for (;;) {
                // the bytes to the next backslash, at once
                size_t b = s.find('\\', i);
                if (b == std::string_view::npos || b + 1 == s.size()) {
                    out.append(s, i);
                    return out;
                }
                out.append(s, i, b - i);
                char c = s[b + 1];
                out += c == 'n' || c == 'N' ? '\n' : c;
                i = b + 2;
            }
        }

        std::string cl_escape(std::string_view s) {
            std::string out;
            out.reserve(s.size());
            const char* p = s.data();
            const char* end = p + s.size();
            for (;;) {
                // the bytes kept as they are, at once
                const char* q = text_simd::find_first_of(p, end, text_simd::small_set('\\', ';', ',', '\n', '\r'));
                out.append(p, size_t(q - p));
                if (q == end) {
                    break;
                }
                p = q + 1;
                switch (*q) {
                    case '\\': out += "\\\\"; break;
                    case ';': out += "\\;"; break;
                    case ',': out += "\\,"; break;
                    case '\n': out += "\\n"; break;
                    default: break;   // '\r': CRLF in a text is one line break
                }
            }
            return out;
        }

        vector<string> cl_split(std::string_view s, char sep) {
            vector<string> out;
            size_t from = 0;
            for (size_t i = 0; i <= s.size(); ++i) {
                if (i == s.size() || s[i] == sep) {
                    out.push_back(string(cl_unescape(s.substr(from, i - from))));
                    from = i + 1;
                } else if (s[i] == '\\') {
                    ++i;
                }
            }
            return out;
        }

        optional<duration> cl_duration(std::string_view s) noexcept {
            size_t i = 0;
            bool neg = false;
            if (i < s.size() && (s[i] == '+' || s[i] == '-')) {
                neg = s[i] == '-';
                ++i;
            }
            if (i >= s.size() || s[i] != 'P') {
                return nullopt;
            }
            ++i;
            auto number = [&](int64_t& v) {
                size_t from = i;
                v = 0;
                while (i < s.size() && s[i] >= '0' && s[i] <= '9' && i - from < 12) {
                    v = v * 10 + (s[i] - '0');
                    ++i;
                }
                return i > from && !(i < s.size() && s[i] >= '0' && s[i] <= '9');
            };
            int64_t seconds = 0, v;
            if (i < s.size() && s[i] != 'T') {
                if (!number(v) || i >= s.size()) {
                    return nullopt;
                }
                if (s[i] == 'W') {
                    ++i;
                    if (i != s.size()) {
                        return nullopt;
                    }
                    seconds = v * 7 * 86400;
                    return duration(std::chrono::seconds(neg ? -seconds : seconds));
                }
                if (s[i] != 'D') {
                    return nullopt;
                }
                ++i;
                seconds = v * 86400;
                if (i == s.size()) {
                    return duration(std::chrono::seconds(neg ? -seconds : seconds));
                }
            }
            if (i >= s.size() || s[i] != 'T') {
                return nullopt;
            }
            ++i;
            static constexpr char units[] = {'H', 'M', 'S'};
            static constexpr int64_t scale[] = {3600, 60, 1};
            int next = 0;
            bool any = false;
            while (i < s.size()) {
                if (!number(v) || i >= s.size()) {
                    return nullopt;
                }
                int u = s[i] == 'H' ? 0 : s[i] == 'M' ? 1 : s[i] == 'S' ? 2 : -1;
                // H then M then S, none skipped between the first and the last
                if (u < next || (any && u != next)) {
                    return nullopt;
                }
                seconds += v * scale[u];
                next = u + 1;
                any = true;
                ++i;
            }
            if (!any) {
                return nullopt;
            }
            return duration(std::chrono::seconds(neg ? -seconds : seconds));
        }

        optional<duration> cl_utc_offset(std::string_view s) noexcept {
            if ((s.size() != 5 && s.size() != 7) || (s[0] != '+' && s[0] != '-')) {
                return nullopt;
            }
            int f[3] = {0, 0, 0};
            for (size_t k = 0; k + 1 < s.size(); k += 2) {
                char a = s[k + 1], b = s[k + 2];
                if (a < '0' || a > '9' || b < '0' || b > '9') {
                    return nullopt;
                }
                f[k / 2] = (a - '0') * 10 + (b - '0');
            }
            if (f[0] > 23 || f[1] > 59 || f[2] > 59) {
                return nullopt;
            }
            int64_t sec = f[0] * 3600 + f[1] * 60 + f[2];
            if (s[0] == '-' && sec == 0) {
                return nullopt;   // "-0000" is not allowed
            }
            return duration(std::chrono::seconds(s[0] == '-' ? -sec : sec));
        }

        void cl_fold(std::string_view line, std::string& out) {
            size_t at = 0;
            size_t room = 75;
            while (line.size() - at > room) {
                size_t cut = at + room;
                while (cut > at && (uint8_t(line[cut]) & 0xC0) == 0x80) {
                    --cut;
                }
                out.append(line.substr(at, cut - at));
                out += "\r\n ";
                at = cut;
                room = 74;
            }
            out.append(line.substr(at));
            out += "\r\n";
        }
    }

    optional<string> content_line::param(string_view name) const noexcept {
        std::string u = detail::cl_upper(name);
        for (const parameter& p : _d().params) {
            if (p.name.as_string_view() == u && !p.values.empty()) {
                return p.values[0];
            }
        }
        return nullopt;
    }

    string content_line::param(string_view name, const string& fallback) const noexcept {
        auto p = param(name);
        return p ? *p : fallback;
    }

    content_line content_line::with_param(string_view name, const string& value) const noexcept {
        const auto& d = _d();
        string u(detail::cl_upper(name));
        vector<parameter> ps(d.params.begin(), d.params.end());
        vector<string> vs;
        vs.push_back(value);
        bool found = false;
        for (parameter& p : ps) {
            if (p.name == u) {
                p.values = vs;
                found = true;
                break;
            }
        }
        if (!found) {
            ps.push_back(parameter{u, vs});
        }
        return detail::ContentLineAccess::make(d.group, d.name, ps, d.value);
    }

    expected<content_line, content_line::error> content_line::parse(string_view line) noexcept {
        string group, name, value;
        vector<parameter> params;
        detail::ContentLineParse e;
        auto v = line;
        if (!detail::utf8_text_valid(v.data(), v.data() + v.size())) {
            error err(errc::invalid_utf8, 0, string("invalid UTF-8"));
            return unexpected<error>(std::move(err));
        }
        if (!detail::cl_parse(v, true, group, name, params, value, e)) {
            error err(e.code, e.error_at, string(e.why));
            return unexpected<error>(std::move(err.locate(line)));
        }
        return detail::ContentLineAccess::make(group, name, params, value);
    }

    optional<int64_t> content_line::as_int() const noexcept {
        std::string_view s = _d().value.as_string_view();
        size_t i = !s.empty() && (s[0] == '+' || s[0] == '-') ? 1 : 0;
        if (i == s.size() || s.size() - i > 18) {
            return nullopt;
        }
        int64_t v = 0;
        for (size_t k = i; k < s.size(); ++k) {
            if (s[k] < '0' || s[k] > '9') {
                return nullopt;
            }
            v = v * 10 + (s[k] - '0');
        }
        return s[0] == '-' ? -v : v;
    }

    optional<bool> content_line::as_bool() const noexcept {
        std::string u = detail::cl_upper(_d().value.as_string_view());
        if (u == "TRUE") {
            return true;
        }
        if (u == "FALSE") {
            return false;
        }
        return nullopt;
    }

    optional<time::date> content_line::as_date() const noexcept {
        detail::RecMoment m;
        if (!detail::rec_moment(_d().value.as_string_view(), m)) {
            return nullopt;
        }
        return time::date(std::chrono::sys_days(std::chrono::days(detail::rec_floor_div(m.wall, 86400))));
    }

    optional<time::datetime> content_line::as_datetime() const noexcept {
        detail::RecMoment m;
        if (!detail::rec_moment(_d().value.as_string_view(), m) || m.date || !detail::cl_in_range(m.wall)) {
            return nullopt;
        }
        if (m.utc) {
            return time::datetime::from_unix(m.wall, time::zone::utc());
        }
        auto tzid = param("TZID");
        if (!tzid) {
            return nullopt;
        }
        auto z = time::zone::load(*tzid);
        if (!z) {
            return nullopt;
        }
        return detail::cl_at(m.wall, *z);
    }

    optional<time::datetime> content_line::as_datetime(const time::zone& floating) const noexcept {
        detail::RecMoment m;
        if (!detail::rec_moment(_d().value.as_string_view(), m) || m.date || !detail::cl_in_range(m.wall)) {
            return nullopt;
        }
        if (m.utc || param("TZID")) {
            return as_datetime();
        }
        return detail::cl_at(m.wall, floating);
    }

    optional<recurrence> content_line::as_recurrence() const noexcept {
        auto r = recurrence::parse(_d().value);
        if (!r) {
            return nullopt;
        }
        return *r;
    }

    string content_line::to_string() const {
        const auto& d = _d();
        if (!detail::cl_valid_name(d.name.as_string_view()) || (!d.group.empty() && !detail::cl_valid_name(d.group.as_string_view()))) {
            throw invalid_argument("sgcl::encoding::content_line::to_string: a name or a group that is none");
        }
        std::string line;
        if (!d.group.empty()) {
            line.append(d.group.as_string_view());
            line += '.';
        }
        line.append(d.name.as_string_view());
        for (const parameter& p : d.params) {
            if (!detail::cl_valid_name(p.name.as_string_view())) {
                throw invalid_argument("sgcl::encoding::content_line::to_string: a parameter's name that is none");
            }
            line += ';';
            line.append(p.name.as_string_view());
            line += '=';
            for (size_t i = 0; i < p.values.size(); ++i) {
                if (i) {
                    line += ',';
                }
                std::string v;
                bool quote = false;
                for (char c : p.values[i].as_string_view()) {
                    switch (c) {
                        case '\n': v += "^n"; break;
                        case '^': v += "^^"; break;
                        case '"': v += "^'"; break;
                        case '\r': break;
                        default:
                            quote = quote || c == ':' || c == ';' || c == ',';
                            v += uint8_t(c) < 0x20 && c != '\t' ? ' ' : c;
                    }
                }
                if (quote) {
                    line += '"';
                    line += v;
                    line += '"';
                } else {
                    line += v;
                }
            }
        }
        line += ':';
        // a control character has no place in a value: a space for it
        for (const char *p = d.value.data(), *end = p + d.value.size(); p != end;) {
            const char* q = cl_first_control(p, end);
            line.append(p, size_t(q - p));
            if (q == end) {
                break;
            }
            line += ' ';
            p = q + 1;
        }
        std::string out;
        detail::cl_fold(line, out);
        return string(out);
    }

    bool operator==(const content_line& a, const content_line& b) noexcept {
        const auto& x = a._d();
        const auto& y = b._d();
        if (x.group != y.group || x.name != y.name || x.value != y.value || x.params.size() != y.params.size()) {
            return false;
        }
        for (size_t i = 0; i < x.params.size(); ++i) {
            const auto& p = x.params[i];
            const auto& q = y.params[i];
            if (p.name != q.name || p.values.size() != q.values.size() || !std::equal(p.values.begin(), p.values.end(), q.values.begin())) {
                return false;
            }
        }
        return true;
    }
}

namespace sgcl::inline v1::encoding {
    namespace detail {
        time::datetime cl_at(int64_t wall, const time::zone& z) noexcept {
            int64_t day = rec_floor_div(wall, 86400);
            int64_t sod = wall - day * 86400;
            return time::date(std::chrono::sys_days(std::chrono::days(day))).at(int(sod / 3600), int(sod / 60 % 60), int(sod % 60), z);
        }
    }

    content_line::content_line() noexcept
    : _data(make_tracked<detail::ContentLineData>()) {
    }

    content_line::content_line(string_view name, const string& value) noexcept
    : content_line(detail::ContentLineAccess::make(string(), string(detail::cl_upper(name)), slice<const parameter>(), value)) {
    }

    content_line::content_line(string_view name, const vector<parameter>& params, const string& value) noexcept
    : content_line(detail::ContentLineAccess::make(string(), string(detail::cl_upper(name)), [&] {
          vector<parameter> v;
          for (const parameter& p : params) {
              v.push_back(parameter{string(detail::cl_upper(p.name.as_string_view())), p.values});
          }
          return v;
      }(), value)) {
    }

    content_line content_line::with_group(const string& group) const noexcept {
        const auto& d = _d();
        return detail::ContentLineAccess::make(group, d.name, d.params, d.value);
    }
}
