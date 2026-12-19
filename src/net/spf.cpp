//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/spf.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/array.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/net/dns.h>
#include <sgcl/net/ip.h>
#include <src/net/detail/dns_message.h>

#include <sgcl/net/spf.h>
#include <src/net/spf_state.h>
#include <src/net/detail/dns_resolver.h>
#include <sgcl/time/datetime.h>
#include <src/net/detail/mail_auth.h>
#include <string>
#include <string_view>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <utility>

namespace sgcl::inline v1::net::spf {
    namespace detail {
        bool spf_macro_valid(std::string_view s, bool exp) noexcept {
            for (size_t i = 0; i < s.size(); ++i) {
                char c = s[i];
                if (c != '%') {
                    if (unsigned(c) < 0x21 || unsigned(c) > 0x7E) {
                        if (!(exp && c == ' ')) {
                            return false;
                        }
                    }
                    continue;
                }
                if (i + 1 >= s.size()) {
                    return false;
                }
                char n = s[++i];
                if (n == '%' || n == '_' || n == '-') {
                    continue;
                }
                if (n != '{' || i + 1 >= s.size()) {
                    return false;
                }
                char l = mail_lower(s[++i]);
                bool letter = l == 's' || l == 'l' || l == 'o' || l == 'd' || l == 'i' || l == 'p' || l == 'h' || l == 'v';
                bool exp_letter = l == 'c' || l == 'r' || l == 't';
                if (!letter && !(exp && exp_letter)) {
                    return false;
                }
                ++i;
                while (i < s.size() && spf_digit(s[i])) {
                    ++i;
                }
                if (i < s.size() && mail_lower(s[i]) == 'r') {
                    ++i;
                }
                while (i < s.size() && std::string_view(".-+,/_=").find(s[i]) != std::string_view::npos) {
                    ++i;
                }
                if (i >= s.size() || s[i] != '}') {
                    return false;
                }
            }
            return true;
        }

        bool spf_domain_spec_valid(std::string_view s) noexcept {
            if (s.empty() || !spf_macro_valid(s, false)) {
                return false;
            }
            if (s.back() == '}') {
                return true;
            }
            std::string_view t = s;
            if (t.back() == '.') {
                t.remove_suffix(1);
            }
            size_t dot = t.rfind('.');
            if (dot == std::string_view::npos) {
                return false;
            }
            std::string_view top = t.substr(dot + 1);
            if (top.empty() || top.front() == '-' || top.back() == '-') {
                return false;
            }
            bool alpha = false;
            for (char c : top) {
                if (!spf_alpha(c) && !spf_digit(c) && c != '-') {
                    return false;
                }
                alpha |= spf_alpha(c) || c == '-';
            }
            return alpha;
        }

        bool spf_cidr(std::string_view s, int max, int& out) noexcept {
            if (s.empty() || s.size() > 3 || (s.size() > 1 && s[0] == '0')) {
                return false;
            }
            int n = 0;
            for (char c : s) {
                if (!spf_digit(c)) {
                    return false;
                }
                n = n * 10 + (c - '0');
            }
            if (n > max) {
                return false;
            }
            out = n;
            return true;
        }

        bool spf_dual(std::string_view rest, SpfTerm& t) noexcept {
            size_t slash = rest.find('/');
            std::string_view spec = rest.substr(0, slash);
            std::string_view cidr = slash == std::string_view::npos ? std::string_view() : rest.substr(slash);
            if (!spec.empty()) {
                if (spec[0] != ':' || !spf_domain_spec_valid(spec.substr(1))) {
                    return false;
                }
                t.domain = std::string(spec.substr(1));
            }
            if (cidr.empty()) {
                return true;
            }
            if (cidr.substr(0, 2) == "//") {
                return spf_cidr(cidr.substr(2), 128, t.cidr6);
            }
            size_t six = cidr.find("//");
            if (!spf_cidr(cidr.substr(1, six == std::string_view::npos ? std::string_view::npos : six - 1), 32, t.cidr4)) {
                return false;
            }
            return six == std::string_view::npos || spf_cidr(cidr.substr(six + 2), 128, t.cidr6);
        }

