//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/mdns.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/async/select.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/error.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/dns.h>
#include <sgcl/net/error.h>
#include <sgcl/net/interface.h>
#include <sgcl/net/ip.h>
#include <src/net/detail/dns_message.h>
#include <src/net/detail/mdns_engine.h>
#include <src/net/detail/mdns_message.h>

#include <sgcl/net/mdns.h>
#include <src/net/mdns_state.h>
#include <src/net/detail/run_hostname.h>   // the host name the run gives (DESIGN 1461)
#include <cstring>
#include <mutex>
#include <unistd.h>

#include <algorithm>
#include <cassert>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::net {
    namespace dns_sd {
        auto txt_record::keys() const noexcept -> vector<string> {
            vector<string> out;
            out.reserve(_entries.size());
            for (auto& e : _entries) {
                out.push_back(string(detail::mdns_txt_key(e.as_string_view())));
            }
            return out;
        }

        void txt_record::_set(std::string_view key, string entry) {
            if (!detail::mdns_txt_key_valid(key)) {
                throw invalid_argument("sgcl::net::dns_sd::txt_record: a key is printable ASCII without '=', at least one character");
            }
            if (entry.size() > 255) {
                throw invalid_argument("sgcl::net::dns_sd::txt_record: an entry is at most 255 bytes");
            }
            size_t i = _find(key);
            if (i == npos) {
                _entries.push_back(std::move(entry));
            } else {
                _entries[i] = std::move(entry);
            }
        }
    }

    namespace detail {
        std::string mdns_machine_label() {
            char buf[256] = {};
            if (detail::run_hostname(buf, sizeof(buf) - 1) != 0 || buf[0] == 0) {
                return "sgcl";
            }
            std::string label;
            for (char* p = buf; *p && *p != '.'; ++p) {
                char c = *p;
                label += (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' ? c : '-';
            }
            if (label.empty()) {
                label = "sgcl";
            }
            if (label.size() > DnsMaxLabel) {
                label.resize(DnsMaxLabel);
            }
            return label;
        }
    }

    auto mdns::responder::host_name() const -> string {
        auto& st = _get();
        detail::DnsName n;
        {
            std::lock_guard lock(st.engine->m);   // the name copied under it, the string made after it (RULES 3.8, DESIGN 684)
            n = st.host->name();
        }
        return detail::dns_name_string(n);
    }

    auto mdns::responder::services() const -> vector<dns_sd::service> {
        auto& st = _get();
        std::lock_guard lock(st.m);
        vector<dns_sd::service> out;
        for (size_t i = 0; i < st.services.size(); ++i) {
            dns_sd::service s = st.published[i];
            std::string label;
            {
                std::lock_guard elock(st.engine->m);   // the label copied under it (plain), the string made after it (RULES 3.8, DESIGN 684)
                label = st.services[i]->label;
            }
            s.name = string(std::string_view(label));
            out.push_back(std::move(s));
        }
        return out;
    }

    auto mdns::responder::_get() const -> detail::ResponderState& {
        return *io::detail::held(_s, "net::mdns::responder");
    }

    async::task<expected<mdns::responder, io::error>> mdns::responder::_co_start(options o) noexcept {
        auto e = detail::mdns_start(detail::mdns_settings(o.interfaces, o.ipv4, o.ipv6));
        if (!e) {
            co_return detail::fail(io::error(e.error().code(), "mdns", string()));
        }
        tracked_ptr<detail::ResponderState> st = make_tracked<detail::ResponderState>();
        st->engine = *e;
        tracked_ptr<detail::MdnsEntry> h = make_tracked<detail::MdnsEntry>();
        h->host = true;
        // rules-lint: ok the program's host label, held for the call it awaits
        std::string label = o.host.empty() ? detail::mdns_machine_label() : std::string(o.host.as_string_view());
        if (label.size() > 6 && label.ends_with(".local")) {
            label.resize(label.size() - 6);
        } else if (label.size() > 7 && label.ends_with(".local.")) {
            label.resize(label.size() - 7);
        }
        if (!detail::mdns_label_ok(label) || label.find('.') != std::string::npos) {
            detail::mdns_stop(**e);
            st->closed = true;
            co_return detail::fail(detail::mdns_error(EINVAL, "mdns", o.host));
        }
        h->base = label;
        h->label = label;
        detail::dns_name_from_text("local.", h->domain);
        st->host = h;
        detail::mdns_add_entry(*e, h);
        optional<bool> ok = co_await h->settled.receive();
        if (!ok || !*ok) {
            detail::mdns_stop(**e);
            st->closed = true;
            co_return detail::fail(io::error(io::errc::closed, "mdns", string()));
        }
        co_return responder(st);
    }

    auto mdns::responder::_co_publish(tracked_ptr<detail::ResponderState> st, dns_sd::service s) noexcept -> async::task<expected<string, io::error>> {
        tracked_ptr<detail::MdnsEntry> en = make_tracked<detail::MdnsEntry>();
        detail::DnsName type, domain, instance;
        if (!detail::mdns_type_name(s.type, s.domain, type, domain) || !detail::mdns_instance_name(s.name, type, instance)) {
            co_return detail::fail(detail::mdns_error(EINVAL, "publish", s.name + "." + s.type));
        }
        en->base = std::string(s.name.as_string_view());
        en->label = en->base;
        en->type = type;
        en->domain = domain;
        en->port = s.port;
        {
            std::lock_guard lock(st->engine->m);
            en->target = st->host->name();
        }
        if (!s.host.empty()) {
            std::string h(s.host.as_string_view());
            if (h.back() != '.') {
                h += '.';
            }
            if (!detail::dns_name_from_text(h, en->target)) {
                co_return detail::fail(detail::mdns_error(EINVAL, "publish", s.host));
            }
        }
        // rules-lint: ok the program's entries, held for the call it awaits
        std::vector<std::string> entries;
        for (auto& e : s.txt.entries()) {
            entries.emplace_back(e.as_string_view());
        }
        en->txt = detail::mdns_txt_rdata(entries);
        for (auto& sub : s.subtypes) {
            detail::DnsName n;
            if (sub.size() < 2 || sub.as_string_view()[0] != '_' || !detail::mdns_name({sub.as_string_view(), "_sub"}, type, n)) {
                co_return detail::fail(detail::mdns_error(EINVAL, "publish", sub));
            }
            en->subtypes.push_back(n);
        }
        {
            std::lock_guard lock(st->m);
            if (st->closed) {
                co_return detail::fail(io::error(io::errc::closed, "publish", s.name));
            }
            st->services.push_back(en);
            st->published.push_back(s);
        }
        detail::mdns_add_entry(st->engine, en);
        optional<bool> ok = co_await en->settled.receive();
        if (!ok || !*ok) {
            co_return detail::fail(io::error(io::errc::closed, "publish", s.name));
        }
        std::string label;
        {
            std::lock_guard lock(st->engine->m);   // the label copied under it (plain), the string made after it (RULES 3.8, DESIGN 684)
            label = en->label;
        }
        co_return string(std::string_view(label));
    }

    auto mdns::responder::_co_remove(tracked_ptr<detail::ResponderState> st, string name, string type) noexcept -> async::task<bool> {
        detail::DnsName t, d;
        tracked_ptr<detail::MdnsEntry> found;
        {
            std::lock_guard lock(st->m);
            for (size_t i = 0; i < st->services.size(); ++i) {
                bool match;
                {
                    std::lock_guard elock(st->engine->m);
                    match = st->services[i]->label == name.as_string_view() && detail::mdns_type_name(type, st->published[i].domain, t, d) && t == st->services[i]->type;
                }
                if (match) {
                    found = st->services[i];
                    st->services.erase(st->services.begin() + ptrdiff_t(i));
                    st->published.erase(st->published.begin() + ptrdiff_t(i));
                    break;
                }
            }
        }
        if (!found) {
            co_return false;
        }
        co_await detail::mdns_withdraw(st->engine, found);
        co_return true;
    }

    auto mdns::responder::_co_close(tracked_ptr<detail::ResponderState> st) noexcept -> async::task<void> {
        vector<tracked_ptr<detail::MdnsEntry>> all;
        {
            std::lock_guard lock(st->m);
            if (st->closed) {
                co_return;
            }
            st->closed = true;
            all = st->services;
            all.push_back(st->host);
            st->services.clear();
            st->published.clear();
        }
        for (auto& en : all) {
            co_await detail::mdns_withdraw(st->engine, en);
        }
        detail::mdns_stop(*st->engine);
    }

    namespace dns_sd {
        void browser::close() const {
            io::detail::held(_s, "net::dns_sd::browser")->close();
        }

        auto browser::_co_next(tracked_ptr<detail::BrowserState> s, async::stop_token stop) noexcept -> async::task<expected<event, io::error>> {
            for (;;) {
                if (s->inbox->is_closed()) {
                    co_return detail::fail(io::error(io::errc::closed, "browse", detail::dns_name_string(s->browsed)));   // what was not taken, dropped
                }
                while (auto ch = s->inbox->pop()) {
                    if (ch->record.type != detail::dns_type::ptr || !(ch->record.name == s->browsed)) {
                        continue;
                    }
                    detail::DnsName target;
                    if (!detail::mdns_rdata_name(ch->record.rdata, 0, target) || target.is_root()) {
                        continue;
                    }
                    event ev;
                    ev.added = ch->added;
                    ev.interface_index = ch->interface_index;
                    if (detail::mdns_first_label(s->browsed) == "_services") {
                        // the types themselves: "_http._tcp" as the name
                        detail::DnsName dom = detail::mdns_parent(detail::mdns_parent(target));
                        std::string t(detail::dns_name_string(target).as_string_view());
                        std::string d(detail::dns_name_string(dom).as_string_view());
                        if (t.size() > d.size()) {
                            t.resize(t.size() - d.size() - 1);
                        }
                        ev.name = string(std::string_view(t));
                        ev.type = "_services._dns-sd._udp";
                        ev.domain = string(std::string_view(d));
                        co_return ev;
                    }
                    ev.name = string(detail::mdns_first_label(target));
                    detail::DnsName rest = detail::mdns_parent(target);
                    detail::DnsName dom = detail::mdns_parent(detail::mdns_parent(rest));
                    std::string t(detail::dns_name_string(rest).as_string_view());
                    std::string d(detail::dns_name_string(dom).as_string_view());
                    if (t.size() > d.size()) {
                        t.resize(t.size() - d.size() - 1);
                    }
                    ev.type = string(std::string_view(t));
                    ev.domain = string(std::string_view(d));
                    ev.interface_index = ch->interface_index;
                    co_return ev;
                }
                if (s->inbox->is_closed()) {
                    co_return detail::fail(io::error(io::errc::closed, "browse", detail::dns_name_string(s->browsed)));
                }
                optional<bool> v;
                bool stopped = false;
                if (stop.stop_possible()) {
                    co_await sgcl::async::select(s->inbox->ready.on_receive([&](optional<bool> x) { v = x; }), stop.on_stop([&] { stopped = true; }));
                } else {
                    v = co_await s->inbox->ready.receive();
                }
                if (stopped) {
                    co_return detail::fail(detail::system_error(ECANCELED, "browse", detail::dns_name_string(s->browsed)));
                }
            }
        }

        expected<browser, io::error> browse(string_view type, const mdns::options& o) noexcept {
            detail::DnsName t, d;
            std::string_view v = type;
            size_t sub = v.find("._sub.");
            if (sub != std::string_view::npos) {
                // a subtype (RFC 6763 §7.1): "_printer._sub._http._tcp"
                detail::DnsName base;
                if (!detail::mdns_type_name(v.substr(sub + 6), std::string_view(), base, d) || sub < 2 || v[0] != '_'
                    || !detail::mdns_name({v.substr(0, sub), "_sub"}, base, t)) {
                    return detail::fail(detail::mdns_error(EINVAL, "browse", string(type)));
                }
            } else if (!detail::mdns_type_name(type, std::string_view(), t, d)) {
                if (!(type == "_services._dns-sd._udp" || type == "_services._dns-sd._udp.")) {
                    return detail::fail(detail::mdns_error(EINVAL, "browse", string(type)));
                }
                detail::dns_name_from_text("_services._dns-sd._udp.local.", t);
            }
            // noexcept: the engine's tasks started (mdns_start's async::go,
            // the first browse of its settings) and woken quietly, queued
            // for the workers' next start where they cannot start (DESIGN
            // 1130)
            async::detail::QuietWakes quiet;
            auto e = detail::mdns_acquire(detail::mdns_settings(o.interfaces, o.ipv4, o.ipv6));
            if (!e) {
                return detail::fail(io::error(e.error().code(), "browse", string(type)));
            }
            tracked_ptr<detail::BrowserState> st = make_tracked<detail::BrowserState>();
            st->engine = *e;
            st->browsed = t;
            std::vector<detail::MdnsAsk> questions;
            questions.push_back(detail::MdnsAsk{t, detail::dns_type::ptr});
            st->inbox = detail::mdns_subscribe(**e, questions, true);
            for (auto& c : detail::mdns_cached(**e, t, detail::dns_type::ptr)) {
                detail::MdnsChange ch;
                ch.added = true;
                ch.record = c.r;
                ch.interface_index = c.interface_index;
                st->inbox->push(std::move(ch));
            }
            return detail::BrowserAccess::make(st);
        }
    }
}

