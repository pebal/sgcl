//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/ssh/authorized_keys.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/net/ip.h>
#include <sgcl/net/ssh/keys.h>
#include <src/net/ssh/detail/keys.h>

#include <sgcl/net/ssh/authorized_keys.h>
#include <sgcl/io/file.h>
#include <src/net/ssh/keys_state.h>
#include <sgcl/time/date.h>
#include <sgcl/time/datetime.h>
#include <src/net/ssh/authorized_keys_state.h>
#include <ctime>
#include <stdexcept>
#include <string>

#include <cstdint>
#include <string_view>
#include <system_error>
#include <utility>
#include <algorithm>
#include <vector>

namespace sgcl::inline v1::net::ssh {
    namespace detail {
        namespace {
            // An option's name as sshd reads it: without case (ASCII)
            bool same_option(std::string_view a, std::string_view b) noexcept {
                if (a.size() != b.size()) {
                    return false;
                }
                for (size_t i = 0; i < a.size(); ++i) {
                    if (lower(a[i]) != lower(b[i])) {
                        return false;
                    }
                }
                return true;
            }

            // The options sshd(8) knows ("AUTHORIZED_KEYS FILE FORMAT",
            // OpenSSH 10.2): the flags, which take no value, and the options
            // that need one; a line with any other is one sshd refuses
            constexpr std::string_view SshdFlags[] = {
                "agent-forwarding", "cert-authority", "no-agent-forwarding", "no-port-forwarding", "no-pty", "no-touch-required",
                "no-user-rc", "no-X11-forwarding", "port-forwarding", "pty", "restrict", "user-rc", "verify-required", "X11-forwarding",
            };
            constexpr std::string_view SshdValued[] = {
                "command", "environment", "expiry-time", "from", "permitlisten", "permitopen", "principals", "tunnel",
            };

            bool is_space(char c) noexcept {
                return c == ' ' || uint8_t(c - '\t') <= '\r' - '\t';
            }

            // A number as sshd reads a tunnel's or a port's (run as the
            // oracle: white space in front, a sign, decimal digits and
            // nothing after them) within [lo, hi]
            bool number_in(std::string_view v, int64_t lo, int64_t hi) noexcept {
                size_t i = 0;
                while (i < v.size() && is_space(v[i])) {
                    ++i;
                }
                bool minus = false;
                if (i < v.size() && (v[i] == '+' || v[i] == '-')) {
                    minus = v[i] == '-';
                    ++i;
                }
                if (i == v.size()) {
                    return false;
                }
                int64_t n = 0;
                for (; i < v.size(); ++i) {
                    if (uint8_t(v[i] - '0') > 9) {
                        return false;
                    }
                    n = n > hi ? n : n * 10 + (v[i] - '0');   // once past hi it stays past
                }
                if (minus) {
                    n = -n;
                }
                return n >= lo && n <= hi;
            }

            bool port_reads(std::string_view v) noexcept {
                return v == "*" || number_in(v, 1, 65535);
            }

            // permitopen's "host:port" and permitlisten's "[host:]port": the
            // host in brackets ("[::1]:22") or up to the first colon (empty
            // allowed), the port a number or "*"
            bool forward_reads(std::string_view v, bool port_alone) noexcept {
                if (!v.empty() && v.front() == '[') {
                    const size_t close = v.find(']');
                    if (close == std::string_view::npos || close + 1 >= v.size() || v[close + 1] != ':') {
                        return false;
                    }
                    return port_reads(v.substr(close + 2));
                }
                const size_t colon = v.find(':');
                if (colon == std::string_view::npos) {
                    return port_alone && port_reads(v);
                }
                return port_reads(v.substr(colon + 1));
            }

            // environment="NAME=value": a name of letters, digits and '_'
            bool environment_reads(std::string_view v) noexcept {
                const size_t eq = v.find('=');
                if (eq == 0 || eq == std::string_view::npos) {
                    return false;
                }
                for (size_t i = 0; i < eq; ++i) {
                    const char c = v[i];
                    if (!(uint8_t(c - '0') <= 9 || uint8_t((c | 0x20) - 'a') <= 'z' - 'a' || c == '_')) {
                        return false;
                    }
                }
                return true;
            }

            // The most entries of one forwarding list (permitopen,
            // permitlisten) and of an environment's names that sshd reads in
            // one line: OpenSSH 10.2 run as the oracle, a line one past
            // either refused (tests/net/ssh/authorized_keys_options.cpp,
            // package 1490). They bound what a login keeps of its line
            constexpr uint32_t SshdForwardEntries = 4097;
            constexpr size_t SshdEnvironmentNames = 1025;

