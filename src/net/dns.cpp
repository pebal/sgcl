//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/dns.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/dns.h>
#include <sgcl/net/error.h>
#include <sgcl/net/ip.h>
#include <src/net/detail/dns_message.h>
#include <src/net/detail/dnssec.h>
#include <sgcl/async/blocking.h>
#include <src/net/detail/dns_resolver.h>
#include <src/net/detail/sockaddr.h>
#include <src/net/detail/system_resolver.h>
#include <sgcl/encoding/base64.h>

#include <array>
#include <cerrno>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::net {
#if !defined(__APPLE__)
    async::task<expected<vector<ip_address>, io::error>> dns::_co_lookup(string host, async::stop_token stop) noexcept {
        auto r = co_await net::detail::lookup_until(host, stop, time_point());
        if (_local_fallback(host, r)) {
            co_return co_await _co_lookup_ip(host, options(), std::move(stop));
        }
        co_return r;
    }
#endif

    auto dns::_co_reverse_lookup(ip_address address, async::stop_token stop) noexcept -> async::task<expected<vector<string>, io::error>> {
        co_return co_await net::detail::await_job(sgcl::async::spawn_blocking([address, stop]() -> expected<vector<string>, io::error> {
            if (auto e = net::detail::given_up(stop, time_point(), address.to_string())) {
                return io::detail::fail(*e);
            }
            return net::detail::resolve_name(address);
        }), stop, time_point(), address.to_string());
    }

    auto dns::_settings(const options& o) noexcept -> expected<net::detail::DnsSettings, io::error> {
        net::detail::DnsSettings s;
        s.servers.reserve(o.servers.size());
        for (auto& given : o.servers) {
            auto spec = net::detail::dns_server_spec(given.address);
            if (!spec) {
                return net::detail::fail(spec);
            }
            spec->name = given.name;
            for (auto& pin : given.pins) {
                auto bytes = encoding::base64::standard.decode(pin);
                if (!bytes || bytes->size() != 32) {
                    return net::detail::fail(net::detail::system_error(EINVAL, "lookup", pin));
                }
                std::array<uint8_t, 32> digest;
                std::memcpy(digest.data(), bytes->data(), digest.size());   // 32 bytes, the size checked above
                spec->pins.push_back(digest);
            }
            s.servers.push_back(std::move(*spec));
        }
        s.timeout = o.timeout;
        s.attempts = o.attempts;
        s.opportunistic = o.opportunistic;
        s.https_get = o.https_get;
        s.roots_pem = o.roots_pem;
        if (o.dnssec) {
            // the answers validated (src/net/dnssec.cpp): asked with DO and CD, their bytes kept for the validator
            s.validator = o.validator ? net::detail::DnsAccess::validator_state(*o.validator) : net::detail::dnssec_process_validator();
            s.dnssec_ok = true;
            s.checking_disabled = true;
            s.keep = true;
        }
        return s;
    }

    auto dns::_reverse_name(const ip_address& address) noexcept -> string {
        ip_address a = address.unmap();
        auto b = a.bytes();
        std::string s;
        if (a.is_v4()) {
            for (int i = 15; i >= 12; --i) {
                s += std::to_string(unsigned(b[size_t(i)]));
                s += '.';
            }
            s += "in-addr.arpa.";
        } else {
            static constexpr char hex[] = "0123456789abcdef";
            for (int i = 15; i >= 0; --i) {
                s += hex[b[size_t(i)] & 0xF];
                s += '.';
                s += hex[b[size_t(i)] >> 4];
                s += '.';
            }
            s += "ip6.arpa.";
        }
        return string(std::string_view(s));
    }

    auto dns::_srv_name(std::string_view service, std::string_view proto, const string& name) noexcept -> string {
        if (service.empty() && proto.empty()) {
            return name;
        }
        std::string s;
        s.reserve(service.size() + proto.size() + name.size() + 4);
        s += '_';
        s += service;
        s += "._";
        s += proto;
        s += '.';
        s += name.as_string_view();
        return string(std::string_view(s));
    }

    auto dns::_co_lookup_mx(string name, options o, async::stop_token stop) noexcept -> async::task<expected<vector<mx>, io::error>> {
        auto settings = _settings(o);
        if (!settings) {
            co_return net::detail::fail(settings);
        }
        auto a = co_await net::detail::dns_lookup(name, net::detail::dns_type::mx, false, std::move(*settings), std::move(stop));
        if (a.status != net::detail::DnsStatus::ok) {
            co_return net::detail::fail(net::detail::dns_error(a, name));
        }
        vector<mx> out;
        out.reserve(a.records.size());
        for (auto& r : a.records) {
            out.push_back(mx{r.name, r.first});
        }
        net::detail::dns_order_mx(out);
        co_return out;
    }

    auto dns::_co_lookup_srv(string name, options o, async::stop_token stop) noexcept -> async::task<expected<vector<srv>, io::error>> {
        auto settings = _settings(o);
        if (!settings) {
            co_return net::detail::fail(settings);
        }
        auto a = co_await net::detail::dns_lookup(name, net::detail::dns_type::srv, false, std::move(*settings), std::move(stop));
        if (a.status != net::detail::DnsStatus::ok) {
            co_return net::detail::fail(net::detail::dns_error(a, name));
        }
        vector<srv> out;
        out.reserve(a.records.size());
        for (auto& r : a.records) {
            out.push_back(srv{r.name, r.third, r.first, r.second});
        }
        net::detail::dns_order_srv(out);
        co_return out;
    }

    auto dns::_co_lookup_texts(string name, uint16_t type, options o, async::stop_token stop,
                                                                             bool multicast, time_point deadline) noexcept -> async::task<expected<vector<string>, io::error>> {
        auto settings = _settings(o);
        if (!settings) {
            co_return net::detail::fail(settings);
        }
        settings->multicast = multicast;
        settings->deadline = deadline;
        auto a = co_await net::detail::dns_lookup(name, type, false, std::move(*settings), std::move(stop));
        if (a.status != net::detail::DnsStatus::ok) {
            co_return net::detail::fail(net::detail::dns_error(a, name));
        }
        vector<string> out;
        out.reserve(a.records.size());
        for (auto& r : a.records) {
            out.push_back(type == net::detail::dns_type::txt ? r.text : r.name);   // NS's host, PTR's name
        }
        co_return out;
    }

    auto dns::_co_lookup_ip(string host, options o, async::stop_token stop) noexcept -> async::task<expected<vector<ip_address>, io::error>> {
        if (auto a = net::detail::IpText::parse(net::detail::IpText::view(host))) {
            vector<ip_address> one;
            one.push_back(*a);
            co_return one;
        }
        auto settings = _settings(o);
        if (!settings) {
            co_return net::detail::fail(settings);
        }
        auto six = sgcl::async::spawn(net::detail::dns_lookup(host, net::detail::dns_type::aaaa, false, *settings, stop));
        auto four = co_await net::detail::dns_lookup(host, net::detail::dns_type::a, false, std::move(*settings), stop);
        auto v6 = co_await six;
        vector<ip_address> out;
        for (auto* answer : {&four, &v6}) {
            if (answer->status != net::detail::DnsStatus::ok) {
                continue;
            }
            for (auto& r : answer->records) {
                if (r.address_size == 4) {
                    out.push_back(ip_address::v4(r.address[0], r.address[1], r.address[2], r.address[3]));
                } else if (r.address_size == 16) {
                    array<uint8_t, 16> b;
                    std::memcpy(b.data(), r.address, 16);
                    out.push_back(ip_address::v6(b));
                }
            }
        }
        if (!out.empty()) {
            co_return out;
        }
        const auto& worse = (four.status == net::detail::DnsStatus::nodata || four.status == net::detail::DnsStatus::ok) ? v6 : four;
        if (worse.status == net::detail::DnsStatus::nodata || worse.status == net::detail::DnsStatus::ok) {
            co_return net::detail::fail(net::detail::net_error(errc::host_not_found, "lookup", host));
        }
        co_return net::detail::fail(net::detail::dns_error(worse, host));
    }

    auto dns::_svcb_of(uint16_t priority, const string& target, const net::detail::DnsName& owner, const uint8_t* p, size_t n) noexcept -> svcb {
        namespace key = net::detail::dns_svc_key;
        svcb out;
        out.priority = priority;
        out.target = target.as_string_view() == "." ? net::detail::dns_name_string(owner) : target;
        auto bytes = [](const uint8_t* v, size_t n) {
            return vector<byte>(reinterpret_cast<const byte*>(v), reinterpret_cast<const byte*>(v) + n);
        };
        net::detail::dns_svc_params_each(p, n, [&](uint16_t k, const uint8_t* v, size_t n) {
            switch (k) {
                case key::mandatory:
                    out.mandatory.reserve(n / 2);
                    for (size_t i = 0; i < n; i += 2) {
                        out.mandatory.push_back(net::detail::dns_u16(v + i));
                    }
                    break;
                case key::alpn:
                    for (size_t i = 0; i < n; i += size_t(v[i]) + 1) {
                        out.alpn.push_back(string(std::string_view(reinterpret_cast<const char*>(v + i + 1), v[i])));
                    }
                    break;
                case key::no_default_alpn:
                    out.no_default_alpn = true;
                    break;
                case key::port:
                    out.port = net::detail::dns_u16(v);
                    break;
                case key::ipv4hint:
                    out.ipv4_hints.reserve(n / 4);
                    for (size_t i = 0; i < n; i += 4) {
                        out.ipv4_hints.push_back(ip_address::v4(v[i], v[i + 1], v[i + 2], v[i + 3]));
                    }
                    break;
                case key::ipv6hint:
                    out.ipv6_hints.reserve(n / 16);
                    for (size_t i = 0; i < n; i += 16) {
                        array<uint8_t, 16> a;
                        std::memcpy(a.data(), v + i, 16);
                        out.ipv6_hints.push_back(ip_address::v6(a));
                    }
                    break;
                case key::ech:
                    out.ech = bytes(v, n);
                    break;
                case key::dohpath:
                    out.dohpath = string(std::string_view(reinterpret_cast<const char*>(v), n));
                    break;
                default:
                    out.params.push_back(svc_param{k, bytes(v, n)});
            }
        });
        return out;
    }

    auto dns::_co_lookup_svcb(string name, uint16_t type, options o, async::stop_token stop) noexcept -> async::task<expected<vector<svcb>, io::error>> {
        auto settings = _settings(o);
        if (!settings) {
            co_return net::detail::fail(settings);
        }
        string current = name;
        for (int aliases = 0;; ++aliases) {
            auto a = co_await net::detail::dns_lookup(current, type, false, *settings, stop);
            if (a.status == net::detail::DnsStatus::nodata && aliases > 0) {
                vector<svcb> one;   // the alias's target has no records: the target itself (§2.4.2)
                svcb s;
                s.target = current;
                one.push_back(std::move(s));
                co_return one;
            }
            if (a.status != net::detail::DnsStatus::ok) {
                co_return net::detail::fail(net::detail::dns_error(a, name));
            }
            const net::detail::DnsRecordData* alias = nullptr;
            for (auto& r : a.records) {
                if (r.first == 0) {
                    alias = &r;
                    break;
                }
            }
            if (alias) {
                if (alias->name.as_string_view() == ".") {   // the service is not offered (§2.4.2)
                    co_return net::detail::fail(net::detail::net_error(errc::no_data, "lookup", name));
                }
                if (aliases == net::detail::DnsMaxHops) {
                    co_return net::detail::fail(net::detail::net_error(errc::server_misbehaving, "lookup", name));
                }
                current = alias->name;
                continue;
            }
            vector<svcb> out;
            out.reserve(a.records.size());
            for (auto& r : a.records) {
                out.push_back(_svcb_of(r.first, r.name, a.end, reinterpret_cast<const uint8_t*>(r.text.data()), r.text.size()));
            }
            net::detail::dns_order_svcb(out);
            co_return out;
        }
    }

    auto dns::_co_lookup_cname(string name, options o, async::stop_token stop) noexcept -> async::task<expected<string, io::error>> {
        auto settings = _settings(o);
        if (!settings) {
            co_return net::detail::fail(settings);
        }
        auto a = co_await net::detail::dns_lookup(name, net::detail::dns_type::a, true, std::move(*settings), std::move(stop));
        if (a.status != net::detail::DnsStatus::ok) {
            co_return net::detail::fail(net::detail::dns_error(a, name));
        }
        co_return net::detail::dns_name_string(a.end);
    }
}

