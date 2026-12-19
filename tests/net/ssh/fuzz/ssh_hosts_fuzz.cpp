//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::ssh's known_hosts and authorized_keys on any text. What must hold:
//   - known_hosts read gives a set whose text (to_string) reads again to a
//     set of as many lines that answers check() the same for every key it
//     holds, under the hosts the input's first line names; or it refuses
//     the text (DESIGN 1485: a marked line that does not read, a marker of
//     another name) with invalid_known_hosts naming "known_hosts:N:", N a
//     line of the input, and the same text refused again in the same way;
//   - authorized_keys read finds every key it holds (a cert-authority
//     line's key excepted), and allows() never throws;
//   - allows() answers the line find() gives (DESIGN 1490): let in, its
//     authorization carries that line, one sshd's parser reads, whose
//     limits keep each list within sshd's caps and let through every place
//     the line names (a permitlisten place whose host has an upper-case
//     letter excepted: the requested host is lowercased first, as sshd
//     does, and a host past 255 bytes is let through only by a place
//     without a host or the host "*"); refused, it carries none. Checked
//     over the input's first 64 lines (each allows() is linear in the
//     lines).
#include <sgcl/net/ssh/authorized_keys.h>
#include <sgcl/net/ssh/known_hosts.h>
#include <sgcl/net/error.h>
#include <src/net/ssh/authorized_keys_state.h>

#include <algorithm>
#include <cstdint>
#include <string>

namespace {
    using namespace sgcl;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    std::string_view text(reinterpret_cast<const char*>(data), size);
    auto read = net::ssh::known_hosts::parse(text);   // the input's bytes where they lie (a view since DESIGN 974)
    auto keys = net::ssh::authorized_keys::parse(text);
    size_t at = 0;
    for (int n = 0; n < 64 && at < text.size(); ++n) {
        const size_t nl = text.find('\n', at);
        const std::string_view line = text.substr(at, nl == std::string_view::npos ? std::string_view::npos : nl - at);
        at = nl == std::string_view::npos ? text.size() : nl + 1;
        net::ssh::authorized_keys::entry e;
        if (!net::ssh::detail::read_authorized_line(line, e)) {
            continue;
        }
        const net::ssh::authorization a = keys.allows("user", e.key);
        const auto found = keys.find(e.key);
        if (!a) {
            check(!a.line().has_value());
            continue;
        }
        check(a.line().has_value() && found.has_value());
        check(a.line()->key == found->key && a.line()->options.size() == found->options.size());
        check(net::ssh::detail::line_reads(*a.line()));
        const auto limits = net::ssh::detail::line_limits(*a.line());
        check(limits.open.size() <= 4097 && limits.listen.size() <= 4097 && limits.environment.size() <= 1025);
        for (const auto& p : limits.open) {
            check(net::ssh::detail::open_permitted(limits.open, p.host.as_string_view(), p.port ? p.port : 22));
        }
        for (const auto& p : limits.listen) {
            // the requested host is lowercased before the patterns meet it
            // (sshd, run): a pattern without an upper-case letter matches
            // itself; a host past 255 bytes meets no pattern, only a place
            // without a host or the host "*" at its port lets it through
            const std::string_view host = p.host.as_string_view();
            const uint32_t port = p.port ? p.port : 22;
            const bool permitted = net::ssh::detail::listen_permitted(limits.listen, host, port);
            if (host.size() > 255) {
                bool wild = false;
                for (const auto& q : limits.listen) {
                    wild = wild || ((q.any_host || q.host.as_string_view() == "*") && (q.port == 0 || q.port == port));
                }
                check(permitted == wild);
                continue;
            }
            const bool lower = std::none_of(host.begin(), host.end(), [](char c) { return uint8_t(c - 'A') <= 'Z' - 'A'; });
            if (p.any_host || lower) {
                check(permitted);
            }
        }
        const net::ssh::authorization copy(*a.line());
        check(bool(copy) && copy.line()->key == a.line()->key);
    }
    if (!read) {
        check(read.error().code() == net::errc::invalid_known_hosts);
        std::string_view why = read.error().message().as_string_view();
        const size_t at = why.find("known_hosts:");
        check(at != std::string_view::npos);
        size_t line = 0;
        for (size_t i = at + 12; i < why.size() && why[i] >= '0' && why[i] <= '9'; ++i) {
            line = line * 10 + size_t(why[i] - '0');
        }
        size_t lines = 1;
        for (char c : text) {
            lines += c == '\n';
        }
        check(line >= 1 && line <= lines);
        auto twice = net::ssh::known_hosts::parse(text);
        check(!twice && twice.error().message() == read.error().message());
        return 0;
    }
    const net::ssh::known_hosts& kh = *read;
    auto reread = net::ssh::known_hosts::parse(kh.to_string());
    check(reread.has_value());   // the writer writes only lines that read
    const net::ssh::known_hosts& again = *reread;
    check(again.size() == kh.size());
    std::string_view first = text.substr(0, std::min<size_t>(text.find('\n'), 64));
    // every key of the set, checked under a host of the input and a fixed one
    auto lines = kh.to_string();
    std::string_view lv = lines.as_string_view();
    size_t from = 0;
    while (from < lv.size()) {
        size_t nl = lv.find('\n', from);
        std::string_view line = lv.substr(from, nl - from);
        size_t key_at = line.find(" ssh-") != std::string_view::npos ? line.find(" ssh-") : line.find(" ecdsa-");
        if (key_at != std::string_view::npos) {
            auto k = net::ssh::public_key::parse(line.substr(key_at + 1));
            if (k) {
                for (std::string_view host : {first, std::string_view("example.com:22")}) {
                    auto a = kh.check(host, *k);   // the host a view of the input
                    auto b = again.check(host, *k);
                    check(a.has_value() == b.has_value());
                    if (!a) {
                        check(a.error().code() == b.error().code());
                    }
                }
                (void)keys.allows("user", *k);
                (void)keys.find(*k);
            }
        }
        from = nl == std::string_view::npos ? lv.size() : nl + 1;
    }
    return 0;
}