            // The options of a line that set the environment, by index, the
            // first of each name (its case kept) in the line's order: what
            // sshd keeps of them (run: the first of a name holds, a later one
            // neither counted nor kept). A sort of positions, O(n log n)
            template<class Options>
            std::vector<size_t> environment_firsts(const Options& options) {
                std::vector<std::pair<std::string_view, size_t>> named;
                for (size_t i = 0; i < options.size(); ++i) {
                    if (same_option(options[i].first.as_string_view(), "environment")) {
                        const std::string_view v = options[i].second.as_string_view();
                        named.emplace_back(v.substr(0, v.find('=')), i);
                    }
                }
                std::sort(named.begin(), named.end());
                std::vector<size_t> firsts;
                for (size_t i = 0; i < named.size(); ++i) {
                    if (i == 0 || named[i].first != named[i - 1].first) {
                        firsts.push_back(named[i].second);
                    }
                }
                std::sort(firsts.begin(), firsts.end());
                return firsts;
            }

            // sshd's parser over a line's options, one at a time (OpenSSH
            // 10.2 run as the oracle, tests/net/ssh/authorized_keys_options.cpp):
            // what it refuses of one option, and what it counts across them
            struct LineCheck {
                bool reads = true;
                bool authority = false;
                bool principals = false;
                uint8_t command = 0;
                uint8_t from = 0;
                uint32_t open = 0;
                uint32_t listen = 0;

                void option(std::string_view name, bool valued, std::string_view value) noexcept {
                    for (std::string_view f : SshdFlags) {
                        if (same_option(name, f)) {
                            reads = reads && !valued;   // no-pty="x", no-pty="": a flag given a value
                            authority = authority || same_option(name, "cert-authority");
                            return;
                        }
                    }
                    size_t k = 0;
                    while (k < std::size(SshdValued) && !same_option(name, SshdValued[k])) {
                        ++k;
                    }
                    if (k == std::size(SshdValued) || !valued) {
                        reads = false;   // a name sshd does not know, or `command` with no value
                        return;
                    }
                    const std::string_view n = SshdValued[k];
                    if (n == "command") {
                        command = uint8_t(command < 2 ? command + 1 : 2);
                        reads = reads && command == 1;   // command="" reads; a second command= does not
                        return;
                    }
                    if (value.empty()) {
                        reads = false;
                        return;
                    }
                    if (n == "from") {
                        from = uint8_t(from < 2 ? from + 1 : 2);
                        reads = reads && from == 1;
                    } else if (n == "principals") {
                        reads = reads && !principals;
                        principals = true;
                    } else if (n == "expiry-time") {
                        reads = reads && expiry_time(value).has_value();   // a second one reads: the earliest holds
                    } else if (n == "tunnel") {
                        reads = reads && (same_option(value, "any") || number_in(value, 0, 2147483645));
                    } else if (n == "permitopen") {
                        open += open < SshdForwardEntries + 1 ? 1 : 0;
                        reads = reads && open <= SshdForwardEntries && forward_reads(value, false);
                    } else if (n == "permitlisten") {
                        listen += listen < SshdForwardEntries + 1 ? 1 : 0;
                        reads = reads && listen <= SshdForwardEntries && forward_reads(value, true);
                    } else {
                        reads = reads && environment_reads(value);
                    }
                }

                // principals="…" belongs to a cert-authority line; the
                // environment's names within sshd's count
                template<class Options>
                bool line_reads(const Options& options) const {
                    return reads && (!principals || authority) && environment_firsts(options).size() <= SshdEnvironmentNames;
                }
            };

            // The options in front of a key, and sshd's parser over them:
            // false for a list that does not end before the key (an open quote)
            bool read_options(std::string_view& line, vector<pair<string, string>>& out, LineCheck& check) {
                size_t i = 0;
                for (;;) {
                    size_t b = i;
                    while (i < line.size() && line[i] != '=' && line[i] != ',' && line[i] != ' ' && line[i] != '\t') {
                        ++i;
                    }
                    std::string_view name = line.substr(b, i - b);
                    std::string value;
                    const bool valued = i < line.size() && line[i] == '=';
                    if (valued) {
                        ++i;
                        if (i >= line.size() || line[i] != '"') {
                            return false;
                        }
                        ++i;
                        bool closed = false;
                        while (i < line.size()) {
                            char c = line[i++];
                            if (c == '\\' && i < line.size() && line[i] == '"') {
                                value += '"';
                                ++i;
                            } else if (c == '"') {
                                closed = true;
                                break;
                            } else {
                                value += c;
                            }
                        }
                        if (!closed) {
                            return false;
                        }
                    }
                    if (name.empty()) {
                        return false;
                    }
                    check.option(name, valued, value);
                    out.push_back(pair<string, string>(string(name), string(value)));
                    if (i < line.size() && line[i] == ',') {
                        ++i;
                        continue;
                    }
                    break;
                }
                line.remove_prefix(i);
                return true;
            }