namespace sgcl::inline v1::net {
    auto dns::lookup(string_view host) noexcept -> expected<vector<ip_address>, io::error> {
        return _block_lookup(host);
    }

    auto dns::async_lookup(const string& host, async::stop_token stop) noexcept -> async::task<expected<vector<ip_address>, io::error>> {
        return _co_lookup(host, stop);
    }

    auto dns::lookup(const string& host, const options& o) -> expected<vector<ip_address>, io::error> {
        return _co_lookup_ip(host, o, async::stop_token()).wait();
    }

    auto dns::async_lookup(const string& host, const options& o, async::stop_token stop) noexcept -> async::task<expected<vector<ip_address>, io::error>> {
        return _co_lookup_ip(host, o, std::move(stop));
    }

    auto dns::reverse_lookup(const ip_address& address) noexcept -> expected<vector<string>, io::error> {
        return _block_reverse_lookup(address);
    }

    auto dns::async_reverse_lookup(const ip_address& address, async::stop_token stop) noexcept -> async::task<expected<vector<string>, io::error>> {
        return _co_reverse_lookup(address, stop);
    }

    namespace {
        // The address the system's form refuses too (resolve_name): none
        // (an empty ip_address, whose bytes would read as "::"), or a zone
        // that names no interface; net::errc::invalid_address, before any
        // query
        optional<io::error> reverse_refused(const ip_address& address) {
            if (!address.is_valid() || (address.has_zone() && net::detail::scope_of(address) == 0)) {
                return net::detail::net_error(errc::invalid_address, "lookup", address.to_string());
            }
            return nullopt;
        }