namespace sgcl::inline v1::net {
    namespace dns_sd {
        txt_record::txt_record(std::initializer_list<pair<string, string>> pairs) {
            for (auto& [key, value] : pairs) {
                set(key, value);
            }
        }

        auto txt_record::get(string_view key) const noexcept -> optional<string> {
            size_t i = _find(key);
            if (i == npos) {
                return nullopt;
            }
            std::string_view e = _entries[i].as_string_view();
            size_t eq = e.find('=');
            if (eq == std::string_view::npos) {
                return nullopt;
            }
            return string(e.substr(eq + 1));
        }

        bool txt_record::remove(string_view key) noexcept {
            size_t i = _find(key);
            if (i == npos) {
                return false;
            }
            _entries.erase(_entries.begin() + ptrdiff_t(i));
            return true;
        }

        size_t txt_record::_find(std::string_view key) const noexcept {
            for (size_t i = 0; i < _entries.size(); ++i) {
                if (detail::mdns_txt_key_equal(detail::mdns_txt_key(_entries[i].as_string_view()), key)) {
                    return i;
                }
            }
            return npos;
        }
    }

    namespace detail {
        void TxtAccess::assign(dns_sd::txt_record& t, const std::vector<std::string>& entries) noexcept {
            t._entries.clear();
            for (auto& e : entries) {
                t._entries.push_back(string(std::string_view(e)));
            }
        }