            // A line read into an entry, and whether sshd's parser reads its
            // options: false for a comment, an empty line or one that cannot be read
            bool read_line(std::string_view line, authorized_keys::entry& out, bool& sshd_reads) {
                while (!line.empty() && (line.front() == ' ' || line.front() == '\t')) {
                    line.remove_prefix(1);
                }
                while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) {
                    line.remove_suffix(1);
                }
                if (line.empty() || line.front() == '#') {
                    return false;
                }
                size_t sp = line.find_first_of(" \t");
                std::string_view first = line.substr(0, sp);
                LineCheck check;
                if (!is_key_type(first)) {
                    if (!read_options(line, out.options, check)) {
                        return false;
                    }
                    while (!line.empty() && (line.front() == ' ' || line.front() == '\t')) {
                        line.remove_prefix(1);
                    }
                }
                auto key = ssh::public_key::parse(line);
                if (!key) {
                    return false;
                }
                out.key = *key;
                sshd_reads = check.line_reads(out.options);
                return true;
            }
        }

        bool read_key_options(std::string_view& line, vector<pair<string, string>>& out) {
            LineCheck check;
            return read_options(line, out, check);
        }

        bool from_allows(std::string_view list, const ip_address& from) noexcept {
            const ip_address a = from.unmap();
            if (!a.is_valid() || list.empty()) {
                return false;
            }
            const string text = a.to_string();
            bool found = false;
            size_t at = 0;
            for (;;) {
                const size_t comma = list.find(',', at);
                std::string_view item = list.substr(at, comma == std::string_view::npos ? std::string_view::npos : comma - at);
                const bool negated = !item.empty() && item.front() == '!';
                if (negated) {
                    item.remove_prefix(1);
                }
                if (item.empty()) {
                    return false;
                }
                bool match;
                if (item.find('/') != std::string_view::npos) {
                    auto n = ip_network::parse(string(item));
                    if (!n) {
                        return false;
                    }
                    match = n->contains(a);
                } else {
                    match = glob(item, text.as_string_view());
                }
                if (match && negated) {
                    return false;
                }
                found |= match;
                if (comma == std::string_view::npos) {
                    return found;
                }
                at = comma + 1;
            }
        }

