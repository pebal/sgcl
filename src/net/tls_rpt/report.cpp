//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/tls_rpt/report.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/compress/gzip.h>
#include <sgcl/compress/limits.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/array_base.h>
#include <sgcl/core/detail/hash_bytes.h>
#include <sgcl/core/detail/keyed_hash.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/detail/string_data.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/function.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/map.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/email.h>
#include <sgcl/encoding/json.h>
#include <sgcl/io/error.h>
#include <sgcl/io/functions.h>
#include <sgcl/io/stream.h>
#include <sgcl/net/dns.h>
#include <sgcl/net/error.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/response_writer.h>
#include <sgcl/net/http/server.h>
#include <sgcl/net/ip.h>
#include <sgcl/net/mta_sts.h>
#include <sgcl/time/datetime.h>
#include <sgcl/time/layout.h>
#include <sgcl/time/zone.h>

#include <sgcl/net/tls_rpt/report.h>
#include <sgcl/core/detail/maker.h>
#include <sgcl/crypto/random.h>
#include <src/encoding/detail/kind_values.h>
#include <src/net/detail/dns_resolver.h>
#include <src/net/detail/mail_auth.h>
#include <src/net/tls_rpt/report_state.h>
#include <algorithm>
#include <mutex>
#include <string>

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::net::tls_rpt {
    auto report::parse(span<const byte> body) -> expected<report, io::error> {
        if (body.size() >= 2 && uint8_t(body[0]) == 0x1F && uint8_t(body[1]) == 0x8B) {
            compress::limits l;
            l.max_size = uint64_t(16) << 20;
            auto plain = compress::gzip::decompress(body, l);
            if (!plain) {
                return unexpected(net::detail::net_error(net::errc::malformed_tls_report, "tls-rpt report", string("a gzip that does not decompress")));
            }
            return detail::rpt_report_parse(std::string_view(reinterpret_cast<const char*>(plain->data()), plain->size()));
        }
        return detail::rpt_report_parse(std::string_view(reinterpret_cast<const char*>(body.data()), body.size()));
    }

    auto report::domain() const -> string {
        if (policies.empty()) {
            return string();
        }
        for (auto& p : policies) {
            if (!net::detail::mail_iequal(p.domain.as_string_view(), policies[0].domain.as_string_view())) {
                return string();
            }
        }
        return policies[0].domain;
    }

    auto session::of(const mta_sts::policy& p) -> session {
        session s;
        s.domain = p.domain;
        s.type = policy_type::sts;
        string text = p.to_string();
        for (auto& line : text.split('\n')) {
            std::string_view v = line.as_string_view();
            if (!v.empty() && v.back() == '\r') {
                v.remove_suffix(1);
            }
            if (!v.empty()) {
                s.policy_strings.push_back(string(v));
            }
        }
        s.mx_hosts = p.mx;
        return s;
    }

    namespace detail {
        expected<record, io::error> rpt_record_parse(std::string_view s) {
            if (s.substr(0, 10) != "v=TLSRPTv1") {
                return unexpected(rpt_bad("tls-rpt record", "not a TLSRPTv1 record"));
            }
            record r;
            bool has_rua = false;
            size_t at = 10;
            while (at < s.size()) {
                while (at < s.size() && mail_wsp(s[at])) {
                    ++at;
                }
                if (at >= s.size()) {
                    break;
                }
                if (s[at] != ';') {
                    return unexpected(rpt_bad("tls-rpt record", "a field not separated by ';'"));
                }
                ++at;
                while (at < s.size() && mail_wsp(s[at])) {
                    ++at;
                }
                if (at >= s.size()) {
                    break;
                }
                size_t end = s.find(';', at);
                if (end == std::string_view::npos) {
                    end = s.size();
                }
                std::string_view field = mail_trim(s.substr(at, end - at));
                at = end;
                size_t eq = field.find('=');
                if (eq == std::string_view::npos || eq == 0) {
                    return unexpected(rpt_bad("tls-rpt record", "a field that is no name=value"));
                }
                std::string_view name = field.substr(0, eq), value = field.substr(eq + 1);
                if (name == "rua") {
                    if (has_rua) {
                        continue;
                    }
                    size_t i = 0;
                    while (i <= value.size()) {
                        size_t comma = value.find(',', i);
                        std::string_view uri = mail_trim(value.substr(i, comma == std::string_view::npos ? std::string_view::npos : comma - i));
                        if (uri.empty() || uri.find(':') == std::string_view::npos) {
                            return unexpected(rpt_bad("tls-rpt record", "a rua that is no URI"));
                        }
                        r.rua.push_back(string(uri));
                        if (comma == std::string_view::npos) {
                            break;
                        }
                        i = comma + 1;
                    }
                    has_rua = true;
                    continue;
                }
                for (char c : name) {
                    if (!((c >= '0' && c <= '9') || ((c | 0x20) >= 'a' && (c | 0x20) <= 'z') || c == '_' || c == '-' || c == '.')) {
                        return unexpected(rpt_bad("tls-rpt record", "a field of a malformed name"));
                    }
                }
            }
            if (!has_rua) {
                return unexpected(rpt_bad("tls-rpt record", "no rua"));
            }
            return r;
        }

        bool rpt_strings(const encoding::json& a, vector<string>& out) {
            if (a.is_null()) {
                return true;
            }
            if (!a.is_array()) {
                return false;
            }
            for (auto& e : a.elements()) {
                if (!e.is_string()) {
                    return false;
                }
                auto s = e.as_string();
                out.push_back(s);
            }
            return true;
        }

        bool rpt_policy_type(std::string_view v, policy_type& out) noexcept {
            if (v == "sts") {
                out = policy_type::sts;
            } else if (v == "tlsa") {
                out = policy_type::tlsa;
            } else if (v == "no-policy-found") {
                out = policy_type::no_policy_found;
            } else {
                return false;
            }
            return true;
        }

        optional<ip_address> rpt_ip(const encoding::json& v) {
            if (!v.is_string()) {
                return nullopt;
            }
            auto s = v.as_string();
            auto ip = ip_address::parse(s);
            if (!ip) {
                return nullopt;
            }
            return *ip;
        }

        expected<report, io::error> rpt_report_parse(std::string_view text) {
            const char* op = "tls-rpt report";
            auto j = encoding::json::parse(text);   // the view itself: parse reads it where it lies (DESIGN 969)
            if (!j || !j->is_object()) {
                return unexpected(rpt_bad(op, "not a JSON object"));
            }
            report r;
            auto org = encoding::detail::string_of((*j)["organization-name"]);
            auto contact = encoding::detail::string_of((*j)["contact-info"]);
            auto id = encoding::detail::string_of((*j)["report-id"]);
            const auto& range = (*j)["date-range"];
            auto start = encoding::detail::string_of(range["start-datetime"]);
            auto end = encoding::detail::string_of(range["end-datetime"]);
            if (!org || !contact || !id || !start || !end) {
                return unexpected(rpt_bad(op, "no organization-name, contact-info, report-id or date-range"));
            }
            auto ts = time::datetime::parse(*start, time::rfc3339);
            auto te = time::datetime::parse(*end, time::rfc3339);
            if (!ts || !te) {
                return unexpected(rpt_bad(op, "a date-range that is no RFC 3339 time"));
            }
            r.organization = *org;
            r.contact = *contact;
            r.id = *id;
            r.start = *ts;
            r.end = *te;
            const auto& policies = (*j)["policies"];
            if (!policies.is_array()) {
                return unexpected(rpt_bad(op, "no policies"));
            }
            for (auto& e : policies.elements()) {
                report::policy p;
                const auto& pol = e["policy"];
                auto type = encoding::detail::string_of(pol["policy-type"]);
                auto domain = encoding::detail::string_of(pol["policy-domain"]);
                if (!type || !domain || !rpt_policy_type(type->as_string_view(), p.type)) {
                    return unexpected(rpt_bad(op, "a policy without policy-type or policy-domain"));
                }
                p.domain = *domain;
                if (!rpt_strings(pol["policy-string"], p.strings) || !rpt_strings(pol["mx-host"], p.mx_hosts)) {
                    return unexpected(rpt_bad(op, "a policy-string or mx-host that is no array of strings"));
                }
                const auto& summary = e["summary"];
                auto ok = encoding::detail::number_uint(summary["total-successful-session-count"]);
                auto bad = encoding::detail::number_uint(summary["total-failure-session-count"]);
                if (!ok || !bad) {
                    return unexpected(rpt_bad(op, "a policy without its summary"));
                }
                p.successful = *ok;
                p.failed = *bad;
                const auto& details = e["failure-details"];
                if (!details.is_null() && !details.is_array()) {
                    return unexpected(rpt_bad(op, "failure-details that are no array"));
                }
                for (auto& d : details.elements()) {
                    report::failure f;
                    auto rt = encoding::detail::string_of(d["result-type"]);
                    auto n = encoding::detail::number_uint(d["failed-session-count"]);
                    if (!rt || !n) {
                        return unexpected(rpt_bad(op, "a failure without result-type or failed-session-count"));
                    }
                    f.result = *rt;
                    f.failed_session_count = *n;
                    f.sending_mta_ip = rpt_ip(d["sending-mta-ip"]);
                    f.receiving_ip = rpt_ip(d["receiving-ip"]);
                    f.receiving_mx_hostname = encoding::detail::string_or(d["receiving-mx-hostname"]);
                    f.receiving_mx_helo = encoding::detail::string_or(d["receiving-mx-helo"]);
                    f.additional_information = encoding::detail::string_or(d["additional-information"]);
                    f.failure_reason_code = encoding::detail::string_or(d["failure-reason-code"]);
                    p.failures.push_back(std::move(f));
                }
                r.policies.push_back(std::move(p));
            }
            return r;
        }

        encoding::json rpt_policy_json(const report::policy& p) {
            using encoding::json;
            json pol = json::object({{string("policy-type"), json(tls_rpt::to_string(p.type))}});
            if (!p.strings.empty()) {
                pol = pol.set("policy-string", json::array(p.strings));
            }
            pol = pol.set("policy-domain", json(p.domain));
            if (!p.mx_hosts.empty()) {
                pol = pol.set("mx-host", json::array(p.mx_hosts));
            }
            json summary = json::object({{string("total-successful-session-count"), json(p.successful)},
                                         {string("total-failure-session-count"), json(p.failed)}});
            json out = json::object({{string("policy"), pol}, {string("summary"), summary}});
            if (!p.failures.empty()) {
                vector<json> details;
                for (auto& f : p.failures) {
                    json d = json::object({{string("result-type"), json(f.result)}});
                    if (f.sending_mta_ip) {
                        d = d.set("sending-mta-ip", json(f.sending_mta_ip->to_string()));
                    }
                    if (!f.receiving_mx_hostname.empty()) {
                        d = d.set("receiving-mx-hostname", json(f.receiving_mx_hostname));
                    }
                    if (!f.receiving_mx_helo.empty()) {
                        d = d.set("receiving-mx-helo", json(f.receiving_mx_helo));
                    }
                    if (f.receiving_ip) {
                        d = d.set("receiving-ip", json(f.receiving_ip->to_string()));
                    }
                    d = d.set("failed-session-count", json(f.failed_session_count));
                    if (!f.additional_information.empty()) {
                        d = d.set("additional-information", json(f.additional_information));
                    }
                    if (!f.failure_reason_code.empty()) {
                        d = d.set("failure-reason-code", json(f.failure_reason_code));
                    }
                    details.push_back(d);
                }
                out = out.set("failure-details", json::array(details));
            }
            return out;
        }

        optional<encoding::email::part> rpt_find_part(const encoding::email::part& p) {
            using encoding::detail::MailAccess;
            using encoding::detail::MailPart;
            optional<encoding::email::part> found;
            encoding::detail::mail_leaves(MailAccess::node(p), [&](const tracked_ptr<MailPart>& leaf, const MailPart*) {
                const std::string t = encoding::detail::mail_type(*leaf).type;
                if (t == "application/tlsrpt+gzip" || t == "application/tlsrpt+json") {
                    found = MailAccess::part(leaf);
                    return false;
                }
                return true;
            });
            return found;
        }
    }

    string report::to_json() const {
        using encoding::json;
        vector<json> ps;
        for (auto& p : policies) {
            ps.push_back(detail::rpt_policy_json(p));
        }
        json range = json::object({{string("start-datetime"), json(detail::rpt_time(start))}, {string("end-datetime"), json(detail::rpt_time(end))}});
        json out = json::object({{string("organization-name"), json(organization)},
                                 {string("date-range"), range},
                                 {string("contact-info"), json(contact)},
                                 {string("report-id"), json(id)},
                                 {string("policies"), json::array(ps)}});
        return out.to_string();
    }

    expected<report, io::error> report::from_email(const encoding::email& m) {
        auto part = detail::rpt_find_part(m.body());
        if (!part) {
            return unexpected(detail::rpt_bad("tls-rpt report", "a message without an application/tlsrpt part"));
        }
        auto bytes = part->content();
        return report::parse(bytes.as_span());
    }

    encoding::email report::to_email(string_view from, string_view to) const {
        encoding::email m;
        m.set_from(from);
        m.add_to(to);
        string d = domain();
        m.set_subject(string::concat("Report Domain: ", d, " Submitter: ", organization, " Report-ID: <", id, ">"));
        m.set_header("TLS-Report-Domain", d);
        m.set_header("TLS-Report-Submitter", organization);
        m.set_date(time::now());
        string sender;
        if (auto a = m.from()) {
            sender = a->domain();
        }
        // the file's name (§5.3): characters of the id other than those of a
        // name passed over, so that "!" and "/" never split it
        std::string unique;
        for (char c : id.as_string_view()) {
            if ((c >= '0' && c <= '9') || ((c | 0x20) >= 'a' && (c | 0x20) <= 'z') || c == '-' || c == '_' || c == '.') {
                unique += c;
            }
        }
        std::string name = std::string(sender.as_string_view()) + "!" + std::string(d.as_string_view()) + "!" + std::to_string(start.unix_seconds()) + "!" + std::to_string(end.unix_seconds());
        if (!unique.empty()) {
            name += "!" + unique;
        }
        name += ".json.gz";
        encoding::email::part body(string("multipart/report; report-type=\"tlsrpt\""));
        body.add(encoding::email::part(string("text/plain"), string::concat("This is an aggregate TLS report from ", organization, ".\r\n")));
        auto gz = to_gzip();
        encoding::email::part file(string("application/tlsrpt+gzip"), slice<const byte>(gz));
        file.set_header("Content-Disposition", string::concat("attachment; filename=\"", string(name), "\""));
        body.add(file);
        m.set_body(body);
        return m;
    }

    recorder::recorder()
    : recorder(options()) {
    }

    recorder::recorder(const options& o)
    : _s(make_tracked<detail::RecorderState>()) {
        _s->start = time::now().unix_seconds();
        _s->max_entries = o.max_entries;
        _s->max_bytes = o.max_bytes;
    }

    uint64_t recorder::dropped() const noexcept {
        std::lock_guard<std::mutex> g(_s->lock);
        return _s->dropped;
    }

    namespace {
        // The keyed hash of the parts of a key, each written with its length
        // before it (compose_key), so that two lists of parts hash alike
        // only by a collision of the keyed hash, never by their arithmetic
        struct KeyParts {
            std::string key;

            void add(std::string_view part) {
                sgcl::detail::append_key_part(key, part);
            }

            void add(const optional<ip_address>& ip) {
                add(ip ? std::string_view(ip->to_string().as_string_view()) : std::string_view("-"));
            }

            uint64_t hash() const noexcept {
                return sgcl::detail::hash_bytes(key.data(), key.size());
            }
        };

        // A policy's key: its type, its domain as kept (lowered, its
        // trailing dots off: "Example.COM." is "example.com"), its lines and
        // its patterns
        uint64_t policy_hash(policy_type type, std::string_view domain, const vector<string>& strings, const vector<string>& mx_hosts) {
            KeyParts k;
            const char kind = char(type);   // the type's value: no string made per add (a dropped one costs nothing that stays)
            k.add(std::string_view(&kind, 1));
            k.add(domain);
            k.add(std::to_string(strings.size()));
            for (const auto& x : strings) {
                k.add(x.as_string_view());
            }
            for (const auto& x : mx_hosts) {
                k.add(x.as_string_view());
            }
            return k.hash();
        }

        uint64_t failure_hash(uint32_t policy, const report::failure& f) {
            KeyParts k;
            k.add(std::to_string(policy));
            k.add(f.result.as_string_view());
            k.add(f.sending_mta_ip);
            k.add(f.receiving_mx_hostname.as_string_view());
            k.add(f.receiving_mx_helo.as_string_view());
            k.add(f.receiving_ip);
            k.add(f.additional_information.as_string_view());
            k.add(f.failure_reason_code.as_string_view());
            return k.hash();
        }

        bool same_failure(const report::failure& a, const report::failure& b) noexcept {
            return a.result == b.result && a.sending_mta_ip == b.sending_mta_ip && a.receiving_mx_hostname == b.receiving_mx_hostname
                && a.receiving_mx_helo == b.receiving_mx_helo && a.receiving_ip == b.receiving_ip
                && a.additional_information == b.additional_information && a.failure_reason_code == b.failure_reason_code;
        }

        // The first entry of a hash, or NoEntry
        uint32_t head_of(const map<uint64_t, uint32_t, sgcl::detail::KeyedHash>& heads, uint64_t h) {
            auto it = heads.find(h);
            return it == heads.end() ? detail::NoEntry : it->second;
        }

        // What an entry makes the recorder hold, counted for max_bytes in
        // the blocks the managed heap gives (RULES pitfall 21), once at its
        // insert: a string the slot of the size class that holds its
        // header, characters and terminator (sgcl/core/detail/string_data.h:
        // every four bytes up to 256, then by half again up to a page; past
        // the classes a buffer of whole pages; the empty string nothing); a
        // list of strings its buffer, a word a string with the buffer's
        // header in the size class of buffers that holds them
        // (sgcl/core/detail/maker.h: buffer_classes; past them whole pages),
        // as the copy the entry keeps takes it; the entry its record and its
        // index (a slot of the hash map, the link of its chain). The buffers
        // of the records and of the index grow by doubling, which this does
        // not count (measured: the live managed memory of the kept entries
        // 1.00 times the count with 64 KB policies of short and of long
        // lines, 1.15 times it with entries of a domain alone)
        constexpr size_t BufferHeaderBytes = sizeof(sgcl::detail::ArrayBase);
        constexpr size_t IndexBytes = 32;

        size_t string_bytes(size_t n) noexcept {
            if (n == 0) {
                return 0;
            }
            const size_t bytes = sizeof(sgcl::detail::StringHeader) + n + 1;
            if (bytes <= 256) {
                return (bytes + 3) & ~size_t(3);
            }
            for (size_t i = 0; i < sgcl::detail::StringLargeClasses; ++i) {
                if (bytes <= sgcl::detail::string_large_class(i)) {
                    return sgcl::detail::string_large_class(i);
                }
            }
            return (bytes + BufferHeaderBytes + config::page_size - 1) / config::page_size * config::page_size;
        }

        // The block of a buffer of `n` elements of `size` bytes made at its
        // size (a copy): the smallest class holding them and the header, or
        // past the classes the pages holding both
        size_t buffer_bytes(size_t n, size_t size) noexcept {
            if (n == 0) {
                return 0;
            }
            const size_t bytes = n * size;
            for (const size_t c : sgcl::detail::buffer_classes) {
                if (bytes <= c) {
                    return c + BufferHeaderBytes;
                }
            }
            return (bytes + BufferHeaderBytes + config::page_size - 1) / config::page_size * config::page_size;
        }

        size_t strings_bytes(const vector<string>& v) noexcept {
            size_t b = buffer_bytes(v.size(), sizeof(string));
            for (const auto& x : v) {
                b += string_bytes(x.size());
            }
            return b;
        }

        size_t policy_bytes(size_t domain, const vector<string>& strings, const vector<string>& mx_hosts) noexcept {
            return sizeof(report::policy) + IndexBytes + string_bytes(domain) + strings_bytes(strings) + strings_bytes(mx_hosts);
        }

        size_t failure_bytes(const report::failure& f) noexcept {
            return sizeof(report::failure) + IndexBytes + sizeof(pair<uint32_t, uint32_t>) + string_bytes(f.result.size()) + string_bytes(f.receiving_mx_hostname.size())
                 + string_bytes(f.receiving_mx_helo.size()) + string_bytes(f.additional_information.size()) + string_bytes(f.failure_reason_code.size());
        }

        // Whether an entry of `bytes` is past either bound (a bound of zero is none)
        bool past_bounds(const detail::RecorderState& st, size_t bytes) noexcept {
            return (st.max_entries != 0 && st.entries >= st.max_entries) || (st.max_bytes != 0 && bytes > st.max_bytes - std::min(st.bytes, st.max_bytes));
        }
    }

    void recorder::add(const session& s) const {
        // the keys made before the lock: the index's lookups under it cost
        // no more than a hash and the compares of one chain
        // The domain as the entry keeps it, lowered and its trailing dots
        // off, so "example.com." finds the entry of "Example.COM"
        const std::string domain = net::detail::mail_domain(s.domain.as_string_view());
        const uint64_t ph = policy_hash(s.type, domain, s.policy_strings, s.mx_hosts);
        detail::RecorderState& st = *_s;
        std::lock_guard<std::mutex> g(st.lock);
        ++st.sessions;   // every session, a dropped one too (dropped() tells them)
        uint32_t pi = detail::NoEntry;
        for (uint32_t i = head_of(st.policy_heads, ph); i != detail::NoEntry; i = st.policy_next[i]) {
            const report::policy& q = st.policies[i];
            if (q.type == s.type && q.strings == s.policy_strings && q.mx_hosts == s.mx_hosts && q.domain.as_string_view() == std::string_view(domain)) {
                pi = i;
                break;
            }
        }
        if (pi == detail::NoEntry) {
            const size_t bytes = policy_bytes(domain.size(), s.policy_strings, s.mx_hosts);
            if (past_bounds(st, bytes)) {
                ++st.dropped;   // a policy not kept yet, past a bound: the session counted here alone
                return;
            }
            ++st.entries;
            st.bytes += bytes;
            report::policy q;
            q.type = s.type;
            q.strings = s.policy_strings;
            q.domain = string(domain);
            q.mx_hosts = s.mx_hosts;
            pi = uint32_t(st.policies.size());
            st.policies.push_back(std::move(q));
            auto [it, fresh] = st.policy_heads.try_emplace(ph, pi);
            st.policy_next.push_back(fresh ? detail::NoEntry : it->second);
            if (!fresh) {
                it->second = pi;
            }
        }
        report::policy& p = st.policies[pi];
        if (!s.failure) {
            ++p.successful;
            return;
        }
        ++p.failed;
        report::failure f;
        f.result = tls_rpt::to_string(*s.failure);
        f.sending_mta_ip = s.sending_mta_ip;
        f.receiving_mx_hostname = s.receiving_mx_hostname;
        f.receiving_mx_helo = s.receiving_mx_helo;
        f.receiving_ip = s.receiving_ip;
        f.additional_information = s.additional_information;
        f.failure_reason_code = s.failure_reason_code;
        const uint64_t fh = failure_hash(pi, f);
        for (uint32_t i = head_of(st.failure_heads, fh); i != detail::NoEntry; i = st.failure_next[i]) {
            const auto [owner, at] = st.failure_at[i];
            report::failure& g2 = st.policies[owner].failures[at];
            if (owner == pi && same_failure(g2, f)) {
                ++g2.failed_session_count;
                return;
            }
        }
        const size_t bytes = failure_bytes(f);
        if (past_bounds(st, bytes)) {
            ++st.dropped;   // a failure not kept yet, past a bound: its policy's failed count holds the session
            return;
        }
        ++st.entries;
        st.bytes += bytes;
        f.failed_session_count = 1;
        const uint32_t fi = uint32_t(st.failure_at.size());
        st.failure_at.push_back(pair<uint32_t, uint32_t>(pi, uint32_t(p.failures.size())));
        p.failures.push_back(std::move(f));
        auto [it, fresh] = st.failure_heads.try_emplace(fh, fi);
        st.failure_next.push_back(fresh ? detail::NoEntry : it->second);
        if (!fresh) {
            it->second = fi;
        }
    }

    auto recorder::take(const string& organization, const string& contact) const -> vector<report> {
        vector<report::policy> taken;
        int64_t start = 0;
        int64_t end = time::now().unix_seconds();
        {
            std::lock_guard<std::mutex> g(_s->lock);
            taken = std::move(_s->policies);
            _s->reset();
            start = _s->start;
            _s->start = end;
            _s->sessions = 0;
        }
        vector<report> out;
        sgcl::detail::KeyIndex by_domain;   // a domain's report, found in O(1) past 16 domains (the domains stay in `taken`, unmoved)
        for (auto& p : taken) {
            report* r = nullptr;
            if (const size_t* at = by_domain.find(p.domain.as_string_view())) {
                r = &out[*at];
            }
            if (!r) {
                by_domain.insert(p.domain.as_string_view(), out.size());
                report n;
                n.organization = organization;
                n.contact = contact;
                n.start = time::datetime::from_unix(start, time::zone::utc());
                n.end = time::datetime::from_unix(end, time::zone::utc());
                uint64_t random = 0;
                crypto::random::fill(span<byte>(reinterpret_cast<byte*>(&random), sizeof random));
                char hex[17];
                for (int i = 0; i < 16; ++i) {
                    hex[i] = "0123456789abcdef"[(random >> (60 - 4 * i)) & 15];
                }
                hex[16] = 0;
                n.id = string(std::to_string(start) + "." + hex + "@" + std::string(organization.as_string_view()));
                out.push_back(std::move(n));
                r = &out.back();
            }
            r->policies.push_back(std::move(p));
        }
        return out;
    }

    size_t recorder::size() const noexcept {
        std::lock_guard<std::mutex> g(_s->lock);
        return size_t(_s->sessions);
    }

    void recorder::clear() const noexcept {
        std::lock_guard<std::mutex> g(_s->lock);
        _s->reset();
        _s->sessions = 0;
    }

    namespace detail {
        async::task<expected<record, io::error>> rpt_lookup(string domain, net::dns::options o) {
            // rules-lint: ok short: a domain
            std::string d = mail_domain(domain.as_string_view());
            if (!mail_valid_domain(d, false)) {
                co_return unexpected(net_error(net::errc::invalid_address, "tls-rpt", domain));
            }
            string name = string("_smtp._tls." + d);
            auto txt = co_await net::detail::DnsAccess::mail_txt(string::concat(name, "."), o);   // never by multicast DNS
            if (!txt) {
                auto c = txt.error().code();
                if (c == net::errc::host_not_found || c == net::errc::no_data) {
                    co_return unexpected(net_error(net::errc::no_data, "tls-rpt", name));
                }
                co_return unexpected(txt.error());
            }
            size_t n = 0;
            const string* one = nullptr;
            for (auto& t : *txt) {
                std::string_view v = t.as_string_view();
                if (v.substr(0, 10) == "v=TLSRPTv1" && (v.size() == 10 || v[10] == ';' || mail_wsp(v[10]))) {
                    ++n;
                    one = &t;
                }
            }
            if (n != 1) {
                co_return unexpected(net_error(net::errc::no_data, "tls-rpt", name));   // §3: not exactly one is none
            }
            co_return rpt_record_parse(one->as_string_view());
        }

        async::task<> rpt_receive(function<void(const report&)> on_report, net::http::request req, net::http::response_writer w) {
            if (req.method().as_string_view() != "POST") {
                w.set_header("Allow", "POST");
                w.error(405);
                co_return;
            }
            // rules-lint: ok a content type, one of two: any other ends the request before the body's read
            std::string type = mail_lowered(mail_trim(req.header("Content-Type").as_string_view()));
            size_t semi = type.find(';');
            type = std::string(mail_trim(std::string_view(type).substr(0, semi)));
            if (type != "application/tlsrpt+gzip" && type != "application/tlsrpt+json") {
                w.error(415);
                co_return;
            }
            auto body = co_await io::async_read_all(io::limit_reader(req.body(), MaxReportBytes + 1));
            if (!body || body->size() > MaxReportBytes) {
                w.error(body ? 413 : 400);
                co_return;
            }
            auto r = report::parse(body->as_span());
            if (!r) {
                w.error(400);
                co_return;
            }
            on_report(*r);
            w.set_status(201);
        }
    }
}