        async::task<expected<vector<string>, io::error>> refused_texts(io::error e) noexcept {
            co_return unexpected(std::move(e));
        }
    }

    auto dns::reverse_lookup(const ip_address& address, const options& o) -> expected<vector<string>, io::error> {
        if (auto e = reverse_refused(address)) {
            return unexpected(std::move(*e));
        }
        return _co_lookup_texts(_reverse_name(address), net::detail::dns_type::ptr, o, async::stop_token()).wait();
    }

    auto dns::async_reverse_lookup(const ip_address& address, const options& o, async::stop_token stop) noexcept -> async::task<expected<vector<string>, io::error>> {
        if (auto e = reverse_refused(address)) {
            return refused_texts(std::move(*e));
        }
        return _co_lookup_texts(_reverse_name(address), net::detail::dns_type::ptr, o, std::move(stop));
    }

    auto dns::lookup_mx(const string& name) -> expected<vector<mx>, io::error> {
        return _co_lookup_mx(name, options(), async::stop_token()).wait();
    }

    auto dns::lookup_mx(const string& name, const options& o) -> expected<vector<mx>, io::error> {
        return _co_lookup_mx(name, o, async::stop_token()).wait();
    }

    auto dns::async_lookup_mx(const string& name, async::stop_token stop) noexcept -> async::task<expected<vector<mx>, io::error>> {
        return _co_lookup_mx(name, options(), std::move(stop));
    }