        optional<int64_t> expiry_time(std::string_view v) {
            // a trailing Z (or z): the time in UTC, as sshd reads it (run as
            // the oracle: "20991231Z" and "20991231z" let in, "20200101Z"
            // past); without it the system's zone
            const bool utc = !v.empty() && (v.back() == 'Z' || v.back() == 'z');
            if (utc) {
                v.remove_suffix(1);
            }
            if (v.size() != 8 && v.size() != 12 && v.size() != 14) {
                return nullopt;
            }
            for (char c : v) {
                if (c < '0' || c > '9') {
                    return nullopt;
                }
            }
            auto num = [&](size_t at, size_t n) {
                int x = 0;
                for (size_t i = 0; i < n; ++i) {
                    x = x * 10 + (v[at + i] - '0');
                }
                return x;
            };
            int year = num(0, 4), month = num(4, 2), day = num(6, 2);
            int hour = v.size() >= 12 ? num(8, 2) : 0, minute = v.size() >= 12 ? num(10, 2) : 0, sec = v.size() == 14 ? num(12, 2) : 0;
            if (month < 1 || month > 12 || day > 31 || hour > 23 || minute > 59 || sec > 60) {   // day 00 and second 60: sshd reads them (run as the oracle)
                return nullopt;
            }
            if (utc) {
                // the days to the month's first, then the day (00 the day
                // before the first, as mktime counts it) and the time
                const int64_t days = time::detail::days_from_civil(year, unsigned(month)) + day - 1;
                return days * 86400 + hour * 3600 + minute * 60 + sec;
            }
            std::tm tm{};
            tm.tm_year = year - 1900;
            tm.tm_mon = month - 1;
            tm.tm_mday = day;
            tm.tm_hour = hour;
            tm.tm_min = minute;
            tm.tm_sec = sec;
            tm.tm_isdst = -1;
            return int64_t(::mktime(&tm));
        }
    }

    auto authorized_keys::entry::option(std::string_view name) const noexcept -> string {
        for (const auto& o : options) {
            if (detail::same_option(o.first.as_string_view(), name)) {
                return o.second;
            }
        }
        return string();
    }

    bool authorized_keys::_allows(string_view user, const ssh::public_key& key, size_t line) const noexcept {
        // a line whose options sshd's parser refuses ("bad key options": a
        // name it does not know, a flag given a value, an option lacking
        // one, a second from=, command= or principals=, principals= without
        // cert-authority, a value it does not read) lets no one in (DESIGN 1485)
        const auto& refused = _s->refused;
        size_t lo = 0;
        size_t hi = refused.size();
        while (lo < hi) {
            const size_t mid = lo + (hi - lo) / 2;
            if (refused[mid] < line) {
                lo = mid + 1;
            } else {
                hi = mid;
            }
        }
        if (lo < refused.size() && refused[lo] == line) {
            return false;
        }
        const entry& e = _s->entries[line];
        const int64_t now = time::now().unix_seconds();
        for (const auto& o : e.options) {
            if (detail::same_option(o.first.as_string_view(), "expiry-time")) {
                auto t = detail::expiry_time(o.second.as_string_view());   // each read at parse; sshd holds the earliest
                if (!t || now >= *t) {
                    return false;
                }
            }
        }
        if (!key.is_certificate()) {
            return true;
        }
        auto c = key.certificate();
        if (!c || c->type != certificate_type::user || uint64_t(now) < c->valid_after || uint64_t(now) >= c->valid_before || !detail::critical_options_known(*c)) {
            return false;
        }
        if (e.has("principals")) {
            std::string_view allowed = e.option("principals").as_string_view();
            for (const auto& p : c->principals) {
                size_t from = 0;
                while (from <= allowed.size()) {
                    size_t comma = allowed.find(',', from);
                    if (allowed.substr(from, comma == std::string_view::npos ? std::string_view::npos : comma - from) == p.as_string_view()) {
                        return true;
                    }
                    if (comma == std::string_view::npos) {
                        break;
                    }
                    from = comma + 1;
                }
            }
            return false;
        }
        for (const auto& p : c->principals) {
            if (p == user) {
                return true;
            }
        }
        return false;
    }

    namespace detail {
        bool line_reads(const authorized_keys::entry& e) noexcept {
            LineCheck check;
            for (const auto& o : e.options) {
                const std::string_view name = o.first.as_string_view();
                bool valued = false;
                for (std::string_view n : SshdValued) {
                    valued = valued || same_option(name, n);
                }
                // a flag's value: given only when not empty (an entry keeps
                // no "=" of its own), so no-pty="x" is refused, no-pty read
                check.option(name, valued || !o.second.empty(), o.second.as_string_view());
            }
            return check.line_reads(e.options);
        }

        namespace {
            // A port as sshd reads permitopen's and permitlisten's: "*" (0,
            // any) or 1 to 65535
            uint32_t port_value(std::string_view v) noexcept {
                if (v == "*") {
                    return 0;
                }
                size_t i = 0;
                while (i < v.size() && (is_space(v[i]) || v[i] == '+')) {
                    ++i;
                }
                uint32_t n = 0;
                for (; i < v.size() && n <= 65535; ++i) {
                    n = n * 10 + uint32_t(v[i] - '0');
                }
                return n;
            }

            // permitopen's "host:port", permitlisten's "[host:]port" (read
            // by forward_reads before, at the parse or by line_reads)
            ForwardPermit forward_of(const string& value) {
                const std::string_view v = value.as_string_view();
                ForwardPermit p;
                if (!v.empty() && v.front() == '[') {
                    const size_t close = v.find(']');
                    p.host = value.as_slice(1, close - 1);
                    p.port = port_value(v.substr(close + 2));
                    return p;
                }
                const size_t colon = v.find(':');
                if (colon == std::string_view::npos) {
                    p.any_host = true;
                    p.port = port_value(v);
                    return p;
                }
                p.host = value.as_slice(0, colon);
                p.port = port_value(v.substr(colon + 1));
                return p;
            }

            // A pattern of * and ? against a text, the pattern with its case,
            // as sshd matches a permitlisten host against the requested host
            // it lowercased first (run as the oracle; listen_permitted
            // lowercases): the greedy walk back to the last *, O(pattern x
            // text) at worst
            bool pattern_matches(std::string_view pattern, std::string_view text) noexcept {
                size_t p = 0;
                size_t t = 0;
                size_t star = std::string_view::npos;
                size_t mark = 0;
                while (t < text.size()) {
                    if (p < pattern.size() && (pattern[p] == '?' || pattern[p] == text[t])) {
                        ++p;
                        ++t;
                    } else if (p < pattern.size() && pattern[p] == '*') {
                        star = p++;
                        mark = t;
                    } else if (star != std::string_view::npos) {
                        p = star + 1;
                        t = ++mark;
                    } else {
                        return false;
                    }
                }
                while (p < pattern.size() && pattern[p] == '*') {
                    ++p;
                }
                return p == pattern.size();
            }
        }

        LineLimits line_limits(const authorized_keys::entry& e) {
            LineLimits l;
            struct Flag {
                const char* name;
                uint8_t bit;
                bool on;
            };
            static constexpr Flag Flags[] = {
                {"no-pty", PermitPty, false},
                {"pty", PermitPty, true},
                {"no-port-forwarding", PermitPortForwarding, false},
                {"port-forwarding", PermitPortForwarding, true},
                {"no-agent-forwarding", PermitAgentForwarding, false},
                {"agent-forwarding", PermitAgentForwarding, true},
                {"no-X11-forwarding", PermitX11Forwarding, false},
                {"X11-forwarding", PermitX11Forwarding, true},
            };
            // the lists reserved exactly: one pass counting them
            size_t opens = 0;
            size_t listens = 0;
            for (const auto& o : e.options) {
                opens += same_option(o.first.as_string_view(), "permitopen") ? 1 : 0;
                listens += same_option(o.first.as_string_view(), "permitlisten") ? 1 : 0;
            }
            l.open.reserve(opens);
            l.listen.reserve(listens);
            for (const auto& o : e.options) {
                const std::string_view name = o.first.as_string_view();
                if (same_option(name, "restrict")) {
                    l.permits = 0;
                    continue;
                }
                bool flag = false;
                for (const Flag& f : Flags) {
                    if (same_option(name, f.name)) {
                        l.permits = f.on ? uint8_t(l.permits | f.bit) : uint8_t(l.permits & ~f.bit);
                        flag = true;
                        break;
                    }
                }
                if (flag) {
                    continue;
                }
                if (same_option(name, "command")) {
                    l.forced = true;   // one at most: a second refuses the line
                    l.command = o.second;
                } else if (same_option(name, "permitopen")) {
                    l.open.push_back(forward_of(o.second));
                } else if (same_option(name, "permitlisten")) {
                    l.listen.push_back(forward_of(o.second));
                }
            }
            // the first of a name holds, as sshd's (run); at most
            // SshdEnvironmentNames, the line read before
            const std::vector<size_t> firsts = environment_firsts(e.options);
            l.environment.reserve(firsts.size());
            for (size_t i : firsts) {
                const std::string_view value = e.options[i].second.as_string_view();
                const size_t eq = value.find('=');
                l.environment.push_back(pair<string, string>(string(value.substr(0, eq)), string(value.substr(eq + 1))));
            }
            return l;
        }

        bool open_permitted(const vector<ForwardPermit>& places, std::string_view host, uint32_t port) noexcept {
            for (const auto& p : places) {
                const std::string_view h = p.host.as_string_view();
                if ((h == "*" || h == host) && (p.port == 0 || p.port == port)) {
                    return true;
                }
            }
            return false;
        }

        bool listen_permitted(const vector<ForwardPermit>& places, std::string_view host, uint32_t port) noexcept {
            // sshd lowercases the host a client asks to listen on and matches
            // the line's pattern, its case kept, against that (run as the
            // oracle: "LOCAL*" lets no LOCALHOST through, "localhost" lets
            // LocalHost through). A host past 255 bytes, longer than any host
            // name, is tried against no pattern: only a place without a host
            // or the host "*" lets it through
            char lower[255];
            const bool named = host.size() <= sizeof(lower);
            if (named) {
                for (size_t i = 0; i < host.size(); ++i) {
                    const unsigned char c = static_cast<unsigned char>(host[i]);
                    lower[i] = static_cast<char>(c + (uint8_t(c - 'A') <= 'Z' - 'A' ? 'a' - 'A' : 0));
                }
            }
            const std::string_view requested(lower, named ? host.size() : 0);
            for (const auto& p : places) {
                if (p.port != 0 && p.port != port) {
                    continue;
                }
                const std::string_view h = p.host.as_string_view();
                if (p.any_host || h == "*" || (named && pattern_matches(h, requested))) {
                    return true;
                }
            }
            return false;
        }
    }

    authorization::authorization(const authorized_keys::entry& line) noexcept
    : _allowed(true), _line(line) {
    }

    namespace detail {
        bool read_authorized_line(std::string_view line, authorized_keys::entry& out) {
            bool sshd_reads = false;
            return read_line(line, out, sshd_reads);
        }

        namespace {
            // The line of a key as find() chooses it, by its index in the
            // lines held; their count when there is none
            size_t line_of(const AuthorizedKeysState& s, const ssh::public_key& key) noexcept {
                optional<ssh::certificate> cert = key.is_certificate() ? key.certificate() : nullopt;
                for (size_t i = 0; i < s.entries.size(); ++i) {
                    const auto& e = s.entries[i];
                    const bool ca = e.has("cert-authority");
                    if ((!ca && e.key == key) || (ca && cert && e.key == cert->signature_key)) {
                        return i;
                    }
                }
                return s.entries.size();
            }
        }
    }

    authorized_keys::authorized_keys() noexcept
    : _s(make_tracked<detail::AuthorizedKeysState>()) {
    }

    authorized_keys authorized_keys::parse(string_view text) noexcept {
        authorized_keys k;
        std::string_view v = text;
        size_t from = 0;
        while (from < v.size()) {
            size_t nl = v.find('\n', from);
            std::string_view line = v.substr(from, nl == std::string_view::npos ? std::string_view::npos : nl - from);
            entry e;
            bool sshd_reads = false;
            if (detail::read_line(line, e, sshd_reads)) {
                if (!sshd_reads) {
                    k._s->refused.push_back(k._s->entries.size());
                }
                k._s->entries.push_back(std::move(e));
            }
            if (nl == std::string_view::npos) {
                break;
            }
            from = nl + 1;
        }
        return k;
    }

    optional<authorized_keys::entry> authorized_keys::find(const ssh::public_key& key) const noexcept {
        const size_t at = detail::line_of(*_s, key);
        if (at == _s->entries.size()) {
            return nullopt;
        }
        return _s->entries[at];
    }

    size_t authorized_keys::size() const noexcept {
        return _s->entries.size();
    }
}