        bool spf_parse(std::string_view text, SpfRecord& rec) {
            size_t at = 6;   // past "v=spf1"
            while (at < text.size()) {
                while (at < text.size() && text[at] == ' ') {
                    ++at;
                }
                if (at >= text.size()) {
                    break;
                }
                size_t end = text.find(' ', at);
                std::string_view term = text.substr(at, end == std::string_view::npos ? std::string_view::npos : end - at);
                at = end == std::string_view::npos ? text.size() : end;
                // a modifier: name "=" macro-string, the name ALPHA *( ALPHA / DIGIT / "-" / "_" / "." )
                size_t eq = term.find('=');
                size_t sep = term.find_first_of(":/");
                if (eq != std::string_view::npos && (sep == std::string_view::npos || eq < sep)) {
                    std::string_view name = term.substr(0, eq);
                    std::string_view value = term.substr(eq + 1);
                    if (name.empty() || !spf_alpha(name[0])) {
                        return false;
                    }
                    for (char c : name) {
                        if (!spf_alpha(c) && !spf_digit(c) && c != '-' && c != '_' && c != '.') {
                            return false;
                        }
                    }
                    if (mail_iequal(name, "redirect")) {
                        if (rec.has_redirect || !spf_domain_spec_valid(value)) {
                            return false;
                        }
                        rec.has_redirect = true;
                        rec.redirect = std::string(value);
                    } else if (mail_iequal(name, "exp")) {
                        if (rec.has_exp || !spf_domain_spec_valid(value)) {
                            return false;
                        }
                        rec.has_exp = true;
                        rec.exp = std::string(value);
                    } else if (!spf_macro_valid(value, false)) {
                        return false;
                    }
                    continue;
                }
                SpfTerm t;
                t.text = std::string(term);
                std::string_view m = term;
                if (!m.empty() && std::string_view("+-~?").find(m[0]) != std::string_view::npos) {
                    t.qualifier = m[0];
                    m.remove_prefix(1);
                }
                size_t name_end = m.find_first_of(":/");
                std::string name = mail_lowered(m.substr(0, name_end));
                std::string_view rest = name_end == std::string_view::npos ? std::string_view() : m.substr(name_end);
                if (name == "all") {
                    if (!rest.empty()) {
                        return false;
                    }
                    t.kind = SpfKind::all;
                    rec.has_all = true;
                } else if (name == "include" || name == "exists") {
                    if (rest.size() < 2 || rest[0] != ':' || !spf_domain_spec_valid(rest.substr(1))) {
                        return false;
                    }
                    t.kind = name == "include" ? SpfKind::include : SpfKind::exists;
                    t.domain = std::string(rest.substr(1));
                } else if (name == "a" || name == "mx") {
                    t.kind = name == "a" ? SpfKind::a : SpfKind::mx;
                    if (!spf_dual(rest, t)) {
                        return false;
                    }
                } else if (name == "ptr") {
                    t.kind = SpfKind::ptr;
                    if (!rest.empty()) {
                        if (rest[0] != ':' || !spf_domain_spec_valid(rest.substr(1))) {
                            return false;
                        }
                        t.domain = std::string(rest.substr(1));
                    }
                } else if (name == "ip4" || name == "ip6") {
                    bool four = name == "ip4";
                    if (rest.size() < 2 || rest[0] != ':') {
                        return false;
                    }
                    std::string_view addr = rest.substr(1);
                    size_t slash = addr.find('/');
                    std::string_view ip = addr.substr(0, slash);
                    auto parsed = IpText::parse(ip);
                    if (!parsed || parsed->has_zone() || (four ? !parsed->is_v4() : !parsed->is_v6())) {
                        return false;
                    }
                    t.kind = four ? SpfKind::ip4 : SpfKind::ip6;
                    t.address = *parsed;
                    if (slash != std::string_view::npos && !spf_cidr(addr.substr(slash + 1), four ? 32 : 128, four ? t.cidr4 : t.cidr6)) {
                        return false;
                    }
                } else {
                    return false;
                }
                rec.terms.push_back(std::move(t));
            }
            return true;
        }