    auto dns::async_lookup_mx(const string& name, const options& o, async::stop_token stop) noexcept -> async::task<expected<vector<mx>, io::error>> {
        return _co_lookup_mx(name, o, std::move(stop));
    }

    auto dns::lookup_txt(const string& name) -> expected<vector<string>, io::error> {
        return _co_lookup_texts(name, detail::dns_type::txt, options(), async::stop_token()).wait();
    }

    auto dns::lookup_txt(const string& name, const options& o) -> expected<vector<string>, io::error> {
        return _co_lookup_texts(name, detail::dns_type::txt, o, async::stop_token()).wait();
    }

    auto dns::async_lookup_txt(const string& name, async::stop_token stop) noexcept -> async::task<expected<vector<string>, io::error>> {
        return _co_lookup_texts(name, detail::dns_type::txt, options(), std::move(stop));
    }

    auto dns::async_lookup_txt(const string& name, const options& o, async::stop_token stop) noexcept -> async::task<expected<vector<string>, io::error>> {
        return _co_lookup_texts(name, detail::dns_type::txt, o, std::move(stop));
    }

    auto dns::lookup_srv(string_view service, string_view proto, const string& name) -> expected<vector<srv>, io::error> {
        return _co_lookup_srv(_srv_name(service, proto, name), options(), async::stop_token()).wait();
    }

    auto dns::lookup_srv(string_view service, string_view proto, const string& name, const options& o) -> expected<vector<srv>, io::error> {
        return _co_lookup_srv(_srv_name(service, proto, name), o, async::stop_token()).wait();
    }

