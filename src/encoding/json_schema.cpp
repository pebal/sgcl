//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/encoding/json_schema.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/frame_stack.h>
#include <sgcl/core/detail/keyed_hash.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/work_budget.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/error.h>
#include <sgcl/encoding/json.h>
#include <sgcl/txt/regex.h>

#include <sgcl/encoding/json_schema.h>
#include <cmath>
#include <src/encoding/detail/kind_values.h>
#include <algorithm>
#include <charconv>
#include <src/encoding/json_schema_state.h>

#include <bit>
#include <cassert>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace sgcl::inline v1::encoding {
    namespace detail {
        // a keyword's value: the node's run of the schema's list (above every
        // use); null for a keyword it does not have (values[0]), as a slot of
        // every keyword read
        SGCL_INLINE_HOT const json& JsonSchemaValidator::_kw(const SchemaNode& n, SchemaKw k) const noexcept {
            return _d.values[n.contains(k) ? n.slot(k) : 0];
        }

        namespace {
            // The work budget's terms (DESIGN 955): steps a unit, and the
            // floor. 16, not WorkBudget's 64 (fix round 3, the coordinator's
            // decision): a step costs up to about 140 ns in Release (a $ref
            // entered; a keyword's up to about 58, a regex run's 32 machine
            // steps about 76, a pattern's scan step about 22), so 16 holds a
            // 1 MiB fan-out to about 1.3 s.
            // What legitimate validations take of it depends on their
            // regexes: twitter.json 2252 steps of about 6.2 million; 50 000
            // country codes against an alternation of 249 (a run of about
            // 800 machine steps a code) 0.54, 20 000 words against one of 100
            // 0.18 (JsonSchema_Tests.APatternIsChargedTheStepsOfItsRun)
            constexpr uint64_t StepsPerUnit = 16;
            constexpr uint64_t StepsFloor = uint64_t(1) << 16;

            // A value's units: one a value (a scalar, an array, an object)
            // and a byte of each string and key, about the bytes of its
            // compact text (a number of several digits counts one). Walked
            // on an explicit stack: the depth is the value's
            uint64_t value_units(const json& v) noexcept {
                struct Level {
                    const json* v;
                    size_t next;
                };
                sgcl::detail::FrameStack<Level, 16> stack;
                uint64_t units = 1;
                if (v.size() == 0) {
                    return v.is_string() ? units + v.as_string().size() : units;
                }
                Level& root = stack.push();
                root = Level{&v, 0};
                while (stack.size()) {
                    Level& l = stack.top();
                    if (l.next == l.v->size()) {
                        stack.pop();
                        continue;
                    }
                    const size_t i = l.next++;
                    const json& c = JsonAccess::child(*l.v, i);
                    units += 1 + (l.v->is_object() ? JsonAccess::key(*l.v, i).size() : 0);
                    if (c.is_string()) {
                        units += c.as_string().size();
                    } else if (c.size()) {
                        Level& below = stack.push();
                        below = Level{&c, 0};
                    }
                }
                return units;
            }

            // The steps of a result's annotations merged into another's:
            // the names and items they carry (DESIGN 955)
            template<class R>
            uint64_t merge_cost(const R& r) noexcept {
                return r.props.size() + (r.item_set ? r.item_set->size() : 0);
            }

            // The machine's steps a step of the budget (_pattern): a regex's
            // run is charged the steps it took (RegexAccess::contains), not
            // its program's work on every code point, which stopped legitimate
            // values checked once against a long alternation (fix round 5).
            // A machine's step costs about 2.4 to 3.4 ns in Release (a long
            // alternation, the ([a-c]{5}){5}[d-z] fan), so 32 of them are
            // about a schema object's time, 75 to 110 ns
            constexpr uint64_t RegexStepsAStep = 32;

            // The steps of the scans to where a pattern's match may begin
            // (_pattern), which the machine counts none of: a step and one
            // for every 64 bytes, times 1 + the length of the run every match
            // contains when it is 2 bytes or more (RegexAccess::required_size;
            // one byte is a memchr). The scan compares a candidate place byte
            // by byte, up to the run's length (fix round 6, R5-1: a 64-byte
            // run over a megabyte of candidates took 21 ms against 15.6
            // thousand steps), and the search may scan the text before its
            // first candidate twice; saturating
            uint64_t scan_cost(size_t bytes, size_t required) noexcept {
                const uint64_t per = required >= 2 ? 1 + uint64_t(required) : 1;
                uint64_t product;
                if (__builtin_mul_overflow(uint64_t(bytes), per, &product)) {
                    return UINT64_MAX / 2;
                }
                return 1 + product / 64;
            }

            // The steps of hashing a value (an enum's lookup): its units, a
            // scalar's without a walk
            uint64_t hash_cost(const json& v) noexcept {
                if (v.is_string()) {
                    return 1 + v.as_string().size() / 64;
                }
                return v.size() ? value_units(v) : 1;
            }

            // 16 a unit of the schema and the instance, and the floor;
            // UINT64_MAX past the type
            uint64_t default_budget(uint64_t schema_units, uint64_t instance_units) noexcept {
                uint64_t units, steps;
                if (__builtin_add_overflow(schema_units, instance_units, &units) || __builtin_mul_overflow(units, StepsPerUnit, &steps) ||
                    __builtin_add_overflow(steps, StepsFloor, &steps)) {
                    return UINT64_MAX;
                }
                return steps;
            }
        }

        UriParts uri_split(std::string_view s) {
            UriParts u;
            size_t i = 0;
            size_t colon = s.find(':');
            size_t stop = s.find_first_of("/?#");
            if (colon != std::string_view::npos && colon > 0 && (stop == std::string_view::npos || colon < stop)) {
                bool ok = (s[0] | 32) >= 'a' && (s[0] | 32) <= 'z';
                for (size_t k = 1; k < colon && ok; ++k) {
                    char c = s[k];
                    ok = ((c | 32) >= 'a' && (c | 32) <= 'z') || (c >= '0' && c <= '9') || c == '+' || c == '-' || c == '.';
                }
                if (ok) {
                    u.scheme.assign(s.substr(0, colon));
                    u.has_scheme = true;
                    i = colon + 1;
                }
            }
            if (s.substr(i, 2) == "//") {
                size_t end = s.find_first_of("/?#", i + 2);
                if (end == std::string_view::npos) {
                    end = s.size();
                }
                u.authority.assign(s.substr(i + 2, end - i - 2));
                u.has_authority = true;
                i = end;
            }
            size_t end = s.find_first_of("?#", i);
            if (end == std::string_view::npos) {
                end = s.size();
            }
            u.path.assign(s.substr(i, end - i));
            i = end;
            if (i < s.size() && s[i] == '?') {
                end = s.find('#', i);
                if (end == std::string_view::npos) {
                    end = s.size();
                }
                u.query.assign(s.substr(i + 1, end - i - 1));
                u.has_query = true;
                i = end;
            }
            if (i < s.size() && s[i] == '#') {
                u.fragment.assign(s.substr(i + 1));
                u.has_fragment = true;
            }
            return u;
        }

        std::string uri_remove_dots(std::string_view in) {
            std::string out;
            std::string s(in);
            while (!s.empty()) {
                if (s.compare(0, 3, "../") == 0) {
                    s.erase(0, 3);
                } else if (s.compare(0, 2, "./") == 0) {
                    s.erase(0, 2);
                } else if (s.compare(0, 3, "/./") == 0) {
                    s.replace(0, 3, "/");
                } else if (s == "/.") {
                    s = "/";
                } else if (s.compare(0, 4, "/../") == 0 || s == "/..") {
                    s = s.size() == 3 ? std::string("/") : s.substr(3);
                    size_t last = out.rfind('/');
                    out.erase(last == std::string::npos ? 0 : last);
                } else if (s == "." || s == "..") {
                    s.clear();
                } else {
                    size_t start = s[0] == '/' ? 1 : 0;
                    size_t next = s.find('/', start);
                    if (next == std::string::npos) {
                        next = s.size();
                    }
                    out.append(s, 0, next);
                    s.erase(0, next);
                }
            }
            return out;
        }

        std::string uri_join(const UriParts& u) {
            std::string r;
            if (u.has_scheme) {
                r += u.scheme + ':';
            }
            if (u.has_authority) {
                r += "//" + u.authority;
            }
            r += u.path;
            if (u.has_query) {
                r += '?' + u.query;
            }
            if (u.has_fragment) {
                r += '#' + u.fragment;
            }
            return r;
        }

        std::string uri_resolve(std::string_view base, std::string_view ref) {
            if (!ref.empty() && ref[0] == '#') {
                // a fragment alone (RFC 3986 5.2.2: the base's every part but
                // its fragment, the reference's fragment): one string made,
                // the base not split into copies of its parts first
                const std::string_view whole = base.substr(0, base.find('#'));
                std::string out;
                out.reserve(whole.size() + ref.size());
                out.append(whole);
                out.append(ref);
                return out;
            }
            UriParts b = uri_split(base), r = uri_split(ref), t;
            if (r.has_scheme) {
                t = r;
                t.path = uri_remove_dots(r.path);
            } else {
                if (r.has_authority) {
                    t.authority = r.authority;
                    t.has_authority = true;
                    t.path = uri_remove_dots(r.path);
                    t.query = r.query;
                    t.has_query = r.has_query;
                } else {
                    if (r.path.empty()) {
                        t.path = b.path;
                        t.query = r.has_query ? r.query : b.query;
                        t.has_query = r.has_query || b.has_query;
                    } else {
                        if (r.path[0] == '/') {
                            t.path = uri_remove_dots(r.path);
                        } else {
                            std::string merged;
                            if (b.has_authority && b.path.empty()) {
                                merged = "/" + r.path;
                            } else {
                                size_t last = b.path.rfind('/');
                                merged = (last == std::string::npos ? std::string() : b.path.substr(0, last + 1)) + r.path;
                            }
                            t.path = uri_remove_dots(merged);
                        }
                        t.query = r.query;
                        t.has_query = r.has_query;
                    }
                    t.authority = b.authority;
                    t.has_authority = b.has_authority;
                }
                t.scheme = b.scheme;
                t.has_scheme = b.has_scheme;
            }
            t.fragment = r.fragment;
            t.has_fragment = r.has_fragment;
            return uri_join(t);
        }

        std::string uri_unpercent(std::string_view s) {
            std::string out;
            for (size_t i = 0; i < s.size(); ++i) {
                auto hex = [](char c) { return c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : -1; };
                if (s[i] == '%' && i + 2 < s.size() && hex(s[i + 1]) >= 0 && hex(s[i + 2]) >= 0) {
                    out += char(hex(s[i + 1]) * 16 + hex(s[i + 2]));
                    i += 2;
                } else {
                    out += s[i];
                }
            }
            return out;
        }

        std::string pointer_token(std::string_view key) {
            std::string out;
            for (char c : key) {
                if (c == '~') {
                    out += "~0";
                } else if (c == '/') {
                    out += "~1";
                } else {
                    out += c;
                }
            }
            return out;
        }

        bool fmt_digits(std::string_view s, size_t at, size_t n) noexcept {
            if (at + n > s.size()) {
                return false;
            }
            for (size_t i = 0; i < n; ++i) {
                if (s[at + i] < '0' || s[at + i] > '9') {
                    return false;
                }
            }
            return true;
        }

        int fmt_num(std::string_view s, size_t at, size_t n) noexcept {
            int v = 0;
            for (size_t i = 0; i < n; ++i) {
                v = v * 10 + (s[at + i] - '0');
            }
            return v;
        }

        bool fmt_date(std::string_view s) noexcept {
            if (s.size() != 10 || !fmt_digits(s, 0, 4) || s[4] != '-' || !fmt_digits(s, 5, 2) || s[7] != '-' || !fmt_digits(s, 8, 2)) {
                return false;
            }
            int y = fmt_num(s, 0, 4), m = fmt_num(s, 5, 2), d = fmt_num(s, 8, 2);
            static constexpr int days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
            bool leap = (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
            return m >= 1 && m <= 12 && d >= 1 && d <= days[m - 1] + (m == 2 && leap);
        }

        bool fmt_time(std::string_view s) noexcept {
            if (s.size() < 9 || !fmt_digits(s, 0, 2) || s[2] != ':' || !fmt_digits(s, 3, 2) || s[5] != ':' || !fmt_digits(s, 6, 2)) {
                return false;
            }
            int h = fmt_num(s, 0, 2), m = fmt_num(s, 3, 2), sec = fmt_num(s, 6, 2);
            size_t i = 8;
            if (i < s.size() && s[i] == '.') {
                size_t f = ++i;
                while (i < s.size() && s[i] >= '0' && s[i] <= '9') {
                    ++i;
                }
                if (i == f) {
                    return false;
                }
            }
            if (i >= s.size()) {
                return false;
            }
            int off = 0;
            if ((s[i] | 32) == 'z') {
                ++i;
            } else if ((s[i] == '+' || s[i] == '-') && fmt_digits(s, i + 1, 2) && i + 6 == s.size() && s[i + 3] == ':' && fmt_digits(s, i + 4, 2)) {
                int oh = fmt_num(s, i + 1, 2), om = fmt_num(s, i + 4, 2);
                if (oh > 23 || om > 59) {
                    return false;
                }
                off = (s[i] == '-' ? -1 : 1) * (oh * 60 + om);
                i += 6;
            } else {
                return false;
            }
            if (i != s.size() || h > 23 || m > 59 || sec > 60) {
                return false;
            }
            if (sec == 60) {
                int utc = ((h * 60 + m - off) % 1440 + 1440) % 1440;
                return utc == 23 * 60 + 59;
            }
            return true;
        }

        bool fmt_duration(std::string_view s) noexcept {
            if (s.size() < 3 || s[0] != 'P') {
                return false;
            }
            size_t i = 1;
            auto num = [&]() {
                size_t f = i;
                while (i < s.size() && s[i] >= '0' && s[i] <= '9') {
                    ++i;
                }
                return i > f;
            };
            if (s[i] != 'T') {
                // weeks alone, or Y M D in order
                const char order[] = {'Y', 'M', 'D'};
                int next = 0;
                bool any = false;
                while (i < s.size() && s[i] != 'T') {
                    if (!num() || i >= s.size()) {
                        return false;
                    }
                    if (s[i] == 'W') {
                        return !any && i + 1 == s.size();
                    }
                    int k = -1;
                    for (int j = next; j < 3; ++j) {
                        if (s[i] == order[j]) {
                            k = j;
                        }
                    }
                    if (k < 0) {
                        return false;
                    }
                    next = k + 1;
                    any = true;
                    ++i;
                }
                if (i == s.size()) {
                    return any;
                }
            }
            ++i;   // T
            const char order[] = {'H', 'M', 'S'};
            int next = 0;
            bool any = false;
            while (i < s.size()) {
                if (!num() || i >= s.size()) {
                    return false;
                }
                int k = -1;
                for (int j = next; j < 3; ++j) {
                    if (s[i] == order[j]) {
                        k = j;
                    }
                }
                if (k < 0) {
                    return false;
                }
                next = k + 1;
                any = true;
                ++i;
            }
            return any;
        }

        bool fmt_ipv4(std::string_view s) noexcept {
            int parts = 0;
            size_t i = 0;
            while (parts < 4) {
                size_t f = i;
                while (i < s.size() && s[i] >= '0' && s[i] <= '9' && i - f < 3) {
                    ++i;
                }
                if (i == f || (i - f > 1 && s[f] == '0') || fmt_num(s, f, i - f) > 255) {
                    return false;
                }
                ++parts;
                if (parts < 4) {
                    if (i >= s.size() || s[i] != '.') {
                        return false;
                    }
                    ++i;
                }
            }
            return i == s.size();
        }

        bool fmt_ipv6(std::string_view s) noexcept {
            if (s.empty()) {
                return false;
            }
            int groups = 0;
            bool gap = false;
            size_t i = 0;
            if (s.substr(0, 2) == "::") {
                gap = true;
                i = 2;
                if (i == s.size()) {
                    return true;
                }
            } else if (s[0] == ':') {
                return false;
            }
            while (i < s.size()) {
                size_t f = i;
                while (i < s.size() && std::isxdigit(uint8_t(s[i])) && i - f < 4) {
                    ++i;
                }
                if (i < s.size() && s[i] == '.') {
                    // an IPv4 address in the last 32 bits
                    if (!fmt_ipv4(s.substr(f))) {
                        return false;
                    }
                    groups += 2;
                    i = s.size();
                    break;
                }
                if (i == f) {
                    return false;
                }
                ++groups;
                if (i == s.size()) {
                    break;
                }
                if (s[i] != ':') {
                    return false;
                }
                ++i;
                if (i < s.size() && s[i] == ':') {
                    if (gap) {
                        return false;
                    }
                    gap = true;
                    ++i;
                    if (i == s.size()) {
                        break;
                    }
                } else if (i == s.size()) {
                    return false;
                }
            }
            return gap ? groups < 8 : groups == 8;
        }

        bool fmt_hostname(std::string_view s) noexcept {
            if (s.empty() || s.size() > 253) {
                return false;
            }
            size_t i = 0;
            while (i <= s.size()) {
                size_t end = s.find('.', i);
                if (end == std::string_view::npos) {
                    end = s.size();
                }
                std::string_view label = s.substr(i, end - i);
                if (label.empty() || label.size() > 63 || label.front() == '-' || label.back() == '-') {
                    return false;
                }
                for (char c : label) {
                    if (!(std::isalnum(uint8_t(c)) || c == '-')) {
                        return false;
                    }
                }
                i = end + 1;
                if (end == s.size()) {
                    break;
                }
            }
            return true;
        }

        bool fmt_email(std::string_view s) noexcept {
            size_t at = s.rfind('@');
            if (at == std::string_view::npos || at == 0 || at + 1 >= s.size()) {
                return false;
            }
            std::string_view local = s.substr(0, at), domain = s.substr(at + 1);
            if (local.front() == '.' || local.back() == '.' || local.find("..") != std::string_view::npos) {
                return false;
            }
            for (char c : local) {
                if (!(std::isalnum(uint8_t(c)) || std::string_view("!#$%&'*+/=?^_`{|}~-.").find(c) != std::string_view::npos)) {
                    return false;
                }
            }
            if (domain.front() == '[' && domain.back() == ']') {
                std::string_view lit = domain.substr(1, domain.size() - 2);
                return lit.substr(0, 5) == "IPv6:" ? fmt_ipv6(lit.substr(5)) : fmt_ipv4(lit);
            }
            return fmt_hostname(domain);
        }

        bool fmt_uri_chars(std::string_view s) noexcept {
            for (size_t i = 0; i < s.size(); ++i) {
                auto c = uint8_t(s[i]);
                if (c == '%') {
                    if (i + 2 >= s.size() || !std::isxdigit(uint8_t(s[i + 1])) || !std::isxdigit(uint8_t(s[i + 2]))) {
                        return false;
                    }
                    continue;
                }
                if (c <= 0x20 || c >= 0x7F || std::string_view("\"<>\\^`{|}").find(char(c)) != std::string_view::npos) {
                    return false;
                }
            }
            return true;
        }

        bool fmt_uri_reference(std::string_view s) noexcept {
            if (!fmt_uri_chars(s)) {
                return false;
            }
            UriParts u = uri_split(s);
            return u.fragment.find('#') == std::string::npos;
        }

        bool fmt_uuid(std::string_view s) noexcept {
            if (s.size() != 36) {
                return false;
            }
            for (size_t i = 0; i < 36; ++i) {
                if (i == 8 || i == 13 || i == 18 || i == 23 ? s[i] != '-' : !std::isxdigit(uint8_t(s[i]))) {
                    return false;
                }
            }
            return true;
        }

        bool fmt_json_pointer(std::string_view s) noexcept {
            if (!s.empty() && s[0] != '/') {
                return false;
            }
            for (size_t i = 0; i < s.size(); ++i) {
                if (s[i] == '~' && (i + 1 >= s.size() || (s[i + 1] != '0' && s[i + 1] != '1'))) {
                    return false;
                }
            }
            return true;
        }

        bool fmt_relative_json_pointer(std::string_view s) noexcept {
            size_t i = 0;
            while (i < s.size() && s[i] >= '0' && s[i] <= '9') {
                ++i;
            }
            if (i == 0 || (i > 1 && s[0] == '0')) {
                return false;
            }
            return (i + 1 == s.size() && s[i] == '#') || fmt_json_pointer(s.substr(i));
        }

        bool fmt_check(std::string_view format, std::string_view s) noexcept {
            if (format == "date-time") return fmt_datetime(s);
            if (format == "date") return fmt_date(s);
            if (format == "time") return fmt_time(s);
            if (format == "duration") return fmt_duration(s);
            if (format == "email" || format == "idn-email") return fmt_email(s);
            if (format == "hostname" || format == "idn-hostname") return fmt_hostname(s);
            if (format == "ipv4") return fmt_ipv4(s);
            if (format == "ipv6") return fmt_ipv6(s);
            if (format == "uri" || format == "iri") return fmt_uri(s);
            if (format == "uri-reference" || format == "iri-reference") return fmt_uri_reference(s);
            if (format == "uuid") return fmt_uuid(s);
            if (format == "json-pointer") return fmt_json_pointer(s);
            if (format == "relative-json-pointer") return fmt_relative_json_pointer(s);
            if (format == "regex") return bool(txt::regex::compile(string(std::string(s))));
            return true;
        }

        bool schema_decimal(const json& n, __int128& digits, int64_t& exp) noexcept {
            std::string text;
            if (auto t = n.number_text()) {
                text.assign(t->as_string_view());
            } else if (auto i = encoding::detail::number_int(n)) {
                text = std::to_string(*i);
            } else if (auto u = encoding::detail::number_uint(n)) {
                text = std::to_string(*u);
            } else {
                char b[64];
                auto r = std::to_chars(b, b + sizeof b, n.as_double(0.0));
                text.assign(b, r.ptr);
            }
            bool neg = !text.empty() && text[0] == '-';
            size_t i = neg ? 1 : 0;
            digits = 0;
            exp = 0;
            int ndig = 0;
            bool frac = false;
            for (; i < text.size(); ++i) {
                char c = text[i];
                if (c == '.') {
                    frac = true;
                } else if (c >= '0' && c <= '9') {
                    if (ndig > 36) {
                        return false;
                    }
                    digits = digits * 10 + (c - '0');
                    if (digits != 0) {
                        ++ndig;
                    }
                    if (frac) {
                        --exp;
                    }
                } else if (c == 'e' || c == 'E') {
                    int64_t e = 0;
                    auto r = std::from_chars(text.data() + i + 1 + (text[i + 1] == '+'), text.data() + text.size(), e);
                    if (r.ec != std::errc()) {
                        return false;
                    }
                    if (e > (int64_t(1) << 61) || e < -(int64_t(1) << 61)) {
                        return false;
                    }
                    exp += e;
                    break;
                } else {
                    return false;
                }
            }
            if (neg) {
                digits = -digits;
            }
            return true;
        }

        bool schema_multiple(const json& a, const json& b) noexcept {
            __int128 da, db;
            int64_t ea, eb;
            if (schema_decimal(a, da, ea) && schema_decimal(b, db, eb) && db != 0) {
                if (da == 0) {
                    return true;
                }
                // scale to the smaller exponent
                bool fits = true;
                auto scale = [&](__int128& d, int64_t by) {
                    for (int64_t k = 0; k < by; ++k) {
                        if (d > (__int128(1) << 120) / 10 || d < -((__int128(1) << 120) / 10)) {
                            fits = false;
                            return;
                        }
                        d *= 10;
                    }
                };
                if (ea > eb) {
                    if (ea - eb > 40) {
                        fits = false;
                    } else {
                        scale(da, ea - eb);
                    }
                } else if (eb > ea) {
                    if (eb - ea > 40) {
                        // b is far larger than a: a multiple only of 0
                        return false;
                    }
                    scale(db, eb - ea);
                }
                if (fits) {
                    return da % db == 0;
                }
            }
            double x = a.as_double(0.0), m = b.as_double(0.0);
            if (m == 0) {
                return false;
            }
            double q = x / m;
            if (!std::isfinite(q)) {
                return false;
            }
            return std::fabs(q - std::nearbyint(q)) <= 1e-9 * std::max(1.0, std::fabs(q));
        }

        bool schema_integer(const json& n) noexcept {
            if (!n.is_number()) {
                return false;
            }
            if (encoding::detail::number_int(n) || encoding::detail::number_uint(n)) {
                return true;
            }
            __int128 d;
            int64_t e;
            if (schema_decimal(n, d, e)) {
                if (e >= 0 || d == 0) {
                    return true;
                }
                for (; e < 0; ++e) {
                    if (d % 10 != 0) {
                        return false;
                    }
                    d /= 10;
                }
                return true;
            }
            double v = n.as_double(0.5);
            return std::isfinite(v) && std::trunc(v) == v;
        }

        int schema_compare(const json& a, const json& b) noexcept {
            __int128 da, db;
            int64_t ea, eb;
            if (schema_decimal(a, da, ea) && schema_decimal(b, db, eb) && std::abs(ea - eb) <= 30) {
                // the same exponent, when it fits
                bool ok = true;
                auto up = [&](__int128& d, int64_t by) {
                    for (int64_t k = 0; k < by; ++k) {
                        if (d > (__int128(1) << 120) / 10 || d < -((__int128(1) << 120) / 10)) {
                            ok = false;
                            return;
                        }
                        d *= 10;
                    }
                };
                if (ea > eb) {
                    up(da, ea - eb);
                } else {
                    up(db, eb - ea);
                }
                if (ok) {
                    return da < db ? -1 : da > db ? 1 : 0;
                }
            }
            double x = a.as_double(0.0), y = b.as_double(0.0);
            return x < y ? -1 : x > y ? 1 : 0;
        }

        std::string schema_number_key(std::string_view literal) noexcept {
            NormalDecimal d = normal_decimal(literal);
            std::string key(1, d.negative ? '-' : '+');
            key += d.digits;
            key += 'e';
            key += std::to_string(d.point);
            return key;
        }

        namespace {
            constexpr uint64_t ExactInDouble = uint64_t(1) << 53;   // integers a double holds exactly, every one its own

            // A number == may call equal to one of another kind: kept as
            // text, or an integer past what a double holds exactly
            bool schema_wide_number(const json& x) noexcept {
                if (x.number_text()) {
                    return true;
                }
                if (!x.is_number() || JsonAccess::is_double(x)) {
                    return false;
                }
                if (const optional<int64_t> si = encoding::detail::number_int(x)) {
                    return *si > int64_t(ExactInDouble) || *si < -int64_t(ExactInDouble);
                }
                return encoding::detail::number_uint(x).has_value();
            }

            // uniqueItems of an array without wide numbers (DESIGN 955, fix
            // round 3): equal items have equal hashes, so the items sorted
            // by (hash, place) and each run of one hash compared within
            // itself: one buffer of n pairs and a sort, O(n log n), where a
            // table node an item cost an allocation each and every integer
            // a decimal key of its digits. The pair is the general loop's: the
            // first item with an equal one before it, and that one (the
            // only one: two equal before it would have been found first)
            optional<pair<size_t, size_t>> schema_equal_items_by_hash(const json& a) noexcept {
                const size_t n = a.size();
                std::vector<pair<size_t, size_t>> keys(n);
                for (size_t i = 0; i < n; ++i) {
                    keys[i] = {a[i].hash(), i};
                }
                std::sort(keys.begin(), keys.end());
                optional<pair<size_t, size_t>> first;
                for (size_t g = 0; g < n;) {
                    size_t end = g + 1;
                    while (end < n && keys[end].first == keys[g].first) {
                        ++end;
                    }
                    // the run's items by place: the first with an equal one
                    // before it is the run's least
                    for (size_t k = g + 1; k < end; ++k) {
                        const size_t i = keys[k].second;
                        if (first && first->second < i) {
                            break;
                        }
                        bool found = false;
                        for (size_t m = g; m < k; ++m) {
                            if (a[keys[m].second] == a[i]) {
                                first = pair<size_t, size_t>(keys[m].second, i);
                                found = true;
                                break;
                            }
                        }
                        if (found) {
                            break;
                        }
                    }
                    g = end;
                }
                return first;
            }
        }

        optional<pair<size_t, size_t>> schema_equal_items(const json& a) noexcept {
            const size_t n = a.size();
            bool wide_any = false;
            for (size_t i = 0; i < n && !wide_any; ++i) {
                wide_any = schema_wide_number(a[i]);
            }
            if (!wide_any) {
                return schema_equal_items_by_hash(a);
            }
            std::unordered_multimap<size_t, size_t, sgcl::detail::KeyedHash> seen;   // the items but the wide numbers, by hash
            std::unordered_multimap<std::string, size_t, sgcl::detail::KeyedHash, std::equal_to<>> exact;   // wide numbers by value
            std::unordered_map<uint64_t, size_t, sgcl::detail::KeyedHash> wide_doubles;   // a wide number's double: the first of it
            auto double_key = [](double d) noexcept { return std::bit_cast<uint64_t>(d == 0 ? 0.0 : d); };
            constexpr uint64_t Exact = ExactInDouble;
            for (size_t i = 0; i < n; ++i) {
                const json& x = a[i];
                const auto lit = x.number_text();
                const bool dbl = JsonAccess::is_double(x);
                const bool integer = x.is_number() && !lit && !dbl;   // held as an int64 or an uint64
                const optional<int64_t> si = integer ? encoding::detail::number_int(x) : nullopt;
                const optional<uint64_t> su = integer && !si ? encoding::detail::number_uint(x) : nullopt;
                const bool wide = lit || (si && (*si > int64_t(Exact) || *si < -int64_t(Exact))) || su;
                // the items before it that == may call equal: of its hash
                // (a wide number's: the doubles and the integers within
                // 2^53 of its double, one each)
                const size_t h = x.hash();
                auto [lo, hi] = seen.equal_range(h);
                for (auto it = lo; it != hi; ++it) {
                    if (a[it->second] == x) {
                        return pair<size_t, size_t>(it->second, i);
                    }
                }
                // the wide numbers of its value: of a text, or of an integer
                // (its digits); == decides (a text 1.0 kept as text is no
                // integer's), and a value holds at most a text and an
                // integer that == calls apart
                optional<std::string> key;
                if (lit) {
                    key = schema_number_key(lit->as_string_view());
                } else if (si) {
                    key = schema_number_key(std::to_string(*si));
                } else if (su) {
                    key = schema_number_key(std::to_string(*su));
                }
                if (key) {
                    auto [el, eh] = exact.equal_range(*key);
                    for (auto it = el; it != eh; ++it) {
                        if (a[it->second] == x) {
                            return pair<size_t, size_t>(it->second, i);
                        }
                    }
                }
                if (dbl && !wide_doubles.empty()) {
                    // a double against the wide numbers of its double before it
                    if (auto d = encoding::detail::number_double(x)) {
                        auto w = wide_doubles.find(double_key(*d));
                        if (w != wide_doubles.end() && a[w->second] == x) {
                            return pair<size_t, size_t>(w->second, i);
                        }
                    }
                }
                if (wide) {
                    exact.emplace(*key, i);
                    if (auto d = encoding::detail::number_double(x)) {
                        wide_doubles.try_emplace(double_key(*d), i);
                    }
                    continue;
                }
                seen.emplace(h, i);
            }
            return nullopt;
        }

        bool JsonSchemaCompiler::add_document(const json& doc, const std::string& base, error& e) {
            const uint64_t units = value_units(doc);
            _d.units = _d.units + units < _d.units ? UINT64_MAX : _d.units + units;
            _uri_budget += UriBudgetRatio * base.size();
            const uint32_t b = _uri(base);
            return _scan(doc, b, b, "", e);
        }

        uint32_t JsonSchemaCompiler::_uri(std::string_view uri, const string* have) {
            // looked up by a view first: a string made only for a URI new to the list
            if (auto known = _d.uri_ids.find(uri); known != _d.uri_ids.end()) {
                return known->second;
            }
            _d.uris.push_back(have ? *have : string(uri));
            const uint32_t at = uint32_t(_d.uris.size() - 1);
            _d.uri_ids.insert_or_assign(_d.uris[at], at);
            return at;
        }

        bool JsonSchemaCompiler::_spend(size_t n, const std::string& where, error& e) {
            _uri_spent += n;
            if (_uri_spent <= _uri_budget) {
                return true;
            }
            return _fail(errc::limit_exceeded, where,
                         "URIs resolved from the schema's $id and $ref values longer in all than " + std::to_string(UriBudgetRatio) + " bytes a byte of those values and of the base URIs, and 64 KiB (" +
                             std::to_string(_uri_spent) + " bytes against a budget of " + std::to_string(_uri_budget) + ")",
                         e);
        }

        bool JsonSchemaCompiler::_scan(const json& s, uint32_t base, uint32_t resource, const std::string& pointer, error& e) {
            const size_t bottom = _frames.size();
            const size_t from = bottom ? _frames.top().p_end : 0;
            _sp.resize(from);
            _sp += pointer;
            bool ok = _enter(s, base, resource, from, _sp.size(), e);
            while (ok && _frames.size() > bottom) {
                ScanFrame& f = _frames.top();
                const json* child = nullptr;
                size_t start = 0;
                const int r = _next(f, child, start, e);
                if (r == 0) {
                    _frames.pop();
                } else {
                    ok = r > 0 && _enter(*child, f.base, f.resource, start, _sp.size(), e);
                }
            }
            while (_frames.size() > bottom) {
                _frames.pop();
            }
            return ok;
        }

        bool JsonSchemaCompiler::_enter(const json& s, uint32_t base_in, uint32_t resource_in, size_t p_start, size_t p_end, error& e) {
            // the place, written out only for what keeps it or reports it
            auto pointer = [&] { return _sp.substr(p_start, p_end - p_start); };
            if (s.type() == json::kind::boolean) {
                if (p_start == p_end && !_late) {
                    _d.resources.insert_or_assign(resource_in, SchemaPlace{s, _d.uris[base_in], _d.uris[resource_in], string(), base_in, resource_in});
                }
                return true;
            }
            if (!s.is_object()) {
                return _fail(errc::type_mismatch, pointer(), "a schema that is no object and no boolean", e);
            }
            _index_node(s);
            // the parent's URIs; an $id makes a new one
            uint32_t base = base_in;
            uint32_t resource = resource_in;
            bool own = false;   // an $id: its pointer in its own resource empty
            // the members looked up by views of their names: no managed key
            // made a lookup (a string of each name a schema object, 9 of
            // them, was most of what an object of no keyword cost)
            auto member = [&](std::string_view name) { return JsonAccess::find(s, name); };
            if (const json* m = member("$schema")) {
                if (!m->is_string()) {
                    return _fail(errc::type_mismatch, pointer(), "$schema that is no string", e);
                }
                auto v = m->as_string();
                std::string u(v.as_string_view());
                if (uri_without_fragment(u) != SchemaDraft || (u.find('#') != std::string::npos && u.back() != '#')) {
                    return _fail(errc::unsupported_value, pointer(), "$schema of another draft than 2020-12: " + u, e);
                }
            }
            if (const json* m = member("$id")) {
                if (!m->is_string()) {
                    return _fail(errc::type_mismatch, pointer(), "$id that is no string", e);
                }
                auto v = m->as_string();
                _uri_budget += UriBudgetRatio * v.size();
                std::string id = uri_resolve(_d.uris[base].as_string_view(), v.as_string_view());
                if (!_spend(id.size(), pointer() + "/$id", e)) {
                    return false;
                }
                size_t hash = id.find('#');
                if (hash != std::string::npos) {
                    if (hash + 1 != id.size()) {
                        return _fail(errc::syntax, pointer(), "$id with a fragment", e);
                    }
                    id.erase(hash);
                }
                base = _uri(id);
                resource = base;
                own = true;
                // the node's $id, resolved here once for the validator (the
                // first scan's: a tree shared under another base resolves it)
                if (auto n = _d.node_index.find(s.members().data()); n != _d.node_index.end() && _d.nodes[n->second].uri == NoUri) {
                    _d.nodes[n->second].uri = base;
                    _d.nodes[n->second].uri_from = base_in;
                }
            }
            const bool at_root = own || p_start == p_end;   // its pointer in its resource empty
            if (!_late && at_root) {
                _d.resources.insert_or_assign(resource, SchemaPlace{s, _d.uris[base], _d.uris[resource], string(), base, resource});
            }
            for (const char* kw : {"$anchor", "$dynamicAnchor"}) {
                if (const json* m = member(kw)) {
                    if (!m->is_string()) {
                        return _fail(errc::type_mismatch, pointer(), std::string(kw) + " that is no string", e);
                    }
                    auto v = m->as_string();
                    std::string name(v.as_string_view());
                    bool ok = !name.empty() && (std::isalpha(uint8_t(name[0])) || name[0] == '_');
                    for (char c : name) {
                        ok = ok && (std::isalnum(uint8_t(c)) || c == '-' || c == '_' || c == '.');
                    }
                    if (!ok) {
                        return _fail(errc::syntax, pointer(), std::string(kw) + " that is no plain name: " + name, e);
                    }
                    if (!_late) {
                        // the base's names, by its place: no key of the base's characters an anchor
                        auto& names = _d.anchors[base];
                        auto known = names.find(std::string_view(name));
                        const bool was_dynamic = known != names.end() && known->second.dynamic;
                        const bool dynamic = std::string_view(kw) == "$dynamicAnchor";
                        names.insert_or_assign(string(name), JsonSchemaData::Anchor{SchemaPlace{s, _d.uris[base], _d.uris[resource], own ? string() : string(pointer()), base, resource},
                                                                                    was_dynamic || dynamic});
                        if (dynamic && !was_dynamic) {
                            uint32_t id = uint32_t(_d.dynamic_name_ids.size());
                            if (auto k = _d.dynamic_name_ids.find(std::string_view(name)); k != _d.dynamic_name_ids.end()) {
                                id = k->second;
                            } else {
                                _d.dynamic_name_ids.insert_or_assign(string(name), id);
                            }
                            _d.dynamic_names[base].push_back(id);
                        }
                    }
                }
            }
            for (const char* kw : {"$ref", "$dynamicRef"}) {
                if (const json* m = member(kw)) {
                    if (!m->is_string()) {
                        return _fail(errc::type_mismatch, pointer(), std::string(kw) + " that is no string", e);
                    }
                    auto v = m->as_string();
                    const bool dynamic = std::string_view(kw) == "$dynamicRef";
                    _uri_budget += UriBudgetRatio * v.size();
                    auto n = _d.node_index.find(s.members().data());
                    _refs.push_back({v.as_string_view(), base, pointer() + "/" + kw, dynamic, n == _d.node_index.end() ? 0u : n->second});
                    if (dynamic) {
                        _d.dynamic_refs = true;
                    }
                }
            }
            if (member("unevaluatedProperties") || member("unevaluatedItems")) {
                _d.annotations = true;
            }
            if (const json* m = member("pattern")) {
                if (!m->is_string()) {
                    return _fail(errc::type_mismatch, pointer(), "pattern that is no string", e);
                }
                auto v = m->as_string();
                if (!_regex(v, pointer() + "/pattern", e)) {
                    return false;
                }
            }
            ScanFrame& f = _frames.push();
            f.s = &s;
            f.base = std::move(base);
            f.resource = std::move(resource);
            f.p_start = p_start;
            f.p_end = p_end;
            f.own = own;
            f.member = 0;
            f.sub = 0;
            return true;
        }

        int JsonSchemaCompiler::_next(ScanFrame& f, const json*& child, size_t& start, error& e) {
            const auto ms = f.s->members();
            // the place of a part: the level's pointer in its resource
            // (empty past an $id of its own) and the steps
            auto at = [&](std::string_view step) {
                _sp.resize(f.p_end);
                start = f.own ? f.p_end : f.p_start;
                _sp += '/';
                _sp += step;
            };
            for (; f.member < ms.size(); ++f.member, f.sub = 0) {
                std::string_view k = ms[f.member].key.as_string_view();
                const json& v = ms[f.member].value;
                auto where = [&] { return _sp.substr(f.p_start, f.p_end - f.p_start) + "/" + pointer_token(k); };
                auto fail = [&](errc code, const std::string& why) {
                    _fail(code, where(), why, e);
                    return -1;
                };
                if (k == "additionalProperties" || k == "propertyNames" || k == "items" || k == "contains" || k == "not" || k == "if" || k == "then" ||
                    k == "else" || k == "unevaluatedItems" || k == "unevaluatedProperties") {
                    if (!_is_schema(v)) {
                        return fail(errc::type_mismatch, std::string(k) + " that is no schema");
                    }
                    if (f.sub == 0) {
                        f.sub = 1;
                        child = &v;
                        at(pointer_token(k));
                        return 1;
                    }
                } else if (k == "allOf" || k == "anyOf" || k == "oneOf" || k == "prefixItems") {
                    if (!v.is_array() || (v.empty() && k != "prefixItems")) {
                        return fail(errc::type_mismatch, std::string(k) + " that is no non-empty array of schemas");
                    }
                    if (f.sub < v.size()) {
                        if (!_is_schema(v[f.sub])) {
                            return fail(errc::type_mismatch, std::string(k) + " with an element that is no schema");
                        }
                        child = &v[f.sub];
                        at(pointer_token(k) + "/" + std::to_string(f.sub));
                        ++f.sub;
                        return 1;
                    }
                } else if (k == "properties" || k == "patternProperties" || k == "dependentSchemas" || k == "$defs" || k == "definitions") {
                    if (!v.is_object()) {
                        return fail(errc::type_mismatch, std::string(k) + " that is no object");
                    }
                    const auto ps = v.members();
                    if (f.sub < ps.size()) {
                        const auto& p = ps[f.sub];
                        if (!_is_schema(p.value)) {
                            return fail(errc::type_mismatch, std::string(k) + " with a member that is no schema");
                        }
                        if (k == "patternProperties" && !_regex(p.key, where(), e)) {
                            return -1;
                        }
                        child = &p.value;
                        at(pointer_token(k) + "/" + pointer_token(p.key.as_string_view()));
                        ++f.sub;
                        return 1;
                    }
                } else if (k == "type") {
                    auto ok_type = [](const json& t) {
                        if (!t.is_string()) {
                            return false;
                        }
                        auto n = t.as_string();
                        std::string_view x = n.as_string_view();
                        return x == "null" || x == "boolean" || x == "object" || x == "array" || x == "number" || x == "string" || x == "integer";
                    };
                    bool ok = v.is_array() ? !v.empty() : ok_type(v);
                    if (v.is_array()) {
                        for (const auto& t : v.elements()) {
                            ok = ok && ok_type(t);
                        }
                    }
                    if (!ok) {
                        return fail(errc::type_mismatch, "type that is none of the seven, or no array of them");
                    }
                } else if (k == "enum") {
                    if (!v.is_array()) {
                        return fail(errc::type_mismatch, "enum that is no array");
                    }
                } else if (k == "multipleOf") {
                    if (!v.is_number() || v.as_double(0.0) <= 0) {
                        return fail(errc::type_mismatch, "multipleOf that is no positive number");
                    }
                } else if (k == "maximum" || k == "minimum" || k == "exclusiveMaximum" || k == "exclusiveMinimum") {
                    if (!v.is_number()) {
                        return fail(errc::type_mismatch, std::string(k) + " that is no number");
                    }
                } else if (k == "maxLength" || k == "minLength" || k == "maxItems" || k == "minItems" || k == "maxContains" || k == "minContains" ||
                           k == "maxProperties" || k == "minProperties") {
                    if (!schema_integer(v) || v.as_double(-1.0) < 0) {
                        return fail(errc::type_mismatch, std::string(k) + " that is no non-negative integer");
                    }
                } else if (k == "uniqueItems") {
                    if (v.type() != json::kind::boolean) {
                        return fail(errc::type_mismatch, "uniqueItems that is no boolean");
                    }
                } else if (k == "required") {
                    bool ok = v.is_array();
                    if (ok) {
                        for (const auto& r : v.elements()) {
                            ok = ok && r.is_string();
                        }
                    }
                    if (!ok) {
                        return fail(errc::type_mismatch, "required that is no array of strings");
                    }
                } else if (k == "dependentRequired") {
                    bool ok = v.is_object();
                    if (ok) {
                        for (const auto& p : v.members()) {
                            ok = ok && p.value.is_array();
                            if (ok) {
                                for (const auto& r : p.value.elements()) {
                                    ok = ok && r.is_string();
                                }
                            }
                        }
                    }
                    if (!ok) {
                        return fail(errc::type_mismatch, "dependentRequired that is no object of arrays of strings");
                    }
                } else if (k == "format") {
                    if (!v.is_string()) {
                        return fail(errc::type_mismatch, "format that is no string");
                    }
                }
            }
            return 0;
        }

        void JsonSchemaCompiler::_index_node(const json& s) {
            if (_d.nodes.empty()) {
                _d.nodes.push_back(SchemaNode{});
                _d.values.push_back(json());   // values[0]: what an absent keyword reads, null
            }
            auto ms = s.members();
            if (ms.empty() || _d.node_index.count(ms.data())) {
                return;
            }
            // the keywords it has, each member's value where it is in the
            // object (a later member of a name is the one json's [] reads)
            SchemaNode n;
            const json* at[K_count];
            for (const auto& m : ms) {
                for (uint8_t k = 0; k < K_count; ++k) {
                    if (m.key.as_string_view() == SchemaKwNames[k]) {
                        n.has |= uint64_t(1) << k;
                        at[k] = &m.value;
                        break;
                    }
                }
            }
            if (n.has == 0) {
                // no keyword: the shared node of none (still indexed: check_refs
                // asks whether the scan reached an object)
                _d.node_index[ms.data()] = 0;
                return;
            }
            n.first = uint32_t(_d.values.size());
            for (uint64_t rest = n.has; rest != 0; rest &= rest - 1) {
                _d.values.push_back(*at[std::countr_zero(rest)]);
            }
            if (n.contains(K_enum) && at[K_enum]->is_array() && at[K_enum]->size() > JsonSchemaData::EnumInline) {
                // an enum past 16 values indexed by its values' hashes
                // (RULES §5: duplicates above 16 through an index)
                const json& ev = *at[K_enum];
                vector<JsonSchemaData::EnumKey> keys;
                keys.reserve(ev.size());
                for (size_t i = 0; i < ev.size(); ++i) {
                    keys.push_back(JsonSchemaData::EnumKey{ev[i].hash(), i});
                }
                std::sort(keys.begin(), keys.end(), [](const JsonSchemaData::EnumKey& a, const JsonSchemaData::EnumKey& b) noexcept {
                    return a.hash < b.hash || (a.hash == b.hash && a.at < b.at);
                });
                _d.enum_index.insert_or_assign(n.slot(K_enum), std::move(keys));
            }
            if (n.contains(K_pattern) && at[K_pattern]->is_string()) {
                // compiled once a pattern, the node's and _regex's the same
                // (_regex, which reports a pattern refused, finds it here)
                const string p = at[K_pattern]->as_string();
                if (auto known = _d.regexes.find(p); known != _d.regexes.end()) {
                    n.pattern = known->second;
                } else if (auto r = txt::regex::compile(p)) {
                    _d.regexes.insert_or_assign(p, *r);
                    n.pattern = *r;
                }
            }
            if (n.contains(K_patternProperties) && at[K_patternProperties]->is_object()) {
                // each key's regex resolved once here, in the members' order
                // (the scan's _regex reports a key refused)
                const auto pps = at[K_patternProperties]->members();
                vector<optional<txt::regex>> res;
                res.reserve(pps.size());
                for (const json::member& pp : pps) {
                    if (auto known = _d.regexes.find(pp.key); known != _d.regexes.end()) {
                        res.push_back(known->second);
                    } else if (auto r = txt::regex::compile(pp.key)) {
                        _d.regexes.insert_or_assign(pp.key, *r);
                        res.push_back(*r);
                    } else {
                        res.push_back(nullopt);
                    }
                }
                _d.pattern_props.insert_or_assign(n.slot(K_patternProperties), std::move(res));
            }
            _d.nodes.push_back(n);
            _d.node_index[ms.data()] = uint32_t(_d.nodes.size() - 1);
        }

        bool JsonSchemaCompiler::_regex(const string& pattern, const std::string& where, error& e) {
            if (_d.regexes.contains(pattern)) {
                return true;
            }
            auto r = txt::regex::compile(pattern);
            if (!r) {
                return _fail(errc::unsupported_value, where, "a pattern txt::regex does not take: " + std::string(r.error().message().as_string_view()), e);
            }
            _d.regexes.insert_or_assign(pattern, *r);
            return true;
        }

        bool schema_lookup(const JsonSchemaData& d, const std::string& uri, SchemaPlace& place) noexcept {
            const size_t hash = uri.find('#');
            // the resource by its place in the list: one lookup by a view of
            // the text, then none of the URI's characters
            auto id = d.uri_ids.find(std::string_view(uri).substr(0, hash));
            if (id == d.uri_ids.end()) {
                return false;
            }
            return schema_lookup_at(d, id->second, hash == std::string::npos ? std::string_view() : std::string_view(uri).substr(hash + 1), place);
        }

        bool schema_lookup_at(const JsonSchemaData& d, uint32_t resource, std::string_view fragment, SchemaPlace& place, size_t* resolved) noexcept {
            const std::string frag = uri_unpercent(fragment);
            if (!frag.empty() && frag[0] != '/') {
                auto names = d.anchors.find(resource);
                if (names == d.anchors.end()) {
                    return false;
                }
                auto a = names->second.find(std::string_view(frag));
                if (a == names->second.end()) {
                    return false;
                }
                place = a->second.place;
                return true;
            }
            auto r = d.resources.find(resource);
            if (r == d.resources.end()) {
                return false;
            }
            place = r->second;
            if (frag.empty()) {
                return true;
            }
            auto node = place.node.at_path(frag);
            if (!node) {
                return false;
            }
            // the base at the node: the $ids on the way (the resource's base,
            // read where it lies until one changes it)
            std::string changed;
            bool moved = false;   // an $id on the way (not a comparison of the bases: L bytes each)
            std::string_view base = place.base.as_string_view();
            json at = place.node;
            size_t i = 1;
            while (i <= frag.size()) {
                size_t end = frag.find('/', i);
                if (end == std::string::npos) {
                    end = frag.size();
                }
                std::string token = frag.substr(i, end - i);
                std::string key;
                for (size_t k = 0; k < token.size(); ++k) {
                    if (token[k] == '~' && k + 1 < token.size()) {
                        key += token[k + 1] == '1' ? '/' : '~';
                        ++k;
                    } else {
                        key += token[k];
                    }
                }
                if (at.is_object()) {
                    const json* m = JsonAccess::find(at, key);   // by a view: no managed key a step
                    at = m ? *m : json();
                } else if (at.is_array()) {
                    size_t idx = 0;
                    std::from_chars(key.data(), key.data() + key.size(), idx);
                    at = at[idx];
                }
                if (const json* m = at.is_object() ? JsonAccess::find(at, "$id") : nullptr) {
                    if (auto id = encoding::detail::string_of(*m)) {
                        changed = uri_without_fragment(uri_resolve(base, id->as_string_view()));
                        base = changed;
                        moved = true;
                        if (resolved) {
                            *resolved += changed.size();
                        }
                    }
                }
                i = end + 1;
            }
            place.node = *node;
            if (moved) {
                // an $id on the way: a URI of its own, its place unknown
                // here (the list's, if it has one, read by the caller); else
                // the resource's string, shared
                place.base = string(base);
                place.base_id = NoUri;
                if (auto known = d.uri_ids.find(base); known != d.uri_ids.end()) {
                    place.base_id = known->second;
                    place.base = d.uris[known->second];
                }
            }
            place.pointer = string(frag);
            return true;
        }

        bool JsonSchemaCompiler::check_refs(error& e) {
            // by index: a target scanned here may add references of its own
            // (and move _refs: its entry read before that, not copied); each
            // reference's target kept for the $refs' table below, not
            // looked up again
            // a reference's part before '#' resolved against a base once:
            // its resource by (the base's place, the part), so that a
            // reference repeated resolves nothing (a fragment's resource
            // is its base's own, and so is the empty reference's: RFC 3986
            // 5.2.2, and the reference's fragment is its target's)
            std::unordered_map<std::string, uint32_t, sgcl::detail::KeyedHash, std::equal_to<>> resolved;
            std::string key;
            for (size_t i = 0; i < _refs.size(); ++i) {
                const std::string_view text = _refs[i].text;
                const uint32_t b = _refs[i].base;
                SchemaPlace p;
                size_t walked = 0;
                const size_t hash = text.find('#');
                const std::string_view head = text.substr(0, hash);
                const std::string_view frag = hash == std::string_view::npos ? std::string_view() : text.substr(hash + 1);
                uint32_t res = b;   // the target's resource, by its place
                if (!head.empty()) {
                    key.assign(reinterpret_cast<const char*>(&b), sizeof b);
                    key.append(head);
                    if (auto known = resolved.find(key); known != resolved.end()) {
                        res = known->second;
                    } else {
                        const std::string uri = uri_resolve(_d.uris[b].as_string_view(), head);
                        if (!_spend(uri.size(), _refs[i].where, e)) {
                            return false;
                        }
                        auto id = _d.uri_ids.find(std::string_view(uri));
                        res = id == _d.uri_ids.end() ? NoUri : id->second;
                        resolved.emplace(key, res);
                    }
                }
                const bool ok = res != NoUri && schema_lookup_at(_d, res, frag, p, &walked);
                auto whole = [&] { return uri_resolve(_d.uris[b].as_string_view(), text); };   // for a message alone
                if (!ok) {
                    return _fail(errc::missing_field, _refs[i].where, "a reference no resource has: " + whole(), e);
                }
                if (!_spend(walked, _refs[i].where, e)) {
                    return false;
                }
                // the target is a schema (2020-12): an object or a boolean
                if (!_is_schema(p.node)) {
                    return _fail(errc::type_mismatch, _refs[i].where, "a reference to a value that is no schema: " + whole(), e);
                }
                if (p.base_id == NoUri) {
                    p.base_id = _uri(p.base.as_string_view(), &p.base);   // an $id on the pointer's way: in the list, so the validator reads it there
                    p.base = _d.uris[p.base_id];
                }
                // a $dynamicRef naming a $dynamicAnchor of its static
                // target's resource: the dynamic scope decides its target
                std::string name;
                if (_refs[i].dynamic && !frag.empty() && frag[0] != '/') {
                    if (auto a = _d.anchors.find(res); a != _d.anchors.end()) {
                        if (auto n = a->second.find(frag); n != a->second.end() && n->second.dynamic) {
                            name.assign(frag);
                        }
                    }
                }
                // kept for the reference's node: a level of its base
                // follows it with no lookup (the first base its node was
                // met under: a tree shared under another looks it up)
                const uint32_t at = uint32_t(_d.ref_places.size());
                _d.ref_places.push_back(p);
                if (const uint32_t k = _refs[i].node; k != 0 && (_d.nodes[k].ref_base == NoUri || _d.nodes[k].ref_base == b)) {
                    SchemaNode& n = _d.nodes[k];
                    n.ref_base = b;
                    if (!_refs[i].dynamic && n.ref == NoUri) {
                        n.ref = at;
                    } else if (_refs[i].dynamic && n.dynamic_ref == NoUri) {
                        n.dynamic_ref = uint32_t(_d.dynamic_targets.size());
                        _d.dynamic_targets.push_back(JsonSchemaData::DynamicTarget{at, string(name)});
                    }
                }
                // an object the scan did not reach (under default, examples,
                // a keyword it does not know): scanned now, so that its
                // keywords are read and not taken for an empty schema,
                // which every instance would pass
                auto ms = p.node.members();
                if (!ms.empty() && !_d.node_index.count(ms.data())) {
                    // its $id and anchors are no resource's (2020-12: only a
                    // schema's are), so that a reference to one resolves, or
                    // not, whatever the order of the references
                    _late = true;
                    const uint32_t pr = p.resource_id != NoUri ? p.resource_id : _uri(p.resource.as_string_view(), &p.resource);
                    const bool scanned = _scan(p.node, p.base_id, pr, std::string(p.pointer.as_string_view()), e);
                    _late = false;
                    if (!scanned) {
                        return false;
                    }
                }
            }
            return true;
        }

        void JsonSchemaValidator::_paths_of(const Pending& e, std::string& ip, std::string& kp, std::string& ap) const {
            std::vector<uint32_t> chain;
            for (uint32_t x = e.place; x != NoPlace; x = _places[x].parent) {
                chain.push_back(x);
            }
            const std::string_view kw = _text(e.kw_b, e.kw_e);
            ip.clear();
            kp.clear();
            ap.clear();
            // the pointer from the nearest level whose pointer is its own
            size_t fresh = chain.size() - 1;
            for (size_t k = 0; k < chain.size(); ++k) {
                if (_places[chain[k]].fresh) {
                    fresh = k;
                    break;
                }
            }
            for (size_t k = chain.size(); k-- > 0;) {
                const Place& pl = _places[chain[k]];
                ip += _text(pl.i_b, pl.i_e);
                kp += _text(pl.k_b, pl.k_e);
                if (k == fresh) {
                    ap += _text(pl.u_b, pl.u_e);
                    ap += '#';
                }
                if (k <= fresh) {
                    ap += _text(pl.p_b, pl.p_e);
                }
            }
            if (!kw.empty()) {
                kp += '/';
                kp += kw;
                ap += '/';
                ap += kw;
            }
        }

        auto JsonSchemaValidator::violations() const -> vector<json_schema::violation> {
            vector<json_schema::violation> out;
            out.reserve(errors.size() + (_stopped ? 1 : 0));
            std::string ip, kp, ap;
            for (const Pending& e : errors) {
                _paths_of(e, ip, kp, ap);
                out.push_back(json_schema::violation{string(ip), string(kp), string(ap), string(_text(e.msg_b, e.msg_e)), e.code});
            }
            if (_stopped && !_stop_message.empty()) {
                out.push_back(json_schema::violation{string(_stop_ip), string(_stop_kp), string(_stop_ap), string(_stop_message), errc::limit_exceeded});
            } else if (_held > 0) {
                // held past the cap and never dropped (each applicator that
                // keeps what failed below it reports, and that report stops
                // the run: not reached, kept so the cut is never silent)
                out.push_back(json_schema::violation{string(), string(), string(std::string(_d.base.as_string_view()) + "#"),
                                                     string("the validation stopped: " + std::to_string(errors.size() + _held) + " violations against max_violations " +
                                                            std::to_string(_max_violations)),
                                                     errc::limit_exceeded});
            }
            return out;
        }

        int JsonSchemaValidator::_pattern(Frame& c, const txt::regex& re, std::string_view text, std::string_view kw) {
            if (!_charge(c, scan_cost(text.size(), txt::detail::RegexAccess::required_size(re)), kw)) {
                return -1;
            }
            if (!_instance_counted && !_unlimited && _d.o.work_budget == 0) {
                // a run that could pass what is left of the schema's share and
                // the floor counts the instance's share first, as _settle
                // would on the way past them (a walk of the instance, once a
                // validation), so the run is capped at the whole budget and
                // never taken again: its steps are at most three times
                // work() a position (Matcher::steps)
                uint64_t worst;
                if (__builtin_mul_overflow(uint64_t(text.size()) + 1, 3 * uint64_t(txt::detail::RegexAccess::work(re)), &worst)) {
                    worst = UINT64_MAX;
                }
                if (worst / RegexStepsAStep >= (_check_at > _steps ? _check_at - _steps : 0)) {
                    _budget.spend(_steps - _charged);
                    _charged = _steps;
                    _instance_counted = true;
                    const uint64_t share = default_budget(_d.units, value_units(*_instance)) - default_budget(_d.units, 0);
                    const uint64_t left = _budget.left();
                    _budget = sgcl::detail::WorkBudget(UINT64_MAX - left < share ? UINT64_MAX : left + share);
                    _check_at = UINT64_MAX - _steps < _budget.left() ? UINT64_MAX : _steps + _budget.left();
                }
            }
            for (;;) {
                // the run capped at the steps the budget has left: past them
                // it stops, unanswered, and its steps charged pass the budget,
                // which stops the validation here. (A run cut short of a
                // budget that settling then raised, which the count above
                // leaves no room for, is taken again under the new one.)
                const uint64_t left = _check_at > _steps ? _check_at - _steps : 0;
                const uint64_t cap = left > (UINT64_MAX - RegexStepsAStep) / RegexStepsAStep ? UINT64_MAX
                                                                                              : left * RegexStepsAStep + (RegexStepsAStep - 1);
                const txt::detail::RegexRun run = txt::detail::RegexAccess::contains(re, text, cap);
                if (!_charge(c, run.steps / RegexStepsAStep, kw)) {
                    return -1;
                }
                if (!run.cut) {
                    return run.matched ? 1 : 0;
                }
            }
        }

        SGCL_NOINLINE bool JsonSchemaValidator::_settle(const Frame& c, std::string_view kw) {
            if (_stopped) {
                return false;
            }
            bool ok = _budget.spend(_steps - _charged);
            _charged = _steps;
            if (!ok && !_instance_counted && _d.o.work_budget == 0) {
                // the schema's share and the floor spent: the instance's
                // share, counted now and once
                _instance_counted = true;
                const uint64_t all = default_budget(_d.units, value_units(*_instance));
                const uint64_t first = default_budget(_d.units, 0);
                _budget = sgcl::detail::WorkBudget(all - first);
                ok = _budget.spend(_steps - first);
            }
            if (ok) {
                const uint64_t left = _budget.left();
                _check_at = UINT64_MAX - _steps < left ? UINT64_MAX : _steps + left;
                return true;
            }
            const uint64_t bound = _d.o.work_budget ? _d.o.work_budget : default_budget(_d.units, _instance_counted ? value_units(*_instance) : 0);
            _stop(c, kw,
                  "the validation stopped: " + std::to_string(_steps) + " steps against a work budget of " + std::to_string(bound) +
                      (_d.o.work_budget ? " (options::work_budget)" : " (16 a unit of the schema and the instance, and 65536)"));
            return false;
        }

        SGCL_NOINLINE void JsonSchemaValidator::_stop(const Frame& c, std::string_view kw, const std::string& message) {
            // the run stops: its violation made now, where it stopped (an
            // applicator dropping the violations below it would drop it
            // with them), nothing collected past it
            _stopped = true;
            _check_at = 0;   // every schema object entered after it fails at once
            if (_collect) {
                _record(c, kw, message, errc::limit_exceeded);
                _paths_of(errors.back(), _stop_ip, _stop_kp, _stop_ap);
                _stop_message = message;
                _drop(errors.size() - 1);
                _serial--;
                _collect = false;
            }
        }

        uint64_t JsonSchemaValidator::steps_of(const json_schema& s, const json& instance, bool collect) {
            JsonSchemaValidator v(*s._data, collect);
            v._unlimited = true;
            (void)v.run(instance);
            return v._steps;
        }

        void JsonSchemaValidator::Result::merge(const Result& r) {
            props.insert(r.props.begin(), r.props.end());
            items = std::max(items, r.items);
            all_items = all_items || r.all_items;
            if (r.item_set && !r.item_set->empty()) {
                if (!item_set) {
                    item_set = std::make_unique<std::unordered_set<size_t>>();
                }
                item_set->insert(r.item_set->begin(), r.item_set->end());
            }
        }

        auto JsonSchemaValidator::run(const json& instance) -> Result {
            _instance = &instance;
            _max_violations = _unlimited ? SIZE_MAX : std::max<size_t>(_d.o.max_violations, 1);
            const uint64_t limit = _unlimited ? UINT64_MAX : _d.o.work_budget ? _d.o.work_budget : default_budget(_d.units, 0);
            _budget = sgcl::detail::WorkBudget(limit);
            _check_at = limit;
            SchemaPlace root;
            schema_lookup(_d, std::string(_d.base.as_string_view()), root);
            Frame& f = _frames.push();
            f.inst = &instance;
            _uris_of(f, root);
            _ip.clear();
            _kp.clear();
            _pp.clear();
            f.i_end = 0;
            f.k_end = 0;
            f.p_start = 0;
            f.p_end = 0;
            f.depth = 0;
            _start(f, root.node, true);
            return _walk();
        }

        auto JsonSchemaValidator::_own(Frame& f) -> Uris& {
            if (!f.own) {
                f.own = std::make_unique<Uris>();
            }
            return *f.own;
        }

        auto JsonSchemaValidator::_text(size_t b, size_t e) const noexcept -> std::string_view {
            return std::string_view(_texts).substr(b, e - b);
        }

        uint32_t JsonSchemaValidator::_place() {
            size_t l = _frames.size() - 1;
            while (l > 0 && _frames.at(l).place == NoPlace) {
                --l;
            }
            if (_frames.at(l).place != NoPlace) {
                ++l;   // the first level without one
            }
            for (; l < _frames.size(); ++l) {
                Frame& c = _frames.at(l);
                Place pl;
                const Frame* parent = l ? &_frames.at(l - 1) : nullptr;
                const size_t i0 = parent ? parent->i_end : 0;
                const size_t k0 = parent ? parent->k_end : 0;
                pl.parent = parent ? parent->place : NoPlace;
                pl.fresh = !parent || c.p_start != parent->p_start || !_same_uri(c.res_uri, c.res_id, parent->res_uri, parent->res_id);
                std::tie(pl.i_b, pl.i_e) = _keep(std::string_view(_ip).substr(i0, c.i_end - i0));
                std::tie(pl.k_b, pl.k_e) = _keep(std::string_view(_kp).substr(k0, c.k_end - k0));
                const size_t p0 = pl.fresh ? c.p_start : parent->p_end;
                std::tie(pl.p_b, pl.p_e) = _keep(std::string_view(_pp).substr(p0, c.p_end - p0));
                if (pl.fresh) {
                    std::tie(pl.u_b, pl.u_e) = _keep(c.res_uri);
                }
                c.place = uint32_t(_places.size());
                _places.push_back(pl);
            }
            return _frames.top().place;
        }

        void JsonSchemaValidator::_drop(size_t mark) {
            if (mark >= errors.size()) {
                return;
            }
            size_t places = errors[mark].places;
            size_t texts = errors[mark].texts;
            const uint32_t top = _frames.top().place;
            if (top != NoPlace && top >= places) {
                const Place& pl = _places[top];
                places = size_t(top) + 1;
                texts = pl.fresh ? pl.u_e : pl.p_e;   // its last text
            }
            _texts.resize(texts);
            _places.resize(places);
            errors.resize(mark);
        }

        size_t JsonSchemaValidator::_enter_scope(std::string_view resource, uint32_t id) {
            _scope.push_back(resource);
            _scope_ids.push_back(id);
            if (!_d.dynamic_refs) {
                return 0;
            }
            _outer_marks.push_back(_outer_names.size());
            if (id == NoUri) {
                // a level's own URI: its place in the list, if it has one
                auto known = _d.uri_ids.find(resource);
                id = known == _d.uri_ids.end() ? NoUri : known->second;
            }
            if (auto it = id == NoUri ? _d.dynamic_names.end() : _d.dynamic_names.find(id); it != _d.dynamic_names.end()) {
                if (_outer.size() < _d.dynamic_name_ids.size()) {
                    _outer.resize(_d.dynamic_name_ids.size(), 0);   // once a validation: the schema's names
                }
                const uint32_t at = uint32_t(_scope.size());   // 1 + this entry's place
                for (const uint32_t name : it->second) {
                    if (_outer[name] == 0) {
                        _outer[name] = at;
                        _outer_names.push_back(name);
                    }
                }
                return it->second.size();
            }
            return 0;
        }

        void JsonSchemaValidator::_leave_scope() {
            _scope.pop_back();
            _scope_ids.pop_back();
            if (!_d.dynamic_refs) {
                return;
            }
            for (size_t k = _outer_marks.back(); k < _outer_names.size(); ++k) {
                _outer[_outer_names[k]] = 0;
            }
            _outer_names.resize(_outer_marks.back());
            _outer_marks.pop_back();
        }

        auto JsonSchemaValidator::_walk() -> Result {
            const size_t bottom = _frames.size() - 1;
            const Result* below = nullptr;
            for (;;) {
                Frame& f = _frames.top();
                if (f.stage != S_done && _step(f, below)) {
                    below = nullptr;
                    continue;
                }
                _leave(f);
                _frames.pop();
                if (_frames.size() == bottom) {
                    return std::move(f.res);
                }
                below = &f.res;   // the frame is not reused before its parent's step reads it
            }
        }

        bool JsonSchemaValidator::_step(Frame& f, const Result* below) {
            for (;;) {
                Act a;
                switch (f.stage) {
                    case S_ref:
                        a = _ref(f, below);
                        break;
                    case S_dynamic_ref:
                        a = _dynamic_ref(f, below);
                        break;
                    case S_assertions:
                        a = _any_type(f) || _numbers(f) || _strings(f) ? Act::end : _to(f, S_all_of);
                        break;
                    case S_all_of:
                        a = _all_of(f, below);
                        break;
                    case S_any_of:
                        a = _any_of(f, below);
                        break;
                    case S_one_of:
                        a = _one_of(f, below);
                        break;
                    case S_not:
                        a = _not(f, below);
                        break;
                    case S_if:
                        a = _if(f, below);
                        break;
                    case S_arrays:
                        a = _arrays(f);
                        break;
                    case S_prefix_items:
                        a = _prefix_items(f, below);
                        break;
                    case S_items:
                        a = _items(f, below);
                        break;
                    case S_contains:
                        a = _contains(f, below);
                        break;
                    case S_arrays_end:
                        a = _done(f) ? Act::end : _to(f, S_objects);
                        break;
                    case S_objects:
                        a = _objects(f);
                        break;
                    case S_properties:
                        a = _properties(f, below);
                        break;
                    case S_pattern_properties:
                        a = _pattern_properties(f, below);
                        break;
                    case S_additional_properties:
                        a = _additional_properties(f, below);
                        break;
                    case S_property_names:
                        a = _property_names(f, below);
                        break;
                    case S_dependent_schemas:
                        a = _dependent_schemas(f, below);
                        break;
                    case S_unevaluated:
                        a = _unevaluated(f);
                        break;
                    case S_unevaluated_items:
                        a = _unevaluated_items(f, below);
                        break;
                    case S_unevaluated_properties:
                        a = _unevaluated_properties(f, below);
                        break;
                    default:
                        a = Act::end;
                }
                if (a == Act::push) {
                    return true;
                }
                if (a == Act::end) {
                    f.stage = S_done;
                    return false;
                }
                below = nullptr;
            }
        }

        void JsonSchemaValidator::_report([[maybe_unused]] const Frame& f, std::string_view kw, std::string_view message, errc code) {
            if (_collect) {
                assert(&f == &_frames.top());
                // options::max_violations: the violation past it stops the
                // run in its place (DESIGN 955)
                if (errors.size() >= _max_violations) [[unlikely]] {
                    if (_held_at.size()) {
                        ++_held;   // an open applicator may still drop it
                        return;
                    }
                    _stop(f, kw,
                          "the validation stopped: " + std::to_string(errors.size() + _held + 1) + " violations against max_violations " +
                              std::to_string(_max_violations));
                    return;
                }
                _record(f, kw, message, code);
            }
        }

        void JsonSchemaValidator::_close_drop(Frame& f, bool drop) {
            assert(_held_at.size());
            const size_t held = _held_at.top();
            _held_at.pop();
            if (drop) {
                _drop(f.mark);
                _held = held;
            }
        }

        void JsonSchemaValidator::_record([[maybe_unused]] const Frame& f, std::string_view kw, std::string_view message, errc code) {
            assert(&f == &_frames.top());
            Pending e;
            e.serial = ++_serial;
            e.code = code;
            e.places = uint32_t(_places.size());
            e.texts = _texts.size();
            e.place = _place();
            std::tie(e.kw_b, e.kw_e) = _keep(kw);
            std::tie(e.msg_b, e.msg_e) = _keep(message);
            errors.push_back(e);
        }

        auto JsonSchemaValidator::_text(const json& j) noexcept -> std::string {
            constexpr size_t Limit = 81;
            std::string t;
            struct Frame {
                const json* v;
                size_t next;
            };
            std::vector<Frame> stack;
            auto cut = [&](std::string_view s) { return s.substr(0, Limit); };
            auto one = [&](const json& v) {
                if (v.is_array() || v.is_object()) {
                    t += v.is_array() ? '[' : '{';
                    stack.push_back(Frame{&v, 0});
                } else if (v.is_string()) {
                    t.append(json(string(cut(v.as_string().as_string_view()))).to_string().as_string_view());
                } else if (auto lit = v.number_text()) {
                    t.append(cut(lit->as_string_view()));
                } else {
                    t.append(v.to_string().as_string_view());
                }
            };
            one(j);
            while (!stack.empty() && t.size() <= Limit) {
                const json& v = *stack.back().v;
                const size_t i = stack.back().next++;
                if (i == v.size()) {
                    t += v.is_array() ? ']' : '}';
                    stack.pop_back();
                    continue;
                }
                if (i) {
                    t += ',';
                }
                if (v.is_array()) {
                    one(v.elements()[i]);
                } else {
                    const json::member& m = v.members()[i];
                    t.append(json(string(cut(m.key.as_string_view()))).to_string().as_string_view());
                    t += ':';
                    one(m.value);
                }
            }
            return t.size() > 80 ? t.substr(0, 77) + "..." : t;
        }

        auto JsonSchemaValidator::_type_of(const json& j) -> std::string {
            switch (j.type()) {
                case json::kind::null: return "null";
                case json::kind::boolean: return "boolean";
                case json::kind::number: return schema_integer(j) ? "integer" : "number";
                case json::kind::string: return "string";
                case json::kind::array: return "array";
                default: return "object";
            }
        }

        bool JsonSchemaValidator::_type_ok(const json& j, std::string_view t) {
            if (t == "integer") {
                return schema_integer(j);
            }
            if (t == "number") {
                return j.is_number();
            }
            return _type_of(j) == t || (t == "number" && j.is_number());
        }

        bool JsonSchemaValidator::_merge(Frame& f, const Result& r) {
            if (r.ok) {
                if (_d.annotations && !_charge(f, merge_cost(r), {})) {
                    return true;
                }
                f.res.merge(r);
                return false;
            }
            f.res.ok = false;
            return !_collect;
        }

        void JsonSchemaValidator::_uris_of(Frame& c, const SchemaPlace& p) {
            if (p.base_id != NoUri) {
                c.base = _d.uris[p.base_id].as_string_view();
            } else {
                Uris& own = _own(c);
                own.base.assign(p.base.as_string_view());
                c.base = own.base;
            }
            if (p.resource_id != NoUri) {
                c.res_uri = _d.uris[p.resource_id].as_string_view();
            } else {
                Uris& own = _own(c);
                own.res.assign(p.resource.as_string_view());
                c.res_uri = own.res;
            }
            c.base_id = p.base_id;
            c.res_id = p.resource_id;
        }

        void JsonSchemaValidator::_sub_ref(Frame& f, const SchemaPlace& p, const char* kw) {
            Frame& c = _frames.push();
            c.inst = f.inst;
            c.i_end = f.i_end;
            _uris_of(c, p);
            if (_collect) {
                _kp.resize(f.k_end);
                _kp += kw;
                c.k_end = _kp.size();
                _pp.resize(f.p_end);   // the target's pointer after the level's: a fresh one, every live level's kept
                c.p_start = _pp.size();
                _pp.append(p.pointer.as_string_view());
                c.p_end = _pp.size();
            } else {
                c.k_end = c.p_start = c.p_end = 0;
            }
            c.depth = f.depth + 1;
            _start(c, p.node, true);
        }

        void JsonSchemaValidator::_start(Frame& c, const json& s, bool own_base) {
            c.res.reset();
            c.place = NoPlace;
            c.pushed = false;
            c.ref_open = false;
            // the work: a schema object entered a step, the budget charged
            // only at _check_at (DESIGN 955)
            if (++_steps > _check_at && !_settle(c)) [[unlikely]] {
                c.res.ok = false;
                c.stage = S_done;
                return;
            }
            if (s.type() == json::kind::boolean) {
                if (!*encoding::detail::boolean_of(s)) {
                    c.res.ok = false;
                    _report(c, {}, "the schema false accepts nothing");
                }
                c.stage = S_done;
                return;
            }
            if (c.depth > _d.o.max_depth) {
                c.res.ok = false;
                _report(c, {}, "schemas nested deeper than max_depth (a $ref cycle that reads nothing?)", errc::depth_limit);
                c.stage = S_done;
                return;
            }
            c.nd = &_node(s);
            if (c.nd->contains(K_d_id)) {
                if (!own_base) {
                    if (c.nd->uri != NoUri && c.base_id != NoUri && c.base_id == c.nd->uri_from) {
                        // resolved at compile against this base: read where it lies
                        c.base = _d.uris[c.nd->uri].as_string_view();
                        c.base_id = c.nd->uri;
                    } else {
                        Uris& own = _own(c);
                        own.base = uri_without_fragment(uri_resolve(c.base, detail::string_or(_kw(*c.nd, K_d_id)).as_string_view()));
                        c.base = own.base;
                        c.base_id = NoUri;
                    }
                }
                c.res_uri = c.base;
                c.res_id = c.base_id;
                c.p_start = c.p_end;   // the pointer in its own resource: empty
            }
            if (_scope.empty() || !_same_uri(_scope.back(), _scope_ids.back(), c.res_uri, c.res_id)) {
                const size_t names = _enter_scope(c.res_uri, c.res_id);
                c.pushed = true;
                // the resource's $dynamicAnchor names, each one looked up in
                // the dynamic scope's index and, if set, cleared at the leave
                // (an index a name, no allocation): a step every 16, charged
                // on the frame that enters them, as its own step is (DESIGN 955)
                if (names >= 16 && (_steps += names / 16) > _check_at && !_settle(c)) [[unlikely]] {
                    c.res.ok = false;
                    c.stage = S_done;
                    return;
                }
            }
            c.fast = !_collect && !_d.annotations;
            c.stage = S_ref;
        }

        void JsonSchemaValidator::_leave(Frame& f) {
            if (f.pushed) {
                _leave_scope();
                f.pushed = false;
            }
            if (f.place != NoPlace && size_t(f.place) + 1 == _places.size() && (errors.empty() || errors.back().place < f.place)) {
                _texts.resize(_places[f.place].i_b);
                _places.pop_back();
                f.place = NoPlace;
            }
            if (!f.res.ok) {
                f.res.props.clear();
                f.res.items = 0;
                f.res.all_items = false;
                if (f.res.item_set) {
                    f.res.item_set->clear();
                }
            }
        }

        auto JsonSchemaValidator::_node(const json& s) const noexcept -> const SchemaNode& {
            auto ms = s.members();
            auto it = ms.empty() ? _d.node_index.end() : _d.node_index.find(ms.data());
            return it == _d.node_index.end() ? _d.nodes[0] : _d.nodes[it->second];
        }

        size_t JsonSchemaValidator::_cycle(const void* target, const json* inst) const {
            if (!target || _refs_open.empty() || _refs_open.back().inst != inst) {
                return NoOpen;
            }
            const size_t run = _refs_open.back().run;
            const size_t start = _refs_open.size() - run;
            for (size_t k = start; k < start + std::min(run, RunScan); ++k) {
                if (_refs_open[k].target == target) {
                    return k;
                }
            }
            if (run > RunScan) {
                if (auto it = _refs_long.find({target, inst}); it != _refs_long.end()) {
                    return it->second;
                }
            }
            return NoOpen;
        }

        void JsonSchemaValidator::_open_ref(const void* target, const json* inst) {
            const size_t run = !_refs_open.empty() && _refs_open.back().inst == inst ? size_t(_refs_open.back().run) + 1 : 1;
            _refs_open.push_back(OpenRef{target, inst, uint32_t(run), 0});
            if (run > RunScan) {
                _refs_long.emplace(pair<const void*, const json*>{target, inst}, _refs_open.size() - 1);
            }
        }

        void JsonSchemaValidator::_close_ref() {
            const OpenRef& top = _refs_open.back();
            if (top.run > RunScan) {
                _refs_long.erase({top.target, top.inst});
            }
            _refs_open.pop_back();
        }

        auto JsonSchemaValidator::_follow(Frame& f, const SchemaPlace& p, const char* kw, Stage next) -> Act {
            const void* target = _target(p);
            if (const size_t open = _cycle(target, f.inst); open != NoOpen) {
                f.res.ok = false;
                // reported once while its target is open on this instance:
                // again only when that violation was dropped (the
                // violations are in the order of their serials)
                OpenRef& o = _refs_open[open];
                auto at = std::lower_bound(errors.begin(), errors.end(), o.reported, [](const Pending& a, uint32_t serial) { return a.serial < serial; });
                const bool stands = o.reported != 0 && at != errors.end() && at->serial == o.reported;
                if (!stands) {
                    const size_t before = errors.size();
                    _report(f, kw, "schemas nested deeper than max_depth (a $ref cycle that reads nothing?)", errc::depth_limit);
                    if (_collect && errors.size() > before) {   // kept, not held past the cap
                        o.reported = errors.back().serial;
                    }
                }
                return _done(f) ? Act::end : _to(f, next);
            }
            f.ref_open = target != nullptr;
            if (target) {
                _open_ref(target, f.inst);
            }
            _sub_ref(f, p, kw[1] == 'r' ? "/$ref" : "/$dynamicRef");
            return Act::push;
        }

        auto JsonSchemaValidator::_followed(Frame& f, const Result& r, Stage next) -> Act {
            if (f.ref_open) {
                _close_ref();
                f.ref_open = false;
            }
            if (r.ok) {
                if (_d.annotations && !_charge(f, merge_cost(r), {})) {
                    return Act::end;
                }
                f.res.merge(r);
            } else {
                f.res.ok = false;
            }
            return _done(f) ? Act::end : _to(f, next);
        }

        auto JsonSchemaValidator::_ref(Frame& f, const Result* below) -> Act {
            if (below) {
                return _followed(f, *below, S_dynamic_ref);
            }
            if (!f.nd->contains(K_d_ref)) {
                return _to(f, S_dynamic_ref);
            }
            // the compile's target when the level's base is the one it
            // resolved against: compared by place, not by characters
            if (f.nd->ref != NoUri && f.base_id != NoUri && f.nd->ref_base == f.base_id) {
                return _follow(f, _d.ref_places[f.nd->ref], "$ref", S_dynamic_ref);
            }
            const string ref = detail::string_or(_kw(*f.nd, K_d_ref));
            const std::string uri = uri_resolve(f.base, ref.as_string_view());
            SchemaPlace p;
            if (schema_lookup(_d, uri, p)) {
                return _follow(f, p, "$ref", S_dynamic_ref);
            }
            // no target: a cycle check of none, then the failure
            _fail(f, "$ref", [&] { return "a reference no resource has: " + uri; });
            return _done(f) ? Act::end : _to(f, S_dynamic_ref);
        }

        auto JsonSchemaValidator::_dynamic_ref(Frame& f, const Result* below) -> Act {
            if (below) {
                return _followed(f, *below, S_assertions);
            }
            if (!f.nd->contains(K_d_dynamicRef)) {
                return _to(f, S_assertions);
            }
            SchemaPlace p;
            std::string_view name;   // the $dynamicAnchor it names, if it names one
            std::string uri, own_name;
            if (f.nd->dynamic_ref != NoUri && f.base_id != NoUri && f.nd->ref_base == f.base_id) {
                // the compile's static target and name under this base
                const JsonSchemaData::DynamicTarget& t = _d.dynamic_targets[f.nd->dynamic_ref];
                p = _d.ref_places[t.place];
                name = t.name.as_string_view();
            } else {
                const string text = detail::string_or(_kw(*f.nd, K_d_dynamicRef));
                uri = uri_resolve(f.base, text.as_string_view());
                if (!schema_lookup(_d, uri, p)) {
                    _fail(f, "$dynamicRef", [&] { return "a reference no resource has: " + uri; });
                    return _done(f) ? Act::end : _to(f, S_assertions);
                }
                const size_t hash = uri.find('#');
                own_name = hash == std::string::npos ? std::string() : uri.substr(hash + 1);
                if (!own_name.empty() && own_name[0] != '/') {
                    if (auto res = _d.uri_ids.find(std::string_view(uri).substr(0, hash)); res != _d.uri_ids.end()) {
                        if (auto a = _d.anchors.find(res->second); a != _d.anchors.end()) {
                            if (auto n = a->second.find(std::string_view(own_name)); n != a->second.end() && n->second.dynamic) {
                                name = own_name;
                            }
                        }
                    }
                }
            }
            // the target names a $dynamicAnchor of the fragment: the
            // outermost resource of the scope with one of the name wins,
            // found by its place in the list
            if (!name.empty()) {
                if (auto nid = _d.dynamic_name_ids.find(name); nid != _d.dynamic_name_ids.end() && nid->second < _outer.size() && _outer[nid->second] != 0) {
                    const size_t outer = _outer[nid->second] - 1;
                    uint32_t id = _scope_ids[outer];
                    if (id == NoUri) {
                        auto known = _d.uri_ids.find(_scope[outer]);
                        id = known == _d.uri_ids.end() ? NoUri : known->second;
                    }
                    if (id != NoUri) {
                        schema_lookup_at(_d, id, name, p);
                    }
                }
            }
            return _follow(f, p, "$dynamicRef", S_assertions);
        }

        SGCL_NOINLINE bool JsonSchemaValidator::_any_type(Frame& e) {
            const json& inst = *e.inst;
            const SchemaNode& nd = *e.nd;
            if (nd.contains(K_type)) {
                const json& t = _kw(nd, K_type);
                bool ok = false;
                if (t.is_array() && !_charge(e, t.size(), "type")) {
                    return true;
                }
                if (t.is_array()) {
                    for (const auto& x : t.elements()) {
                        ok = ok || _type_ok(inst, detail::string_or(x).as_string_view());
                    }
                } else {
                    ok = _type_ok(inst, detail::string_or(t).as_string_view());
                }
                if (!ok) {
                    std::string what = _type_of(inst);
                    _fail(e, "type", [&] { return (std::string("aeiou").find(what[0]) == std::string::npos ? "a " : "an ") + what + " where the type is " + _text(t); });
                    if (_done(e)) {
                        return true;
                    }
                }
            }
            if (nd.contains(K_enum)) {
                const int in = _in_enum(e, nd);
                if (in < 0) {
                    return true;
                }
                if (in == 0) {
                    _fail(e, "enum", [&] { return "a value none of the enum's: " + _text(inst); });
                }
            }
            if (nd.contains(K_const)) {
                size_t left = SIZE_MAX;
                const bool same = JsonAccess::equal_within(_kw(nd, K_const), inst, left).value_or(false);
                if (!_charge(e, SIZE_MAX - left, "const")) {
                    return true;
                }
                if (!same) {
                    _fail(e, "const", [&] { return "a value other than the const " + _text(_kw(nd, K_const)); });
                }
            }
            return _done(e);
        }

        int JsonSchemaValidator::_in_enum(Frame& e, const SchemaNode& nd) {
            // the comparisons' work charged as json counts it
            // (equal_within: a step a pair of values, one more for every 64
            // bytes of strings); an enum past 16 values looked up by the
            // compile's index, its value's hash first (DESIGN 955)
            const json& values = _kw(nd, K_enum);
            const json& inst = *e.inst;
            size_t left = SIZE_MAX;
            bool in = false;
            if (values.size() > JsonSchemaData::EnumInline) {
                auto index = _d.enum_index.find(nd.slot(K_enum));
                if (index != _d.enum_index.end()) {
                    if (!_charge(e, hash_cost(inst), "enum")) {
                        return -1;
                    }
                    const vector<JsonSchemaData::EnumKey>& keys = index->second;
                    const size_t h = inst.hash();
                    auto at = std::lower_bound(keys.begin(), keys.end(), h, [](const JsonSchemaData::EnumKey& k, size_t v) noexcept { return k.hash < v; });
                    for (; !in && at != keys.end() && at->hash == h; ++at) {
                        in = JsonAccess::equal_within(values[at->at], inst, left).value_or(false);
                    }
                    return _charge(e, SIZE_MAX - left, "enum") ? int(in) : -1;
                }
            }
            for (const auto& x : values.elements()) {
                if (JsonAccess::equal_within(x, inst, left).value_or(false)) {
                    in = true;
                    break;
                }
            }
            return _charge(e, SIZE_MAX - left, "enum") ? int(in) : -1;
        }

        SGCL_NOINLINE bool JsonSchemaValidator::_numbers(Frame& e) {
            const json& inst = *e.inst;
            const SchemaNode& nd = *e.nd;
            if (!inst.is_number()) {
                return false;
            }
            if (nd.contains(K_multipleOf) && !schema_multiple(inst, _kw(nd, K_multipleOf))) {
                _fail(e, "multipleOf", [&] { return _text(inst) + " is no multiple of " + _text(_kw(nd, K_multipleOf)); });
            }
            if (nd.contains(K_maximum) && schema_compare(inst, _kw(nd, K_maximum)) > 0) {
                _fail(e, "maximum", [&] { return _text(inst) + " is greater than the maximum " + _text(_kw(nd, K_maximum)); });
            }
            if (nd.contains(K_exclusiveMaximum) && schema_compare(inst, _kw(nd, K_exclusiveMaximum)) >= 0) {
                _fail(e, "exclusiveMaximum", [&] { return _text(inst) + " is not less than " + _text(_kw(nd, K_exclusiveMaximum)); });
            }
            if (nd.contains(K_minimum) && schema_compare(inst, _kw(nd, K_minimum)) < 0) {
                _fail(e, "minimum", [&] { return _text(inst) + " is less than the minimum " + _text(_kw(nd, K_minimum)); });
            }
            if (nd.contains(K_exclusiveMinimum) && schema_compare(inst, _kw(nd, K_exclusiveMinimum)) <= 0) {
                _fail(e, "exclusiveMinimum", [&] { return _text(inst) + " is not greater than " + _text(_kw(nd, K_exclusiveMinimum)); });
            }
            return _done(e);
        }

        SGCL_NOINLINE bool JsonSchemaValidator::_strings(Frame& e) {
            const json& inst = *e.inst;
            const SchemaNode& nd = *e.nd;
            if (!inst.is_string()) {
                return false;
            }
            string str = inst.as_string();
            const size_t bytes = str.size();
            size_t cps = 0;
            if (nd.contains(K_maxLength) || nd.contains(K_minLength)) {
                if (!_charge(e, 1 + bytes / 64, nd.contains(K_maxLength) ? "maxLength" : "minLength")) {
                    return true;
                }
                for (unsigned char c : str.as_string_view()) {
                    cps += (c & 0xC0) != 0x80;
                }
            }
            if (nd.contains(K_maxLength) && double(cps) > _kw(nd, K_maxLength).as_double(0.0)) {
                _fail(e, "maxLength", [&] { return "a string of " + std::to_string(cps) + " characters, more than " + _text(_kw(nd, K_maxLength)); });
            }
            if (nd.contains(K_minLength) && double(cps) < _kw(nd, K_minLength).as_double(0.0)) {
                _fail(e, "minLength", [&] { return "a string of " + std::to_string(cps) + " characters, fewer than " + _text(_kw(nd, K_minLength)); });
            }
            if (nd.contains(K_pattern) && nd.pattern) {
                const int found = _pattern(e, *nd.pattern, str.as_string_view(), "pattern");
                if (found < 0) {
                    return true;
                }
                if (!found) {
                    _fail(e, "pattern", [&] { return "a string the pattern " + _text(_kw(nd, K_pattern)) + " does not match"; });
                }
            }
            if (_d.o.format_assertion && nd.contains(K_format)) {
                // a step and one for every 8 bytes; "regex" compiles the value
                // as a pattern, once a string of the instance and once a
                // property name propertyNames checks (its verdict kept by the
                // node's address, a name's by its member's: a fan-out checks
                // the same text again and again, and each compile leaves its
                // regex to the collector, 0.8 KB for a short pattern and the
                // instructions' block for a long one, up to 32 bytes an
                // instruction at a size class's edge), and charges the program's
                // units too (DESIGN 955, fix round 3; DESIGN 1378)
                const string kind = detail::string_or(_kw(nd, K_format));
                if (!_charge(e, 1 + bytes / 8, "format")) {
                    return true;
                }
                if (kind.as_string_view() == "regex") {
                    // propertyNames' one value, a name at a time: the member's
                    // address, which the instance keeps for the whole run
                    const void* key = &inst == &_name ? _name_member : static_cast<const void*>(&inst);
                    auto known = _regex_verdicts.find(key);
                    bool ok;
                    if (known != _regex_verdicts.end()) {
                        ok = known->second;
                    } else {
                        auto re = txt::regex::compile(str);
                        ok = bool(re);
                        if (re && !_charge(e, txt::detail::RegexAccess::units(*re), "format")) {
                            return true;
                        }
                        _regex_verdicts.emplace(key, ok);
                    }
                    if (!ok) {
                        _fail(e, "format", [&] { return std::string("a string that is no regex"); });
                    }
                    return _done(e);
                }
                std::string f(kind.as_string_view());
                if (!fmt_check(f, str.as_string_view())) {
                    _fail(e, "format", [&] { return "a string that is no " + f; });
                }
            }
            return _done(e);
        }

        auto JsonSchemaValidator::_all_of(Frame& f, const Result* below) -> Act {
            if (!below) {
                if (!f.nd->contains(K_allOf)) {
                    return _to(f, S_any_of);
                }
                f.i = 0;
            } else {
                if (_merge(f, *below)) {
                    return Act::end;
                }
                ++f.i;
            }
            const json& v = _kw(*f.nd, K_allOf);
            if (f.i < v.size()) {
                _sub(f, v[f.i], [&] { return "allOf/" + std::to_string(f.i); });
                return Act::push;
            }
            return _to(f, S_any_of);
        }

        auto JsonSchemaValidator::_any_of(Frame& f, const Result* below) -> Act {
            const json& v = _kw(*f.nd, K_anyOf);
            if (!below) {
                if (!f.nd->contains(K_anyOf)) {
                    return _to(f, S_one_of);
                }
                _open_drop(f);
                f.any = false;
                f.i = 0;
            } else {
                ++f.i;
                if (below->ok) {
                    f.any = true;
                    if (_d.annotations && !_charge(f, merge_cost(*below), "anyOf")) {
                        f.i = v.size();   // the applicator closed below, the run stopped
                    }
                    f.res.merge(*below);
                    if (f.fast) {
                        f.i = v.size();
                    }
                }
            }
            if (f.i < v.size()) {
                _sub(f, v[f.i], [&] { return "anyOf/" + std::to_string(f.i); });
                return Act::push;
            }
            _close_drop(f, f.any);
            if (f.any) {
                return _to(f, S_one_of);
            }
            _fail(f, "anyOf", [&] { return "no subschema of anyOf matches"; });
            return _done(f) ? Act::end : _to(f, S_one_of);
        }

        auto JsonSchemaValidator::_one_of(Frame& f, const Result* below) -> Act {
            const json& v = _kw(*f.nd, K_oneOf);
            if (!below) {
                if (!f.nd->contains(K_oneOf)) {
                    return _to(f, S_not);
                }
                _open_drop(f);
                f.count = 0;
                if (f.kept) {
                    f.kept->reset();
                } else {
                    f.kept = std::make_unique<Result>();
                }
                f.i = 0;
            } else {
                if (below->ok) {
                    if (f.count == 0) {
                        f.k.one_of.first = f.i;
                    } else if (f.count == 1) {
                        f.k.one_of.second = f.i;
                    }
                    ++f.count;
                    if (_d.annotations && !_charge(f, merge_cost(*below), "oneOf")) {
                        f.i = v.size() - 1;   // the applicator closes below, the run stopped
                    }
                    f.kept->merge(*below);
                }
                ++f.i;
            }
            if (f.i < v.size()) {
                _sub(f, v[f.i], [&] { return "oneOf/" + std::to_string(f.i); });
                return Act::push;
            }
            _close_drop(f, f.count != 0);
            if (f.count == 1) {
                if (_d.annotations && !_charge(f, merge_cost(*f.kept), "oneOf")) {
                    return Act::end;
                }
                f.res.merge(*f.kept);
            } else if (f.count == 0) {
                _fail(f, "oneOf", [&] { return "no subschema of oneOf matches"; });
            } else {
                _fail(f, "oneOf", [&] { return "subschemas " + std::to_string(f.k.one_of.first) + " and " + std::to_string(f.k.one_of.second) + " of oneOf both match"; });
            }
            return _done(f) ? Act::end : _to(f, S_not);
        }

        auto JsonSchemaValidator::_not(Frame& f, const Result* below) -> Act {
            if (!below) {
                if (!f.nd->contains(K_not)) {
                    return _to(f, S_if);
                }
                _open_drop(f);
                _sub(f, _kw(*f.nd, K_not), [] { return std::string("not"); });
                return Act::push;
            }
            _close_drop(f, true);
            if (below->ok) {
                _fail(f, "not", [&] { return "the subschema of not matches"; });
                if (_done(f)) {
                    return Act::end;
                }
            }
            return _to(f, S_if);
        }

        auto JsonSchemaValidator::_if(Frame& f, const Result* below) -> Act {
            const SchemaNode& nd = *f.nd;
            if (!below) {
                if (!nd.contains(K_if)) {
                    return _to(f, S_arrays);
                }
                _open_drop(f);
                f.any = false;
                _sub(f, _kw(nd, K_if), [] { return std::string("if"); });
                return Act::push;
            }
            if (!f.any) {
                // the result of if: then or else after it
                _close_drop(f, true);
                if (below->ok) {
                    if (_d.annotations && !_charge(f, merge_cost(*below), "if")) {
                        return Act::end;
                    }
                    f.res.merge(*below);
                    if (nd.contains(K_then)) {
                        f.any = true;
                        _sub(f, _kw(nd, K_then), [] { return std::string("then"); });
                        return Act::push;
                    }
                } else if (nd.contains(K_else)) {
                    f.any = true;
                    _sub(f, _kw(nd, K_else), [] { return std::string("else"); });
                    return Act::push;
                }
            } else {
                _merge(f, *below);
            }
            return _done(f) ? Act::end : _to(f, S_arrays);
        }

        auto JsonSchemaValidator::_arrays(Frame& f) -> Act {
            if (!f.inst->is_array()) {
                return _to(f, S_objects);
            }
            _array_counts(f);   // the subschemas of the items are evaluated all the same, as before
            if (_stopped) {
                return Act::end;
            }
            f.k.prefix = 0;
            f.i = 0;
            if (f.nd->contains(K_prefixItems)) {
                f.k.prefix = std::min(f.inst->size(), _kw(*f.nd, K_prefixItems).size());
                return _to(f, S_prefix_items);
            }
            return _to(f, S_items);
        }

        SGCL_NOINLINE void JsonSchemaValidator::_array_counts(Frame& e) {
            const json& inst = *e.inst;
            const SchemaNode& nd = *e.nd;
            size_t n = inst.size();
            if (nd.contains(K_maxItems) && double(n) > _kw(nd, K_maxItems).as_double(0.0)) {
                _fail(e, "maxItems", [&] { return "an array of " + std::to_string(n) + " items, more than " + _text(_kw(nd, K_maxItems)); });
            }
            if (nd.contains(K_minItems) && double(n) < _kw(nd, K_minItems).as_double(0.0)) {
                _fail(e, "minItems", [&] { return "an array of " + std::to_string(n) + " items, fewer than " + _text(_kw(nd, K_minItems)); });
            }
            if (nd.contains(K_uniqueItems) && _kw(nd, K_uniqueItems).as_bool(false)) {
                // every item hashed (and walked) and kept in a table: twice
                // the array's units (about 120 ns an integer item)
                if (!_charge(e, 2 * value_units(inst), "uniqueItems")) {
                    return;
                }
                if (auto same = schema_equal_items(inst)) {
                    _fail(e, "uniqueItems", [&] { return "items " + std::to_string(same->first) + " and " + std::to_string(same->second) + " are equal"; });
                }
            }
        }

        auto JsonSchemaValidator::_prefix_items(Frame& f, const Result* below) -> Act {
            if (below) {
                if (_item_failed(f, *below)) {
                    return Act::end;
                }
                ++f.i;
            }
            if (f.i < f.k.prefix) {
                _sub(f, _kw(*f.nd, K_prefixItems)[f.i], (*f.inst)[f.i], [&] { return "prefixItems/" + std::to_string(f.i); }, [&] { return std::to_string(f.i); });
                return Act::push;
            }
            f.res.items = std::max(f.res.items, f.k.prefix);
            return _to(f, S_items);
        }

        auto JsonSchemaValidator::_items(Frame& f, const Result* below) -> Act {
            if (!below) {
                if (!f.nd->contains(K_items)) {
                    return _to(f, S_contains);
                }
                f.i = f.k.prefix;
            } else {
                if (_item_failed(f, *below)) {
                    return Act::end;
                }
                ++f.i;
            }
            if (f.i < f.inst->size()) {
                _sub(f, _kw(*f.nd, K_items), (*f.inst)[f.i], [] { return std::string("items"); }, [&] { return std::to_string(f.i); });
                return Act::push;
            }
            f.res.all_items = true;
            return _to(f, S_contains);
        }

        auto JsonSchemaValidator::_contains(Frame& f, const Result* below) -> Act {
            const SchemaNode& nd = *f.nd;
            if (!below) {
                if (!nd.contains(K_contains)) {
                    return _to(f, S_arrays_end);
                }
                _open_drop(f);
                f.count = 0;
                f.i = 0;
            } else {
                if (below->ok) {
                    ++f.count;
                    if (_d.annotations) {   // read by unevaluatedItems alone
                        if (!f.res.item_set) {
                            f.res.item_set = std::make_unique<std::unordered_set<size_t>>();
                        }
                        f.res.item_set->insert(f.i);
                    }
                }
                ++f.i;
            }
            if (f.i < f.inst->size()) {
                _sub(f, _kw(nd, K_contains), (*f.inst)[f.i], [] { return std::string("contains"); }, [&] { return std::to_string(f.i); });
                return Act::push;
            }
            _close_drop(f, true);
            const size_t count = f.count;
            double lo = nd.contains(K_minContains) ? _kw(nd, K_minContains).as_double(1.0) : 1.0;
            if (double(count) < lo) {
                _fail(f, "contains", [&] {
                    return "an array with " + std::to_string(count) + " items the contains subschema matches, fewer than " +
                           (nd.contains(K_minContains) ? _text(_kw(nd, K_minContains)) : std::string("1"));
                });
            }
            if (nd.contains(K_maxContains) && double(count) > _kw(nd, K_maxContains).as_double(0.0)) {
                _fail(f, "maxContains", [&] {
                    return "an array with " + std::to_string(count) + " items the contains subschema matches, more than " + _text(_kw(nd, K_maxContains));
                });
            }
            return _to(f, S_arrays_end);
        }

        auto JsonSchemaValidator::_objects(Frame& f) -> Act {
            if (!f.inst->is_object()) {
                return _to(f, S_unevaluated);
            }
            if (_object_counts(f)) {
                return Act::end;
            }
            const SchemaNode& nd = *f.nd;
            if (nd.contains(K_properties) || nd.contains(K_patternProperties) || nd.contains(K_additionalProperties)) {
                // the names matched are read by additionalProperties and
                // the annotations alone: kept only for them
                if (_d.annotations || nd.contains(K_additionalProperties)) {
                    if (!f.local) {
                        f.local = std::make_unique<SchemaNames>();
                    } else if (!f.local->empty()) {
                        f.local->clear();
                    }
                } else if (f.local && !f.local->empty()) {
                    f.local->clear();
                }
                return _to(f, S_properties);
            }
            return _to(f, S_property_names);
        }

        SGCL_NOINLINE bool JsonSchemaValidator::_object_counts(Frame& e) {
            const json& inst = *e.inst;
            const SchemaNode& nd = *e.nd;
            size_t n = inst.size();
            if (nd.contains(K_maxProperties) && double(n) > _kw(nd, K_maxProperties).as_double(0.0)) {
                _fail(e, "maxProperties", [&] { return "an object of " + std::to_string(n) + " properties, more than " + _text(_kw(nd, K_maxProperties)); });
            }
            if (nd.contains(K_minProperties) && double(n) < _kw(nd, K_minProperties).as_double(0.0)) {
                _fail(e, "minProperties", [&] { return "an object of " + std::to_string(n) + " properties, fewer than " + _text(_kw(nd, K_minProperties)); });
            }
            if (nd.contains(K_required)) {
                if (!_charge(e, _kw(nd, K_required).size(), "required")) {
                    return true;
                }
                for (const auto& r : _kw(nd, K_required).elements()) {
                    if (!inst.contains(detail::string_or(r))) {
                        _fail(e, "required", [&] { return "a required property is missing: " + std::string(detail::string_or(r).as_string_view()); });
                    }
                }
            }
            if (nd.contains(K_dependentRequired)) {
                if (!_charge(e, _kw(nd, K_dependentRequired).size(), "dependentRequired")) {
                    return true;
                }
                for (const auto& d : _kw(nd, K_dependentRequired).members()) {
                    if (inst.contains(d.key)) {
                        if (!_charge(e, d.value.size(), "dependentRequired")) {
                            return true;
                        }
                        for (const auto& r : d.value.elements()) {
                            if (!inst.contains(detail::string_or(r))) {
                                _fail(e, "dependentRequired", [&] {
                                    return "the property " + std::string(detail::string_or(r).as_string_view()) + " is required with " + std::string(d.key.as_string_view());
                                });
                            }
                        }
                    }
                }
            }
            return _done(e);
        }

        auto JsonSchemaValidator::_properties(Frame& f, const Result* below) -> Act {
            if (!below) {
                if (!f.nd->contains(K_properties)) {
                    f.k.patterns.j = 0;
                    f.i = 0;
                    f.k.patterns.re = nullptr;
                    return _to(f, S_pattern_properties);
                }
                f.i = 0;
            } else {
                if (_item_failed(f, *below)) {
                    return Act::end;
                }
                ++f.i;
            }
            const json& props = _kw(*f.nd, K_properties);
            const auto ms = f.inst->members();
            if (!below && !_charge(f, 1 + ms.size() / 16, "properties")) {   // a lookup a member, about 3 ns
                return Act::end;
            }
            for (; f.i < ms.size(); ++f.i) {
                const json::member& m = ms[f.i];
                if (props.contains(m.key)) {
                    _matched(f, m.key);
                    _sub(f, props[m.key], m.value, [&] { return "properties/" + pointer_token(m.key.as_string_view()); }, [&] { return pointer_token(m.key.as_string_view()); });
                    return Act::push;
                }
            }
            f.k.patterns.j = 0;
            f.i = 0;
            f.k.patterns.re = nullptr;
            return _to(f, S_pattern_properties);
        }

        auto JsonSchemaValidator::_pattern_properties(Frame& f, const Result* below) -> Act {
            if (!below) {
                if (!f.nd->contains(K_patternProperties)) {
                    f.i = 0;
                    return _to(f, S_additional_properties);
                }
            } else {
                if (_item_failed(f, *below)) {
                    return Act::end;
                }
                ++f.i;
            }
            const auto pps = _kw(*f.nd, K_patternProperties).members();
            const auto ms = f.inst->members();
            // the patterns charged where the keyword is entered, as properties'
            // names are, so an object of no members (whose loop runs no
            // pattern) still pays for the keyword it meets
            if (!below && !_charge(f, 1 + pps.size() / 16, "patternProperties")) {
                return Act::end;
            }
            const auto regs = ms.empty() ? _d.pattern_props.end() : _d.pattern_props.find(f.nd->slot(K_patternProperties));
            if (regs == _d.pattern_props.end()) {
                f.i = 0;
                return _to(f, S_additional_properties);
            }
            const vector<optional<txt::regex>>& res = regs->second;
            for (; f.k.patterns.j < pps.size(); ++f.k.patterns.j, f.i = 0, f.k.patterns.re = nullptr) {
                const json::member& pp = pps[f.k.patterns.j];
                if (!f.k.patterns.re) {
                    if (!res[f.k.patterns.j]) {
                        continue;
                    }
                    f.k.patterns.re = &*res[f.k.patterns.j];
                }
                for (; f.i < ms.size(); ++f.i) {
                    const json::member& m = ms[f.i];
                    const int found = _pattern(f, *f.k.patterns.re, m.key.as_string_view(), "patternProperties");
                    if (found < 0) {
                        return Act::end;
                    }
                    if (found) {
                        _matched(f, m.key);
                        _sub(f, pp.value, m.value, [&] { return "patternProperties/" + pointer_token(pp.key.as_string_view()); }, [&] { return pointer_token(m.key.as_string_view()); });
                        return Act::push;
                    }
                }
            }
            f.i = 0;
            return _to(f, S_additional_properties);
        }

        auto JsonSchemaValidator::_additional_properties(Frame& f, const Result* below) -> Act {
            if (!below) {
                if (!f.nd->contains(K_additionalProperties)) {
                    _evaluated(f);
                    return _to(f, S_property_names);
                }
            } else {
                if (_item_failed(f, *below)) {
                    return Act::end;
                }
                ++f.i;
            }
            const auto ms = f.inst->members();
            for (; f.i < ms.size(); ++f.i) {
                const json::member& m = ms[f.i];
                if (!_charge(f, 1 + m.key.size() / 64, "additionalProperties")) {
                    return Act::end;
                }
                std::string k(m.key.as_string_view());
                if (f.local->count(k)) {
                    continue;
                }
                if (_d.annotations) {
                    f.res.props.insert(std::move(k));
                }
                _sub(f, _kw(*f.nd, K_additionalProperties), m.value, [] { return std::string("additionalProperties"); }, [&] { return pointer_token(m.key.as_string_view()); });
                return Act::push;
            }
            _evaluated(f);
            return _to(f, S_property_names);
        }

        void JsonSchemaValidator::_matched(Frame& f, const string& key) {
            if (_d.annotations || f.nd->contains(K_additionalProperties)) {
                f.local->insert(std::string(key.as_string_view()));
            }
        }

        void JsonSchemaValidator::_evaluated(Frame& f) {
            if (_d.annotations && f.local) {
                f.res.props.insert(f.local->begin(), f.local->end());
            }
        }

        auto JsonSchemaValidator::_property_names(Frame& f, const Result* below) -> Act {
            if (!below) {
                if (!f.nd->contains(K_propertyNames)) {
                    return _to(f, S_dependent_schemas);
                }
                f.i = 0;
            } else {
                if (_item_failed(f, *below)) {
                    return Act::end;
                }
                ++f.i;
            }
            const auto ms = f.inst->members();
            if (f.i < ms.size()) {
                const json::member& m = ms[f.i];
                _name = json(m.key);
                _name_member = &m;
                _sub(f, _kw(*f.nd, K_propertyNames), _name, [] { return std::string("propertyNames"); }, [&] { return pointer_token(m.key.as_string_view()); });
                return Act::push;
            }
            return _to(f, S_dependent_schemas);
        }

        auto JsonSchemaValidator::_dependent_schemas(Frame& f, const Result* below) -> Act {
            if (!below) {
                if (!f.nd->contains(K_dependentSchemas)) {
                    return _to(f, S_unevaluated);
                }
                f.i = 0;
            } else {
                if (_merge(f, *below)) {
                    return Act::end;
                }
                ++f.i;
            }
            const auto ds = _kw(*f.nd, K_dependentSchemas).members();
            // the keys charged where the keyword is entered, a lookup each in
            // the value (as properties' names are, about 3 ns); an object of
            // no members holds none of them
            if (!below && !_charge(f, 1 + ds.size() / 16, "dependentSchemas")) {
                return Act::end;
            }
            if (f.inst->members().empty()) {
                return _to(f, S_unevaluated);
            }
            for (; f.i < ds.size(); ++f.i) {
                const json::member& d = ds[f.i];
                if (f.inst->contains(d.key)) {
                    _sub(f, d.value, [&] { return "dependentSchemas/" + pointer_token(d.key.as_string_view()); });
                    return Act::push;
                }
            }
            return _to(f, S_unevaluated);
        }

        auto JsonSchemaValidator::_unevaluated(Frame& f) -> Act {
            if (f.inst->is_array() && f.nd->contains(K_unevaluatedItems) && !f.res.all_items) {
                f.i = f.res.items;
                return _to(f, S_unevaluated_items);
            }
            f.i = 0;
            return _to(f, S_unevaluated_properties);
        }

        auto JsonSchemaValidator::_unevaluated_items(Frame& f, const Result* below) -> Act {
            if (below) {
                if (_item_failed(f, *below)) {
                    return Act::end;
                }
                ++f.i;
            }
            for (; f.i < f.inst->size(); ++f.i) {
                if (!_charge(f, 1, "unevaluatedItems")) {
                    return Act::end;
                }
                if (f.res.item_set && f.res.item_set->count(f.i)) {
                    continue;
                }
                _sub(f, _kw(*f.nd, K_unevaluatedItems), (*f.inst)[f.i], [] { return std::string("unevaluatedItems"); }, [&] { return std::to_string(f.i); });
                return Act::push;
            }
            f.res.all_items = true;
            f.i = 0;
            return _to(f, S_unevaluated_properties);
        }

        auto JsonSchemaValidator::_unevaluated_properties(Frame& f, const Result* below) -> Act {
            if (!(f.inst->is_object() && f.nd->contains(K_unevaluatedProperties))) {
                return Act::end;
            }
            const auto ms = f.inst->members();
            if (below) {
                if (_item_failed(f, *below)) {
                    return Act::end;
                }
                f.res.props.insert(std::string(ms[f.i].key.as_string_view()));
                ++f.i;
            }
            for (; f.i < ms.size(); ++f.i) {
                const json::member& m = ms[f.i];
                if (!_charge(f, 1 + m.key.size() / 64, "unevaluatedProperties")) {
                    return Act::end;
                }
                if (f.res.props.count(std::string(m.key.as_string_view()))) {
                    continue;
                }
                _sub(f, _kw(*f.nd, K_unevaluatedProperties), m.value, [] { return std::string("unevaluatedProperties"); }, [&] { return pointer_token(m.key.as_string_view()); });
                return Act::push;
            }
            return Act::end;
        }
    }

    json_schema::json_schema() noexcept
    : _data([] {
          auto d = make_tracked<detail::JsonSchemaData>();
          d->root = json(true);
          d->base = string("https://schema.invalid/root.json");
          d->uris.push_back(d->base);
          d->uri_ids.insert_or_assign(d->base, 0u);
          d->resources.insert_or_assign(0u, detail::SchemaPlace{d->root, d->base, d->base, string(), 0, 0});
          return d;
      }()) {
    }

    expected<json_schema, json_schema::error> json_schema::compile(const json& schema, const vector<json>& resources, const options& o) noexcept {
        auto d = make_tracked<detail::JsonSchemaData>();
        d->o = o;
        d->root = schema;
        error e;
        detail::JsonSchemaCompiler c(*d);
        const std::string fallback = "https://schema.invalid/root.json";
        if (!schema.is_object() && schema.type() != json::kind::boolean) {
            e = error(errc::type_mismatch, 0, string("a schema that is no object and no boolean"));
            detail::ErrorAccess::without_place(e);
            return unexpected<error>(std::move(e));
        }
        std::string base = fallback;
        if (schema.is_object() && schema.contains("$id")) {
            if (auto id = encoding::detail::string_of(schema["$id"])) {
                base = detail::uri_without_fragment(detail::uri_resolve(fallback, id->as_string_view()));
            }
        }
        d->base = string(base);
        for (size_t i = 0; i < resources.size(); ++i) {
            std::string rb = "https://schema.invalid/resource" + std::to_string(i) + ".json";
            if (!resources[i].is_object() || !resources[i].contains("$id")) {
                e = error(errc::missing_field, 0, string("a resource without $id"));
                detail::ErrorAccess::without_place(e);
                return unexpected<error>(std::move(e));
            }
            if (!c.add_document(resources[i], rb, e)) {
                return unexpected<error>(std::move(e));
            }
        }
        if (!c.add_document(schema, fallback, e)) {
            return unexpected<error>(std::move(e));
        }
        if (!c.check_refs(e)) {
            return unexpected<error>(std::move(e));
        }
        return detail::JsonSchemaValidator::make(std::move(d));
    }

    expected<json_schema, json_schema::error> json_schema::parse(string_view text) noexcept {
        auto j = json::parse(text);
        if (!j) {
            return unexpected<error>(std::move(j.error()));
        }
        return compile(*j);
    }

    expected<json_schema, json_schema::error> json_schema::load(string_view path) {
        auto j = json::load(path);
        if (!j) {
            return unexpected<error>(std::move(j.error()));
        }
        return compile(*j);
    }

    bool json_schema::valid(const json& instance) const noexcept {
        detail::JsonSchemaValidator v(*_data, false);
        // a run the budget stopped is no answer that the value is valid,
        // whatever a branch that matched before it said
        return v.run(instance).ok && !v.stopped();
    }

    vector<json_schema::violation> json_schema::validate(const json& instance) const {
        detail::JsonSchemaValidator v(*_data, true);
        auto r = v.run(instance);
        (void)r;
        return v.violations();
    }

    string json_schema::id() const noexcept {
        return _data->base;
    }

    uint64_t json_schema::work_budget(const json& instance) const noexcept {
        return _data->o.work_budget ? _data->o.work_budget : detail::default_budget(_data->units, detail::value_units(instance));
    }
}