        std::string spf_ip_dotted(const ip_address& ip) {
            auto b = ip.bytes();
            std::string out;
            if (ip.is_v4()) {
                for (int i = 12; i < 16; ++i) {
                    if (i > 12) {
                        out += '.';
                    }
                    out += std::to_string(unsigned(b[size_t(i)]));
                }
                return out;
            }
            static constexpr char hex[] = "0123456789abcdef";
            for (size_t i = 0; i < 16; ++i) {
                if (i) {
                    out += '.';
                }
                out += hex[b[i] >> 4];
                out += '.';
                out += hex[b[i] & 15];
            }
            return out;
        }

        std::string spf_transform(std::string_view value, size_t n, bool reverse, std::string_view delimiters) {
            if (delimiters.empty()) {
                delimiters = ".";
            }
            vector<std::string_view> parts;
            size_t at = 0;
            for (size_t i = 0; i <= value.size(); ++i) {
                if (i == value.size() || delimiters.find(value[i]) != std::string_view::npos) {
                    parts.push_back(value.substr(at, i - at));
                    at = i + 1;
                }
            }
            if (reverse) {
                for (size_t i = 0, j = parts.size() - 1; i < j; ++i, --j) {
                    std::swap(parts[i], parts[j]);
                }
            }
            size_t from = n && n < parts.size() ? parts.size() - n : 0;
            std::string out;
            for (size_t i = from; i < parts.size(); ++i) {
                if (i > from) {
                    out += '.';
                }
                out += parts[i];
            }
            return out;
        }

        std::string spf_url_escape(std::string_view s) {
            static constexpr char hex[] = "0123456789ABCDEF";
            std::string out;
            for (char c : s) {
                if (spf_alpha(c) || spf_digit(c) || c == '-' || c == '.' || c == '_' || c == '~') {
                    out += c;
                } else {
                    out += '%';
                    out += hex[uint8_t(c) >> 4];
                    out += hex[uint8_t(c) & 15];
                }
            }
            return out;
        }

        // rules-lint: ok short: a domain
        async::task<DnsAnswer> spf_query(tracked_ptr<SpfState> st, std::string name, uint16_t type) {
            if (sgcl::clock::now() >= st->deadline) {
                st->timed_out = true;
                co_return dns_outcome(DnsStatus::timeout);
            }
            if (name.empty() || name.back() != '.') {
                name += '.';
            }
            DnsAnswer a = co_await dns_lookup(string(name), type, false, st->settings, async::stop_token());
            if (a.status == DnsStatus::timeout && sgcl::clock::now() >= st->deadline) {
                st->timed_out = true;
            }
            co_return a;
        }

        // rules-lint: ok a target of a record's term (ptr), at most one TXT answer; the waits are the check's lookups, ended by its deadline (options::timeout or 20 s, set in
        // spf_check)
        async::task<std::string> spf_validated_name(tracked_ptr<SpfState> st, std::string domain) {
            const ip_address& ip = st->ip;
            // rules-lint: ok short: a reverse name
            std::string rev;
            auto b = ip.bytes();
            if (ip.is_v4()) {
                rev = std::to_string(unsigned(b[15])) + "." + std::to_string(unsigned(b[14])) + "." + std::to_string(unsigned(b[13])) + "." + std::to_string(unsigned(b[12])) + ".in-addr.arpa";
            } else {
                static constexpr char hex[] = "0123456789abcdef";
                for (size_t i = 16; i-- > 0;) {
                    rev += hex[b[i] & 15];
                    rev += '.';
                    rev += hex[b[i] >> 4];
                    rev += '.';
                }
                rev += "ip6.arpa";
            }
            DnsAnswer ptr = co_await spf_query(st, rev, dns_type::ptr);
            if (ptr.status != DnsStatus::ok) {
                co_return std::string();
            }
            // rules-lint: ok short: a name
            std::string fallback;
            size_t n = 0;
            for (auto& r : ptr.records) {
                if (++n > 10) {
                    break;
                }
                // rules-lint: ok short: a name
                std::string name = mail_domain(r.name.as_string_view());
                DnsAnswer a = co_await spf_query(st, name, ip.is_v4() ? dns_type::a : dns_type::aaaa);
                if (a.status != DnsStatus::ok) {
                    continue;
                }
                bool found = false;
                for (auto& x : a.records) {
                    found |= x.address_size == (ip.is_v4() ? 4 : 16) && std::equal(x.address, x.address + x.address_size, b.data() + (ip.is_v4() ? 12 : 0));
                }
                if (!found) {
                    continue;
                }
                if (mail_under(name, domain)) {
                    co_return name;
                }
                if (fallback.empty()) {
                    fallback = name;
                }
            }
            co_return fallback;
        }