namespace sgcl::inline v1::net::tls_rpt {
    string to_string(policy_type t) noexcept {
        switch (t) {
            case policy_type::sts: return string("sts");
            case policy_type::tlsa: return string("tlsa");
            case policy_type::no_policy_found: return string("no-policy-found");
        }
        return string("no-policy-found");
    }

    string to_string(result_type t) noexcept {
        switch (t) {
            case result_type::starttls_not_supported: return string("starttls-not-supported");
            case result_type::certificate_host_mismatch: return string("certificate-host-mismatch");
            case result_type::certificate_expired: return string("certificate-expired");
            case result_type::certificate_not_trusted: return string("certificate-not-trusted");
            case result_type::validation_failure: return string("validation-failure");
            case result_type::tlsa_invalid: return string("tlsa-invalid");
            case result_type::dnssec_invalid: return string("dnssec-invalid");
            case result_type::dane_required: return string("dane-required");
            case result_type::sts_policy_fetch_error: return string("sts-policy-fetch-error");
            case result_type::sts_policy_invalid: return string("sts-policy-invalid");
            case result_type::sts_webpki_invalid: return string("sts-webpki-invalid");
        }
        return string("validation-failure");
    }

    auto record::to_string() const -> string {
        std::string out = "v=TLSRPTv1; rua=";
        for (size_t i = 0; i < rua.size(); ++i) {
            if (i) {
                out += ',';
            }
            out += rua[i].as_string_view();
        }
        return string(out);
    }

    net::http::handler receive(function<void(const report&)> on_report) {
        return net::http::handler([on_report](net::http::request req, net::http::response_writer w) -> async::task<> {
            return detail::rpt_receive(on_report, std::move(req), std::move(w));
        });
    }
}

namespace sgcl::inline v1::net::tls_rpt {
    expected<record, io::error> lookup(const string& domain, const net::dns::options& o) {
        return detail::rpt_lookup(domain, o).wait();
    }

    async::task<expected<record, io::error>> async_lookup(string domain, net::dns::options o) noexcept {
        return detail::rpt_lookup(std::move(domain), std::move(o));
    }
}