namespace sgcl::inline v1::encoding {
    namespace detail {
        std::string uri_without_fragment(std::string_view u) {
            size_t h = u.find('#');
            return std::string(h == std::string_view::npos ? u : u.substr(0, h));
        }

        bool JsonSchemaCompiler::_fail(errc code, const std::string& where, const std::string& why, error& e) {
            e = error(code, 0, string(why + (where.empty() ? std::string() : " (at " + where + ")")));
            ErrorAccess::without_place(e);
            return false;
        }

        auto JsonSchemaValidator::make(tracked_ptr<JsonSchemaData> d) noexcept -> json_schema {
            json_schema s;
            s._data = std::move(d);
            return s;
        }

        auto JsonSchemaValidator::_keep(std::string_view t) -> pair<size_t, size_t> {
            const size_t b = _texts.size();
            _texts.append(t);
            return {b, _texts.size()};
        }

        size_t JsonSchemaValidator::OpenRefHash::operator()(const pair<const void*, const json*>& k) const noexcept {
            return sgcl::detail::KeyedHash::combine(sgcl::detail::KeyedHash{}(uint64_t(uintptr_t(k.first))),
                                                    sgcl::detail::KeyedHash{}(uint64_t(uintptr_t(k.second))));
        }

        auto JsonSchemaValidator::_empty() noexcept -> const std::string& {
            static const std::string e;
            return e;
        }
    }
}

namespace sgcl::inline v1::encoding {
    expected<json_schema, json_schema::error> json_schema::compile(const json& schema) noexcept {
        return compile(schema, vector<json>(), options());
    }

    expected<json_schema, json_schema::error> json_schema::compile(const json& schema, const options& o) noexcept {
        return compile(schema, vector<json>(), o);
    }

    expected<json_schema, json_schema::error> json_schema::compile(const json& schema, const vector<json>& resources) noexcept {
        return compile(schema, resources, options());
    }
}