        // rules-lint: ok a domain checked by spf_check_host (253) and a record's term and its expansion, at most one TXT answer; the waits are the check's lookups, ended by its
        // deadline (options::timeout or 20 s, set in spf_check)
        async::task<bool> spf_expand(tracked_ptr<SpfState> st, std::string domain, std::string spec, bool exp, std::string* out) {
            // rules-lint: ok a record's term and its expansion, at most one TXT answer; the waits are the check's lookups, ended by its deadline (options::timeout or 20 s, set
            // in spf_check)
            std::string r;
            for (size_t i = 0; i < spec.size(); ++i) {
                char c = spec[i];
                if (c != '%') {
                    r += c;
                    continue;
                }
                char n = spec[++i];
                if (n == '%') {
                    r += '%';
                    continue;
                }
                if (n == '_') {
                    r += ' ';
                    continue;
                }
                if (n == '-') {
                    r += "%20";
                    continue;
                }
                char letter = spec[++i];
                bool upper = letter >= 'A' && letter <= 'Z';
                letter = mail_lower(letter);
                ++i;
                size_t digits = 0;
                bool has_digits = false;
                while (spf_digit(spec[i])) {
                    digits = digits * 10 + size_t(spec[i] - '0');
                    if (digits > 128) {
                        digits = 128;
                    }
                    has_digits = true;
                    ++i;
                }
                if (has_digits && digits == 0) {
                    co_return false;
                }
                bool reverse = false;
                if (mail_lower(spec[i]) == 'r') {
                    reverse = true;
                    ++i;
                }
                size_t delim_from = i;
                while (spec[i] != '}') {
                    ++i;
                }
                std::string_view delimiters = std::string_view(spec).substr(delim_from, i - delim_from);
                // rules-lint: ok empty across its one suspension, the p macro's lookup
                std::string value;
                switch (letter) {
                    case 's': value = st->sender; break;
                    case 'l': value = st->local; break;
                    case 'o': value = st->sender_domain; break;
                    case 'd': value = domain; break;
                    case 'i': value = spf_ip_dotted(st->ip); break;
                    case 'p': {
                        if (++st->lookups > st->max_lookups) {
                            co_return false;
                        }
                        value = co_await spf_validated_name(st, domain);
                        if (value.empty()) {
                            value = "unknown";
                        }
                        break;
                    }
                    case 'v': value = st->ip.is_v4() ? "in-addr" : "ip6"; break;
                    case 'h': value = st->helo; break;
                    case 'c': value = std::string(st->ip.to_string().as_string_view()); break;
                    case 'r': value = st->receiver.empty() ? std::string("unknown") : st->receiver; break;
                    case 't': value = std::to_string(st->now); break;
                    default: co_return false;
                }
                value = spf_transform(value, digits, reverse, delimiters);
                r += upper ? spf_url_escape(value) : value;
            }
            if (!exp && r.size() > 253) {
                // a domain past 253 characters loses labels from its left
                // (§7.3), cut once: at the first dot that leaves 253 or
                // fewer, else at the last (a label longer than that stays)
                size_t dot = r.find('.', r.size() - 254);
                if (dot == std::string::npos) {
                    dot = r.rfind('.');
                }
                if (dot != std::string::npos) {
                    r.erase(0, dot + 1);
                }
            }
            *out = std::move(r);
            co_return true;
        }