        bool mdns_type_name(std::string_view type, std::string_view domain, DnsName& type_out, DnsName& domain_out) noexcept {
            std::string d = domain.empty() ? std::string("local.") : std::string(domain);
            if (d.back() != '.') {
                d += '.';
            }
            if (!dns_name_from_text(d, domain_out)) {
                return false;
            }
            std::string_view t = type;
            if (!t.empty() && t.back() == '.') {
                t.remove_suffix(1);
            }
            size_t dot = t.find('.');
            if (dot == std::string_view::npos) {
                return false;
            }
            std::string_view app = t.substr(0, dot), proto = t.substr(dot + 1);
            if (size_t second = proto.find('.'); second != std::string_view::npos) {
                // the type with its domain: "_http._tcp.local."
                std::string rest(proto.substr(second + 1));
                rest += '.';
                proto = proto.substr(0, second);
                if (!dns_name_from_text(rest, domain_out)) {
                    return false;
                }
            }
            if (app.size() < 2 || app.size() > 16 || app[0] != '_' || (proto != "_tcp" && proto != "_udp")) {
                return false;
            }
            for (char c : app.substr(1)) {
                if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-')) {
                    return false;
                }
            }
            return mdns_name({app, proto}, domain_out, type_out);
        }

        MdnsSettings mdns_settings(const vector<network_interface>& interfaces, bool v4, bool v6) {
            MdnsSettings s;
            for (auto& i : interfaces) {
                s.interfaces.push_back(i);
            }
            s.v4 = v4;
            s.v6 = v6;
            return s;
        }
    }

    auto mdns::_co_lookup(string host, options o, async::stop_token stop) noexcept -> async::task<expected<vector<ip_address>, io::error>> {
        // rules-lint: ok the program's host, held for the call it awaits
        std::string h(host.as_string_view());
        if (!h.empty() && h.back() == '.') {
            h.pop_back();
        }
        if (!h.ends_with(".local")) {
            h += ".local";
        }
        h += '.';
        detail::DnsName name;
        if (host.empty() || !detail::dns_name_from_text(h, name)) {
            co_return detail::fail(detail::net_error(errc::host_not_found, "lookup", host));
        }
        auto e = detail::mdns_acquire(detail::mdns_settings(o.interfaces, o.ipv4, o.ipv6));
        if (!e) {
            co_return detail::fail(io::error(e.error().code(), "lookup", host));
        }
        // rules-lint: ok the program's questions, held for the call it awaits
        std::vector<detail::MdnsAsk> questions;
        questions.push_back(detail::MdnsAsk{name, detail::dns_type::a});
        questions.push_back(detail::MdnsAsk{name, detail::dns_type::aaaa});
        duration wait = o.timeout > duration::zero() ? o.timeout : detail::MdnsLookupTime;
        auto got = co_await detail::mdns_query(*e, questions, o.unicast_response, sgcl::clock::now() + wait,
                                               [](const std::vector<detail::MdnsCached>& c) { return !c.empty(); }, stop);
        detail::mdns_release(*e);
        if (stop.stop_requested()) {
            co_return detail::fail(detail::system_error(ECANCELED, "lookup", host));
        }
        vector<ip_address> out;
        for (auto& c : got) {
            ip_address a;
            auto& rd = c.r.rdata;
            if (c.r.type == detail::dns_type::a && rd.size() == 4) {
                a = ip_address::v4(uint8_t(rd[0]), uint8_t(rd[1]), uint8_t(rd[2]), uint8_t(rd[3]));
            } else if (c.r.type == detail::dns_type::aaaa && rd.size() == 16) {
                array<uint8_t, 16> b;
                std::memcpy(b.data(), rd.data(), 16);
                a = ip_address::v6(b);
                if (a.is_link_local() && c.interface_index) {
                    if (auto ifi = detail::interface_at(c.interface_index)) {
                        a = a.with_zone(ifi->name);
                    }
                }
            } else {
                continue;
            }
            bool dup = false;
            for (auto& x : out) {
                dup = dup || x == a;
            }
            if (!dup) {
                out.push_back(a);
            }
        }
        std::stable_partition(out.begin(), out.end(), [](const ip_address& a) { return a.is_v4(); });
        if (out.empty()) {
            co_return detail::fail(detail::net_error(errc::host_not_found, "lookup", host));
        }
        co_return out;
    }

    namespace detail {
        async::task<expected<dns_sd::service, io::error>> dns_sd_resolve(string name, string type, mdns::options o, async::stop_token stop) noexcept {
            DnsName t, d, instance;
            string what = name + "." + type;
            if (!mdns_type_name(type, string(), t, d) || !mdns_instance_name(name, t, instance)) {
                // the type with its domain ("_http._tcp.local.")
                co_return fail(mdns_error(EINVAL, "resolve", what));
            }
            auto e = mdns_acquire(mdns_settings(o.interfaces, o.ipv4, o.ipv6));
            if (!e) {
                co_return fail(io::error(e.error().code(), "resolve", what));
            }
            duration wait = o.timeout > duration::zero() ? o.timeout : MdnsLookupTime;
            time_point deadline = sgcl::clock::now() + wait;
            // rules-lint: ok the program's questions, held for the call it awaits
            std::vector<MdnsAsk> questions;
            questions.push_back(MdnsAsk{instance, dns_type::srv});
            questions.push_back(MdnsAsk{instance, dns_type::txt});
            auto both = [](const std::vector<MdnsCached>& c) {
                bool srv = false, txt = false;
                for (auto& x : c) {
                    srv = srv || x.r.type == dns_type::srv;
                    txt = txt || x.r.type == dns_type::txt;
                }
                return srv && txt;
            };
            // rules-lint: ok answers gathered within the query's time; the waits end at the query's deadline (mdns options' timeout, 2 s when zero;
            // sgcl/net/mdns.h)
            auto got = co_await mdns_query(*e, questions, o.unicast_response, deadline, both, stop);
            dns_sd::service out;
            out.name = name;
            out.type = type;
            out.domain = dns_name_string(d);
            DnsName host;
            bool have_srv = false;
            for (auto& c : got) {
                if (c.r.type == dns_type::srv && !have_srv) {
                    DnsRecordData rd;
                    if (mdns_record_data(c.r, rd) && mdns_rdata_name(c.r.rdata, 6, host)) {
                        out.port = rd.third;
                        out.host = rd.name;
                        out.interface_index = c.interface_index;
                        have_srv = true;
                    }
                } else if (c.r.type == dns_type::txt) {
                    std::vector<std::string> strings;
                    if (mdns_txt_strings(c.r.rdata, strings)) {
                        TxtAccess::assign(out.txt, mdns_txt_entries(strings));
                    }
                }
            }
            if (!have_srv) {
                mdns_release(*e);
                if (stop.stop_requested()) {
                    co_return fail(system_error(ECANCELED, "resolve", what));
                }
                co_return fail(net_error(errc::host_not_found, "resolve", what));
            }
            // rules-lint: ok the program's questions, held for the call it awaits
            std::vector<MdnsAsk> addr;
            addr.push_back(MdnsAsk{host, dns_type::a});
            addr.push_back(MdnsAsk{host, dns_type::aaaa});
            auto addresses = co_await mdns_query(*e, addr, false, std::max(deadline, sgcl::clock::now() + std::chrono::milliseconds(500)),
                                                 [](const std::vector<MdnsCached>& c) { return !c.empty(); }, stop);
            mdns_release(*e);
            for (auto& c : addresses) {
                ip_address a;
                auto& rd = c.r.rdata;
                if (c.r.type == dns_type::a && rd.size() == 4) {
                    a = ip_address::v4(uint8_t(rd[0]), uint8_t(rd[1]), uint8_t(rd[2]), uint8_t(rd[3]));
                } else if (c.r.type == dns_type::aaaa && rd.size() == 16) {
                    array<uint8_t, 16> b;
                    std::memcpy(b.data(), rd.data(), 16);
                    a = ip_address::v6(b);
                    if (a.is_link_local() && c.interface_index) {
                        if (auto ifi = interface_at(c.interface_index)) {
                            a = a.with_zone(ifi->name);
                        }
                    }
                } else {
                    continue;
                }
                bool dup = false;
                for (auto& x : out.addresses) {
                    dup = dup || x == a;
                }
                if (!dup) {
                    out.addresses.push_back(a);
                }
            }
            std::stable_partition(out.addresses.begin(), out.addresses.end(), [](const ip_address& a) { return a.is_v4(); });
            co_return out;
        }

        async::task<expected<vector<string>, io::error>> dns_sd_types(mdns::options o, async::stop_token stop) noexcept {
            DnsName services;
            DnsName local;
            dns_name_from_text("local.", local);
            mdns_name({"_services", "_dns-sd", "_udp"}, local, services);
            auto e = mdns_acquire(mdns_settings(o.interfaces, o.ipv4, o.ipv6));
            if (!e) {
                co_return fail(io::error(e.error().code(), "types", string()));
            }
            duration wait = o.timeout > duration::zero() ? o.timeout : MdnsLookupTime;
            // rules-lint: ok the program's questions, held for the call it awaits
            std::vector<MdnsAsk> questions;
            questions.push_back(MdnsAsk{services, dns_type::ptr});
            auto got = co_await mdns_query(*e, questions, o.unicast_response, sgcl::clock::now() + wait,
                                           [](const std::vector<MdnsCached>&) { return false; }, stop);
            mdns_release(*e);
            if (stop.stop_requested()) {
                co_return fail(system_error(ECANCELED, "types", string()));
            }
            vector<string> out;
            for (auto& c : got) {
                DnsName target;
                if (c.r.type != dns_type::ptr || !mdns_rdata_name(c.r.rdata, 0, target)) {
                    continue;
                }
                std::string t(dns_name_string(target).as_string_view());
                if (t.size() > 7 && t.ends_with(".local.")) {
                    t.resize(t.size() - 7);
                }
                string s{std::string_view(t)};
                bool dup = false;
                for (auto& x : out) {
                    dup = dup || x == s;
                }
                if (!dup) {
                    out.push_back(s);
                }
            }
            std::sort(out.begin(), out.end());
            co_return out;
        }

        async::task<expected<mdns::responder, io::error>> dns_sd_publish(dns_sd::service s, mdns::options o) noexcept {
            auto r = co_await mdns::responder::async_start(o);
            if (!r) {
                co_return fail(r);
            }
            auto name = co_await r->async_publish(s);
            if (!name) {
                co_await r->async_close();
                co_return fail(name);
            }
            co_return *r;
        }
    }
}

