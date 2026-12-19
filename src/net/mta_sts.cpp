//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/mta_sts.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/root_ptr.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/io/functions.h>
#include <sgcl/io/stream.h>
#include <sgcl/net/dns.h>
#include <sgcl/net/error.h>
#include <sgcl/net/http/client.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/response_writer.h>
#include <sgcl/net/http/server.h>
#include <sgcl/net/mta_sts.h>
#include <sgcl/net/tls/error.h>
#include <sgcl/time/datetime.h>
#include <src/net/detail/dns_resolver.h>
#include <src/net/detail/mail_auth.h>
#include <src/net/mta_sts_state.h>
#include <src/net/detail/url_text.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::net::mta_sts {
    bool policy::matches(string_view mx_host) const noexcept {
        std::string_view h = mx_host;
        while (!h.empty() && h.back() == '.') {
            h.remove_suffix(1);
        }
        if (h.empty()) {
            return false;
        }
        for (auto& m : mx) {
            std::string_view p = m.as_string_view();
            while (!p.empty() && p.back() == '.') {
                p.remove_suffix(1);
            }
            if (p.size() > 2 && p[0] == '*' && p[1] == '.') {
                std::string_view rest = p.substr(1);   // ".example.net"
                if (h.size() > rest.size() && net::detail::mail_iequal(h.substr(h.size() - rest.size()), rest)) {
                    std::string_view label = h.substr(0, h.size() - rest.size());
                    if (label.find('.') == std::string_view::npos) {
                        return true;
                    }
                }
            } else if (net::detail::mail_iequal(h, p)) {
                return true;
            }
        }
        return false;
    }

    namespace detail {
        bool sts_ext_name(std::string_view n) noexcept {
            if (n.empty() || n.size() > 32 || !sts_alnum(n[0])) {
                return false;
            }
            for (char c : n) {
                if (!(sts_alnum(c) || c == '_' || c == '-' || c == '.')) {
                    return false;
                }
            }
            return true;
        }

        expected<record, io::error> sts_record_parse(std::string_view s) {
            if (s.substr(0, 7) != "v=STSv1") {
                return unexpected(sts_bad("mta-sts record", "not an STSv1 record"));
            }
            size_t at = 7;
            record r;
            bool has_id = false;
            while (at < s.size()) {
                while (at < s.size() && mail_wsp(s[at])) {
                    ++at;
                }
                if (at >= s.size()) {
                    break;
                }
                if (s[at] != ';') {
                    return unexpected(sts_bad("mta-sts record", "a field not separated by ';'"));
                }
                ++at;
                while (at < s.size() && mail_wsp(s[at])) {
                    ++at;
                }
                if (at >= s.size()) {
                    break;   // the ";" after the last field
                }
                size_t end = at;
                while (end < s.size() && s[end] != ';' && !mail_wsp(s[end])) {
                    ++end;
                }
                std::string_view field = s.substr(at, end - at);
                at = end;
                size_t eq = field.find('=');
                if (eq == std::string_view::npos || eq == 0 || eq + 1 == field.size()) {
                    return unexpected(sts_bad("mta-sts record", "a field that is no name=value"));
                }
                std::string_view name = field.substr(0, eq), value = field.substr(eq + 1);
                if (name == "id") {
                    if (has_id) {
                        continue;   // the first id is the record's
                    }
                    if (value.size() > 32) {
                        return unexpected(sts_bad("mta-sts record", "an id longer than 32 characters"));
                    }
                    for (char c : value) {
                        if (!sts_alnum(c)) {
                            return unexpected(sts_bad("mta-sts record", "an id of other characters than letters and digits"));
                        }
                    }
                    r.id = string(value);
                    has_id = true;
                    continue;
                }
                if (!sts_ext_name(name)) {
                    return unexpected(sts_bad("mta-sts record", "a field of a malformed name"));
                }
                for (char c : value) {
                    if (uint8_t(c) < 0x21 || uint8_t(c) > 0x7E || c == '=') {
                        return unexpected(sts_bad("mta-sts record", "a field of a malformed value"));
                    }
                }
            }
            if (!has_id) {
                return unexpected(sts_bad("mta-sts record", "no id"));
            }
            return r;
        }

        bool sts_pattern(std::string_view p) noexcept {
            if (p.size() > 2 && p[0] == '*' && p[1] == '.') {
                p.remove_prefix(2);
            }
            while (!p.empty() && p.back() == '.') {
                p.remove_suffix(1);
            }
            if (!mail_valid_domain(p, false)) {
                return false;
            }
            for (char c : p) {
                if (!(sts_alnum(c) || c == '-' || c == '.' || c == '_')) {
                    return false;
                }
            }
            return true;
        }

        expected<policy, io::error> sts_policy_parse(std::string_view s) {
            policy p;
            bool version = false, mode = false, max_age = false;
            size_t at = 0;
            while (at < s.size()) {
                size_t eol = s.find('\n', at);
                std::string_view line = s.substr(at, eol == std::string_view::npos ? std::string_view::npos : eol - at);
                at = eol == std::string_view::npos ? s.size() : eol + 1;
                if (!line.empty() && line.back() == '\r') {
                    line.remove_suffix(1);
                }
                while (!line.empty() && mail_wsp(line.back())) {
                    line.remove_suffix(1);
                }
                if (line.empty()) {
                    continue;
                }
                size_t colon = line.find(':');
                if (colon == std::string_view::npos || colon == 0) {
                    return unexpected(sts_bad("mta-sts policy", "a line that is no field"));
                }
                std::string_view name = line.substr(0, colon);
                std::string_view value = line.substr(colon + 1);
                while (!value.empty() && mail_wsp(value.front())) {
                    value.remove_prefix(1);
                }
                if (name == "version") {
                    if (!version) {
                        if (value != "STSv1") {
                            return unexpected(sts_bad("mta-sts policy", "a version other than STSv1"));
                        }
                        version = true;
                    }
                } else if (name == "mode") {
                    if (!mode) {
                        if (value == "enforce") {
                            p.mode = mta_sts::mode::enforce;
                        } else if (value == "testing") {
                            p.mode = mta_sts::mode::testing;
                        } else if (value == "none") {
                            p.mode = mta_sts::mode::none;
                        } else {
                            return unexpected(sts_bad("mta-sts policy", "a mode other than enforce, testing, none"));
                        }
                        mode = true;
                    }
                } else if (name == "max_age") {
                    if (!max_age) {
                        if (value.empty() || value.size() > 10) {
                            return unexpected(sts_bad("mta-sts policy", "a max_age that is no number of up to 10 digits"));
                        }
                        int64_t n = 0;
                        for (char c : value) {
                            if (c < '0' || c > '9') {
                                return unexpected(sts_bad("mta-sts policy", "a max_age that is no number of up to 10 digits"));
                            }
                            n = n * 10 + (c - '0');
                        }
                        if (n > MaxAgeSeconds) {
                            return unexpected(sts_bad("mta-sts policy", "a max_age past 31557600"));
                        }
                        p.max_age = std::chrono::seconds(n);
                        max_age = true;
                    }
                } else if (name == "mx") {
                    if (!sts_pattern(value)) {
                        return unexpected(sts_bad("mta-sts policy", "an mx that is no domain pattern"));
                    }
                    p.mx.push_back(string(value));
                } else if (!sts_ext_name(name)) {
                    return unexpected(sts_bad("mta-sts policy", "a field of a malformed name"));
                }
            }
            if (!version || !mode || !max_age) {
                return unexpected(sts_bad("mta-sts policy", !version ? "no version" : !mode ? "no mode" : "no max_age"));
            }
            if (p.mx.empty() && p.mode != mta_sts::mode::none) {
                return unexpected(sts_bad("mta-sts policy", "no mx"));
            }
            return p;
        }

        const tracked_ptr<StsCacheState>& process_sts_cache() {
            static const root_ptr<StsCacheState>* cache = new root_ptr<StsCacheState>(make_tracked<StsCacheState>(1024));
            return cache->ptr();
        }

        // rules-lint: ok short: a domain
        async::task<StsRecordLookup> sts_lookup_record(std::string domain, net::dns::options o) {
            StsRecordLookup out;
            string name = string("_mta-sts." + domain + ".");
            auto txt = co_await DnsAccess::mail_txt(name, o);   // never by multicast DNS: the domain is another party's
            if (!txt) {
                auto c = txt.error().code();
                out.dns_failed = !(c == net::errc::host_not_found || c == net::errc::no_data);
                out.error = c == net::errc::host_not_found ? net_error(net::errc::no_data, "mta-sts", string("_mta-sts." + domain)) : txt.error();
                co_return out;
            }
            size_t n = 0;
            const string* one = nullptr;
            for (auto& t : *txt) {
                std::string_view v = t.as_string_view();
                if (v.substr(0, 7) == "v=STSv1" && (v.size() == 7 || v[7] == ';' || mail_wsp(v[7]))) {
                    ++n;
                    one = &t;
                }
            }
            if (n != 1) {
                out.error = net_error(net::errc::no_data, "mta-sts", string("_mta-sts." + domain));
                co_return out;
            }
            auto r = sts_record_parse(one->as_string_view());
            if (!r) {
                out.invalid = true;
                out.error = r.error();
                co_return out;
            }
            out.found = std::move(*r);
            co_return out;
        }

        // rules-lint: ok short: a domain
        async::task<StsFetch> sts_fetch(std::string domain, net::http::client http, duration timeout) {
            StsFetch out;
            http.follow_redirects = false;
            if (timeout > duration::zero()) {
                http.timeout = timeout;
            }
            string url = string("https://mta-sts." + domain + "/.well-known/mta-sts.txt");
            auto res = co_await http.async_get(url);
            if (!res) {
                out.failure = net::tls::certificate_reason(res.error()) ? StsFailure::webpki : StsFailure::fetch_error;
                out.error = res.error();
                co_return out;
            }
            if (res->status() != 200) {
                res->close();
                out.failure = StsFailure::fetch_error;
                out.error = net_error(net::errc::http_status, "mta-sts", string::concat(net::detail::url_in_message(url), " ", string(std::string_view(std::to_string(res->status())))));
                co_return out;
            }
            // the media type text/plain, its parameters (charset) allowed;
            // the server's field read in a scope that ends before the body's read
            bool text_plain;
            {
                std::string type = mail_lowered(mail_trim(res->header("Content-Type").as_string_view()));
                text_plain = type.substr(0, 10) == "text/plain" && (type.size() == 10 || type[10] == ';' || mail_wsp(type[10]));
            }
            if (!text_plain) {
                res->close();
                out.failure = StsFailure::invalid;
                out.error = sts_bad("mta-sts policy", "a policy not served as text/plain");
                co_return out;
            }
            auto body = co_await io::async_read_all(io::limit_reader(res->body(), MaxPolicyBytes + 1));
            if (!body) {
                res->close();
                out.failure = StsFailure::fetch_error;
                out.error = body.error();
                co_return out;
            }
            if (body->size() > MaxPolicyBytes) {
                res->close();
                out.failure = StsFailure::fetch_error;
                out.error = net_error(net::errc::body_too_large, "mta-sts", net::detail::url_in_message(url));
                co_return out;
            }
            auto p = sts_policy_parse(std::string_view(reinterpret_cast<const char*>(body->data()), body->size()));
            if (!p) {
                out.failure = StsFailure::invalid;
                out.error = p.error();
                co_return out;
            }
            p->domain = string(domain);
            p->fetched = time::now();
            out.found = std::move(*p);
            co_return out;
        }

        async::task<expected<policy, io::error>> sts_lookup(string domain, options o) {
            // rules-lint: ok short: a domain
            std::string d = sts_domain(domain.as_string_view());
            if (d.empty()) {
                co_return unexpected(net_error(net::errc::invalid_address, "mta-sts", domain));
            }
            auto rec = co_await sts_lookup_record(d, o.dns);
            if (!rec.found) {
                co_return unexpected(rec.error);
            }
            auto f = co_await sts_fetch(d, o.http, o.timeout);
            if (!f.found) {
                co_return unexpected(f.error);
            }
            f.found->id = rec.found->id;
            co_return std::move(*f.found);
        }

        // rules-lint: ok short: a domain
        async::task<StsApplied> sts_apply(tracked_ptr<StsCacheState> c, std::string domain, net::dns::options dns, net::http::client http, duration timeout) {
            StsApplied out;
            const int64_t now = time::now().unix_seconds();
            optional<policy> kept = c->find(domain, now);
            auto rec = co_await sts_lookup_record(domain, dns);
            if (!rec.found) {
                // no live record: the policy kept applies while it has not expired
                if (rec.invalid) {
                    out.failure = StsFailure::invalid;
                }
                out.found = std::move(kept);
                co_return out;
            }
            if (kept && kept->id == rec.found->id) {
                out.found = std::move(kept);
                co_return out;
            }
            auto f = co_await sts_fetch(domain, std::move(http), timeout);
            if (!f.found) {
                out.failure = f.failure;
                out.found = std::move(kept);
                co_return out;
            }
            f.found->id = rec.found->id;
            c->put(*f.found, now);
            out.found = std::move(f.found);
            co_return out;
        }
    }

    cache::cache(size_t capacity) noexcept
    : _s(make_tracked<detail::StsCacheState>(capacity)) {
    }

    auto cache::find(string_view domain) const -> optional<policy> {
        return _s->find(net::detail::mail_domain(domain), time::now().unix_seconds());
    }

    void cache::insert(const policy& p) const {
        std::string d = detail::sts_domain(p.domain.as_string_view());
        if (d.empty()) {
            return;
        }
        policy q = p;
        q.domain = string(d);
        _s->put(q, time::now().unix_seconds());
    }

    void cache::erase(string_view domain) const {
        _s->erase(net::detail::mail_domain(domain));
    }

    auto cache::policies() const -> vector<policy> {
        return _s->all(time::now().unix_seconds());
    }

    size_t cache::size() const noexcept {
        return _s->size(time::now().unix_seconds());
    }

    size_t cache::capacity() const noexcept {
        return _s->capacity;
    }

    void cache::clear() const noexcept {
        _s->clear();
    }

    auto cache::_co_get(tracked_ptr<detail::StsCacheState> s, string domain, options o) noexcept -> async::task<expected<optional<policy>, io::error>> {
        // rules-lint: ok short: a domain
        std::string d = detail::sts_domain(domain.as_string_view());
        if (d.empty()) {
            co_return unexpected(net::detail::net_error(net::errc::invalid_address, "mta-sts", domain));
        }
        auto a = co_await detail::sts_apply(std::move(s), d, std::move(o.dns), std::move(o.http), o.timeout);
        co_return std::move(a.found);
    }

    net::http::handler serve(const policy& p) {
        string text = p.to_string();
        return net::http::handler([text](net::http::request req, net::http::response_writer w) {
            if (req.url().path().as_string_view() != "/.well-known/mta-sts.txt") {
                w.error(404);
                return;
            }
            string m = req.method();
            if (m.as_string_view() != "GET" && m.as_string_view() != "HEAD") {
                w.set_header("Allow", "GET, HEAD");
                w.error(405);
                return;
            }
            w.set_header("Content-Type", "text/plain");
            w.set_header("Cache-Control", "max-age=300");
            w.write(text);
        });
    }
}