        bool spf_in(const ip_address& ip, const uint8_t* address, uint8_t size, int cidr4, int cidr6) {
            if ((ip.is_v4() ? 4 : 16) != size) {
                return false;
            }
            ip_address other = size == 4 ? ip_address::v4(address[0], address[1], address[2], address[3]) : [&] {
                array<uint8_t, 16> b;
                std::copy(address, address + 16, b.data());
                return ip_address::v6(b);
            }();
            return ip_network(other, size == 4 ? cidr4 : cidr6).contains(ip);
        }

        SpfOutcome spf_error(spf::status s, std::string why) {
            SpfOutcome o;
            o.status = s;
            o.reason = std::move(why);
            return o;
        }

        bool spf_void(SpfState& st, const DnsAnswer& a, SpfOutcome& err) {
            if (a.status == DnsStatus::nxdomain || a.status == DnsStatus::nodata || (a.status == DnsStatus::ok && a.records.empty())) {
                if (++st.voids > st.max_voids) {
                    err = spf_error(status::permerror, "too many void DNS lookups");
                    return false;
                }
                return true;
            }
            if (a.status != DnsStatus::ok) {
                err = spf_error(status::temperror, st.timed_out ? "the check took too long" : "DNS lookup failed");
                return false;
            }
            return true;
        }

        status spf_qualified(char q) noexcept {
            switch (q) {
                case '-': return status::fail;
                case '~': return status::softfail;
                case '?': return status::neutral;
                default: return status::pass;
            }
        }