namespace sgcl::inline v1::net {
    auto mdns::lookup(const string& host) -> expected<vector<ip_address>, io::error> {
        return _co_lookup(host, options(), async::stop_token()).wait();
    }

    auto mdns::lookup(const string& host, const options& o) -> expected<vector<ip_address>, io::error> {
        return _co_lookup(host, o, async::stop_token()).wait();
    }

    auto mdns::async_lookup(const string& host, async::stop_token stop) noexcept -> async::task<expected<vector<ip_address>, io::error>> {
        return _co_lookup(host, options(), std::move(stop));
    }

    auto mdns::async_lookup(const string& host, const options& o, async::stop_token stop) noexcept -> async::task<expected<vector<ip_address>, io::error>> {
        return _co_lookup(host, o, std::move(stop));
    }

    expected<mdns::responder, io::error> mdns::responder::start() {
        return _co_start(options()).wait();
    }

    expected<mdns::responder, io::error> mdns::responder::start(const options& o) {
        return _co_start(o).wait();
    }

    async::task<expected<mdns::responder, io::error>> mdns::responder::async_start() noexcept {
        return _co_start(options());
    }

    async::task<expected<mdns::responder, io::error>> mdns::responder::async_start(const options& o) noexcept {
        return _co_start(o);
    }

    auto mdns::responder::publish(const dns_sd::service& s) const -> expected<string, io::error> {
        return async_publish(s).wait();
    }