namespace sgcl::inline v1::net::mta_sts {
    string to_string(mode m) noexcept {
        switch (m) {
            case mode::none: return string("none");
            case mode::testing: return string("testing");
            case mode::enforce: return string("enforce");
        }
        return string("none");
    }

    auto record::to_string() const -> string {
        return string::concat("v=STSv1; id=", id, ";");
    }

    auto policy::to_string() const -> string {
        std::string out = "version: STSv1\r\nmode: ";
        out += mta_sts::to_string(mode).as_string_view();
        out += "\r\n";
        for (auto& m : mx) {
            out += "mx: ";
            out += m.as_string_view();
            out += "\r\n";
        }
        out += "max_age: " + std::to_string(max_age.milliseconds() / 1000) + "\r\n";
        return string(out);
    }

    namespace detail {
        std::string sts_domain(std::string_view d) {
            std::string out = mail_domain(d);
            return mail_valid_domain(out, false) ? out : std::string();
        }
    }
}

namespace sgcl::inline v1::net::mta_sts {
    expected<policy, io::error> lookup(const string& domain, const options& o) {
        return detail::sts_lookup(domain, o).wait();
    }

    async::task<expected<policy, io::error>> async_lookup(string domain, options o) noexcept {
        return detail::sts_lookup(std::move(domain), std::move(o));
    }
}