        // rules-lint: ok short: a domain
        async::task<SpfOutcome> spf_check_host(tracked_ptr<SpfState> st, std::string domain, bool top) {
            if (!mail_valid_domain(domain)) {
                co_return spf_error(status::none, "no valid domain");
            }
            DnsAnswer txt = co_await spf_query(st, domain, dns_type::txt);
            if (txt.status == DnsStatus::nxdomain || txt.status == DnsStatus::nodata) {
                co_return spf_error(status::none, "no SPF record");
            }
            if (txt.status != DnsStatus::ok) {
                co_return spf_error(status::temperror, st->timed_out ? "the check took too long" : "DNS lookup of the record failed");
            }
            const string* record = nullptr;
            for (auto& r : txt.records) {
                std::string_view v = r.text.as_string_view();
                if (v.size() >= 6 && mail_iequal(v.substr(0, 6), "v=spf1") && (v.size() == 6 || v[6] == ' ')) {
                    if (record) {
                        co_return spf_error(status::permerror, "more than one SPF record");
                    }
                    record = &r.text;
                }
            }
            if (!record) {
                co_return spf_error(status::none, "no SPF record");
            }
            // rules-lint: ok a record of one TXT answer; the waits are lookups the resolver bounds (dns::options::timeout an attempt, resolv.conf's
            // or 5 s, attempts rounds; sgcl/net/dns.h)
            SpfRecord rec;
            if (!spf_parse(record->as_string_view(), rec)) {
                co_return spf_error(status::permerror, "SPF record syntax error");
            }
            // rules-lint: ok short: an outcome
            SpfOutcome err;
            for (auto& t : rec.terms) {
                bool match = false;
                switch (t.kind) {
                    case SpfKind::all:
                        match = true;
                        break;
                    case SpfKind::ip4:
                    case SpfKind::ip6: {
                        auto b = t.address.bytes();
                        match = spf_in(st->ip, t.kind == SpfKind::ip4 ? b.data() + 12 : b.data(), t.kind == SpfKind::ip4 ? 4 : 16, t.cidr4, t.cidr6);
                        break;
                    }
                    case SpfKind::include: {
                        if (++st->lookups > st->max_lookups) {
                            co_return spf_error(status::permerror, "too many DNS lookups");
                        }
                        // rules-lint: ok short: a target
                        std::string target;
                        if (!co_await spf_expand(st, domain, t.domain, false, &target)) {
                            co_return spf_error(status::permerror, "macro error");
                        }
                        // rules-lint: ok max_lookups levels (10 by default, RFC 7208 §4.6.4): each include and redirect counts a lookup before it follows the target; the frames are the library's, on the heap, each await a symmetric transfer, so no thread's stack grows with the chain
                        SpfOutcome inner = co_await spf_check_host(st, target, false);
                        switch (inner.status) {
                            case status::pass: match = true; break;
                            case status::fail:
                            case status::softfail:
                            case status::neutral: break;
                            case status::temperror: co_return inner;
                            case status::permerror: co_return inner;
                            case status::none: co_return spf_error(status::permerror, "include of a domain without an SPF record");
                        }
                        break;
                    }
                    case SpfKind::a:
                    case SpfKind::mx:
                    case SpfKind::exists: {
                        if (++st->lookups > st->max_lookups) {
                            co_return spf_error(status::permerror, "too many DNS lookups");
                        }
                        // rules-lint: ok short: a target
                        std::string target = domain;
                        if (!t.domain.empty() && !co_await spf_expand(st, domain, t.domain, false, &target)) {
                            co_return spf_error(status::permerror, "macro error");
                        }
                        if (DnsName name; !mail_valid_domain(target) || !dns_name_from_text(target, name)) {
                            break;   // the expansion is no domain (an empty label of %{l}, a stray `\` of a quoted local part): it matches nothing, and no DNS is asked
                        }
                        if (t.kind == SpfKind::exists) {
                            DnsAnswer a = co_await spf_query(st, target, dns_type::a);
                            if (!spf_void(*st, a, err)) {
                                co_return err;
                            }
                            match = a.status == DnsStatus::ok && !a.records.empty();
                            break;
                        }
                        uint16_t type = st->ip.is_v4() ? dns_type::a : dns_type::aaaa;
                        vector<string> hosts;
                        if (t.kind == SpfKind::a) {
                            hosts.push_back(string(target));
                        } else {
                            DnsAnswer mx = co_await spf_query(st, target, dns_type::mx);
                            if (!spf_void(*st, mx, err)) {
                                co_return err;
                            }
                            if (mx.records.size() > 10) {
                                co_return spf_error(status::permerror, "more than 10 MX records");
                            }
                            for (auto& r : mx.records) {
                                if (r.name.as_string_view() != "." && !r.name.empty()) {
                                    hosts.push_back(r.name);
                                }
                            }
                        }
                        for (auto& h : hosts) {
                            DnsAnswer a = co_await spf_query(st, std::string(h.as_string_view()), type);
                            if (t.kind == SpfKind::a) {
                                if (!spf_void(*st, a, err)) {
                                    co_return err;
                                }
                            } else if (a.status != DnsStatus::ok && a.status != DnsStatus::nxdomain && a.status != DnsStatus::nodata) {
                                co_return spf_error(status::temperror, st->timed_out ? "the check took too long" : "DNS lookup failed");
                            }
                            for (auto& r : a.records) {
                                match |= spf_in(st->ip, r.address, r.address_size, t.cidr4, t.cidr6);
                            }
                            if (match) {
                                break;
                            }
                        }
                        break;
                    }
                    case SpfKind::ptr: {
                        if (++st->lookups > st->max_lookups) {
                            co_return spf_error(status::permerror, "too many DNS lookups");
                        }
                        // rules-lint: ok a record's term and its expansion, at most one TXT answer; the waits are the check's lookups, ended by its deadline (options::timeout
                        // or 20 s, set in spf_check)
                        std::string target = domain;
                        if (!t.domain.empty() && !co_await spf_expand(st, domain, t.domain, false, &target)) {
                            co_return spf_error(status::permerror, "macro error");
                        }
                        std::string name = co_await spf_validated_name(st, mail_domain(target));
                        match = !name.empty() && mail_under(name, mail_domain(target));
                        break;
                    }
                }
                if (match) {
                    // rules-lint: ok an outcome naming a record's term, at most one TXT answer; the waits are the check's lookups, ended by its deadline (options::timeout or 20
                    // s, set in spf_check)
                    SpfOutcome o;
                    o.status = spf_qualified(t.qualifier);
                    o.mechanism = t.text;
                    if (o.status == status::fail && top && rec.has_exp) {
                        // rules-lint: ok short: a place
                        std::string where;
                        if (co_await spf_expand(st, domain, rec.exp, false, &where) && mail_valid_domain(where)) {
                            DnsAnswer e = co_await spf_query(st, where, dns_type::txt);
                            if (e.status == DnsStatus::ok && e.records.size() == 1 && spf_macro_valid(e.records[0].text.as_string_view(), true)) {
                                // rules-lint: ok empty across the expansion that fills it, no suspension after
                                std::string text;
                                if (co_await spf_expand(st, domain, std::string(e.records[0].text.as_string_view()), true, &text)) {
                                    o.explanation = std::move(text);
                                }
                            }
                        }
                    }
                    co_return o;
                }
            }
            if (rec.has_redirect && !rec.has_all) {
                if (++st->lookups > st->max_lookups) {
                    co_return spf_error(status::permerror, "too many DNS lookups");
                }
                // rules-lint: ok short: a target
                std::string target;
                if (!co_await spf_expand(st, domain, rec.redirect, false, &target)) {
                    co_return spf_error(status::permerror, "macro error");
                }
                // rules-lint: ok max_lookups levels (10 by default, RFC 7208 §4.6.4): each include and redirect counts a lookup before it follows the target; the frames are the library's, on the heap, each await a symmetric transfer, so no thread's stack grows with the chain
                SpfOutcome r = co_await spf_check_host(st, target, top);
                if (r.status == status::none) {
                    co_return spf_error(status::permerror, "redirect to a domain without an SPF record");
                }
                co_return r;
            }
            SpfOutcome o;
            o.status = status::neutral;
            o.mechanism = "default";
            co_return o;
        }