    auto mdns::responder::async_publish(const dns_sd::service& s) const -> async::task<expected<string, io::error>> {
        return _co_publish(io::detail::held(_s, "net::mdns::responder"), s);
    }

    auto mdns::responder::async_remove(const string& name, const string& type) const -> async::task<bool> {
        return _co_remove(io::detail::held(_s, "net::mdns::responder"), name, type);
    }

    auto mdns::responder::async_close() const -> async::task<void> {
        return _co_close(io::detail::held(_s, "net::mdns::responder"));
    }

    namespace dns_sd {
        auto browser::next() const -> expected<event, io::error> {
            return async_next().wait();
        }

        auto browser::async_next(async::stop_token stop) const -> async::task<expected<event, io::error>> {
            return _co_next(io::detail::held(_s, "net::dns_sd::browser"), std::move(stop));
        }
    }
}

namespace sgcl::inline v1::net {
    namespace dns_sd {
        expected<service, io::error> resolve(const string& name, const string& type, const mdns::options& o) {
            return detail::dns_sd_resolve(name, type, o, async::stop_token()).wait();
        }

        async::task<expected<service, io::error>> async_resolve(const string& name, const string& type, const mdns::options& o, async::stop_token stop) noexcept {
            return detail::dns_sd_resolve(name, type, o, std::move(stop));
        }

        expected<vector<string>, io::error> types(const mdns::options& o) {
            return detail::dns_sd_types(o, async::stop_token()).wait();
        }

        async::task<expected<vector<string>, io::error>> async_types(const mdns::options& o, async::stop_token stop) noexcept {
            return detail::dns_sd_types(o, std::move(stop));
        }

        expected<mdns::responder, io::error> publish(const service& s, const mdns::options& o) {
            return detail::dns_sd_publish(s, o).wait();
        }

        async::task<expected<mdns::responder, io::error>> async_publish(const service& s, const mdns::options& o) noexcept {
            return detail::dns_sd_publish(s, o);
        }
    }
}