namespace sgcl::inline v1::net::ssh {
    namespace detail {
        bool is_key_type(std::string_view word) noexcept {
            KeyKind k;
            bool cert;
            return kind_of_name(word, k, cert);
        }
    }

    bool authorized_keys::entry::has(std::string_view name) const noexcept {
        for (const auto& o : options) {
            if (detail::same_option(o.first.as_string_view(), name)) {
                return true;
            }
        }
        return false;
    }

    // read_text's exceptions (its page) answered as this noexcept load's
    // error (DESIGN 1151; they ended the program): std::system_error, a path
    // whose reads wait (a device; a FIFO but on macOS) where the reactor's
    // thread cannot be made, its code kept; length_error, a file longer
    // than a string holds (4 GiB), file_too_large
    expected<authorized_keys, io::error> authorized_keys::load(string_view path) noexcept {
        try {
            auto text = io::read_text(path);
            if (!text) {
                return unexpected(text.error());
            }
            return parse(*text);
        } catch (const std::system_error& e) {
            return unexpected(io::error(e.code(), "read", string(path)));
        } catch (const std::length_error&) {
            return unexpected(io::error(std::make_error_code(std::errc::file_too_large), "read", string(path)));
        }
    }

    // The line that decided carried in the answer (package 1490): the
    // server applies its options to the login
    authorization authorized_keys::allows(string_view user, const ssh::public_key& key) const noexcept {
        const size_t at = detail::line_of(*_s, key);
        if (at < _s->entries.size() && !_s->entries[at].has("from") && _allows(user, key, at)) {
            return authorization(_s->entries[at]);
        }
        return authorization();
    }

    authorization authorized_keys::allows(const key_login& login) const noexcept {
        const size_t at = detail::line_of(*_s, login.key);
        if (at == _s->entries.size() || !_allows(login.user, login.key, at)) {
            return authorization();
        }
        const entry& e = _s->entries[at];
        if (e.has("from") && !detail::from_allows(e.option("from").as_string_view(), login.remote.address())) {
            return authorization();
        }
        return authorization(e);
    }
}