        async::task<spf::result> spf_check(ip_address client, string sender, string helo, spf::options o) {
            spf::result out;
            auto settings = DnsAccess::settings(o.dns);
            tracked_ptr st = make_tracked<SpfState>();
            st->ip = client.is_v4_mapped() ? client.unmap() : client.with_zone(string());
            st->helo = mail_domain(helo.as_string_view());
            // rules-lint: ok the program's sender, held for the call it awaits
            std::string s(sender.as_string_view());
            size_t at = s.rfind('@');
            if (s.empty() || at == std::string::npos) {
                st->local = "postmaster";
                st->sender_domain = s.empty() ? st->helo : mail_domain(s);
            } else {
                st->local = at == 0 ? std::string("postmaster") : s.substr(0, at);
                st->sender_domain = mail_domain(std::string_view(s).substr(at + 1));
            }
            st->sender = st->local + "@" + st->sender_domain;
            st->receiver = std::string(o.receiver.as_string_view());
            st->max_lookups = o.max_lookups;
            st->max_voids = o.max_void_lookups;
            st->deadline = sgcl::clock::now() + (o.timeout > duration::zero() ? o.timeout : 20 * second);
            st->now = time::now().unix_seconds();
            out.domain = string(st->sender_domain);
            if (!settings) {
                out.status = status::temperror;
                out.reason = settings.error().message();
                co_return out;
            }
            st->settings = std::move(*settings);
            st->settings.multicast = false;        // a name under .local in a sender's record: not found, never asked of the link
            st->settings.deadline = st->deadline;  // every query within the check's time
            if (!client.is_valid()) {
                out.status = status::none;
                out.reason = string("no client address");
                co_return out;
            }
            SpfOutcome r = co_await spf_check_host(st, st->sender_domain, true);
            out.status = r.status;
            out.mechanism = string(r.mechanism);
            out.explanation = string(r.explanation);
            out.reason = string(r.reason);
            out.lookups = st->lookups;
            co_return out;
        }
    }
}

namespace sgcl::inline v1::net::spf {
    string to_string(status s) noexcept {
        switch (s) {
            case status::none: return string("none");
            case status::neutral: return string("neutral");
            case status::pass: return string("pass");
            case status::fail: return string("fail");
            case status::softfail: return string("softfail");
            case status::temperror: return string("temperror");
            case status::permerror: return string("permerror");
        }
        return string("none");
    }
}

namespace sgcl::inline v1::net::spf {
    async::task<result> async_check(ip_address client, string sender, string helo, options o) noexcept {
        return detail::spf_check(client, std::move(sender), std::move(helo), std::move(o));
    }

    async::task<result> async_check(query q, options o) noexcept {
        return detail::spf_check(q.client, std::move(q.sender), std::move(q.helo), std::move(o));
    }
}