    auto dns::async_lookup_srv(string_view service, string_view proto, const string& name, async::stop_token stop) noexcept -> async::task<expected<vector<srv>, io::error>> {
        return _co_lookup_srv(_srv_name(service, proto, name), options(), std::move(stop));
    }

    auto dns::async_lookup_srv(string_view service, string_view proto, const string& name, const options& o, async::stop_token stop) noexcept -> async::task<expected<vector<srv>, io::error>> {
        return _co_lookup_srv(_srv_name(service, proto, name), o, std::move(stop));
    }

    auto dns::lookup_ns(const string& name) -> expected<vector<string>, io::error> {
        return _co_lookup_texts(name, detail::dns_type::ns, options(), async::stop_token()).wait();
    }

    auto dns::lookup_ns(const string& name, const options& o) -> expected<vector<string>, io::error> {
        return _co_lookup_texts(name, detail::dns_type::ns, o, async::stop_token()).wait();
    }

    auto dns::async_lookup_ns(const string& name, async::stop_token stop) noexcept -> async::task<expected<vector<string>, io::error>> {
        return _co_lookup_texts(name, detail::dns_type::ns, options(), std::move(stop));
    }

    auto dns::async_lookup_ns(const string& name, const options& o, async::stop_token stop) noexcept -> async::task<expected<vector<string>, io::error>> {
        return _co_lookup_texts(name, detail::dns_type::ns, o, std::move(stop));
    }

    auto dns::lookup_cname(const string& name) -> expected<string, io::error> {
        return _co_lookup_cname(name, options(), async::stop_token()).wait();
    }

    auto dns::lookup_cname(const string& name, const options& o) -> expected<string, io::error> {
        return _co_lookup_cname(name, o, async::stop_token()).wait();
    }

    auto dns::async_lookup_cname(const string& name, async::stop_token stop) noexcept -> async::task<expected<string, io::error>> {
        return _co_lookup_cname(name, options(), std::move(stop));
    }

    auto dns::async_lookup_cname(const string& name, const options& o, async::stop_token stop) noexcept -> async::task<expected<string, io::error>> {
        return _co_lookup_cname(name, o, std::move(stop));
    }

    auto dns::lookup_https(const string& name) -> expected<vector<svcb>, io::error> {
        return _co_lookup_svcb(name, net::detail::dns_type::https, options(), async::stop_token()).wait();
    }

    auto dns::lookup_https(const string& name, const options& o) -> expected<vector<svcb>, io::error> {
        return _co_lookup_svcb(name, net::detail::dns_type::https, o, async::stop_token()).wait();
    }

    auto dns::async_lookup_https(const string& name, async::stop_token stop) noexcept -> async::task<expected<vector<svcb>, io::error>> {
        return _co_lookup_svcb(name, net::detail::dns_type::https, options(), std::move(stop));
    }

    auto dns::async_lookup_https(const string& name, const options& o, async::stop_token stop) noexcept -> async::task<expected<vector<svcb>, io::error>> {
        return _co_lookup_svcb(name, net::detail::dns_type::https, o, std::move(stop));
    }

    auto dns::lookup_svcb(const string& name) -> expected<vector<svcb>, io::error> {
        return _co_lookup_svcb(name, net::detail::dns_type::svcb, options(), async::stop_token()).wait();
    }

    auto dns::lookup_svcb(const string& name, const options& o) -> expected<vector<svcb>, io::error> {
        return _co_lookup_svcb(name, net::detail::dns_type::svcb, o, async::stop_token()).wait();
    }

    auto dns::async_lookup_svcb(const string& name, async::stop_token stop) noexcept -> async::task<expected<vector<svcb>, io::error>> {
        return _co_lookup_svcb(name, net::detail::dns_type::svcb, options(), std::move(stop));
    }

    auto dns::async_lookup_svcb(const string& name, const options& o, async::stop_token stop) noexcept -> async::task<expected<vector<svcb>, io::error>> {
        return _co_lookup_svcb(name, net::detail::dns_type::svcb, o, std::move(stop));
    }

#if (defined(__APPLE__))
    auto dns::_co_lookup(const string& host, async::stop_token stop) noexcept -> async::task<expected<vector<ip_address>, io::error>> {
        return net::detail::lookup_until(host, std::move(stop), time_point());
    }
#endif

    auto dns::_block_reverse_lookup(const ip_address& address) noexcept -> expected<vector<string>, io::error> {
        return net::detail::resolve_name(address);
    }
}
