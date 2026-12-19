//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::ssh::config (ssh_config(5)) on any text, read from libFuzzer's own
// buffer, its end the input's; the first line names the hosts resolved
// ("a b root@c"), the rest is the configuration. What must hold: every
// Host pattern answers a name of up to MaxPatternName bytes alike by the
// backtracking and by its parts matched in place (fix-ssh-pattern); the
// reader and config::parse agree; a refusal is invalid_ssh_config and
// names the line; resolve answers a host (or refuses it with
// invalid_ssh_config: a host name or user past 1025 bytes, an expansion
// past its room, DESIGN 604) with a port of 1..65535, a host_name of at
// most 1025 bytes, every IdentityFile within 4096 bytes and the
// ProxyCommand within 16384, the hops of ProxyJump never empty,
// value() of every keyword taken its first value; a hop of ProxyJump is
// parsed by the client's reader without a fault. An input with Include is
// passed over: it reads the files it names (no file of the machine is read
// by the harness). Built with libFuzzer (tests/fuzz/run.sh
// tests/net/ssh/fuzz/ssh_config_fuzz.cpp) or replayed by the library's own
// driver (tests/fuzz/driver.cpp).
#include <sgcl/net/ssh/client.h>
#include <src/net/ssh/client_state.h>
#include <sgcl/net/ssh/config.h>

#include <cctype>
#include <cstdint>
#include <string>
#include <string_view>

namespace {
    using namespace sgcl;
    namespace ssh = sgcl::net::ssh;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    std::string_view all(reinterpret_cast<const char*>(data), size);
    for (size_t i = 0; i + 7 <= size; ++i) {
        if ((data[i] | 0x20) == 'i' && (data[i + 1] | 0x20) == 'n' && (data[i + 2] | 0x20) == 'c' && (data[i + 3] | 0x20) == 'l' && (data[i + 4] | 0x20) == 'u' &&
            (data[i + 5] | 0x20) == 'd' && (data[i + 6] | 0x20) == 'e') {
            return 0;
        }
    }
    size_t nl = all.find('\n');
    std::string_view hosts = nl == std::string_view::npos ? all : all.substr(0, nl);
    std::string_view text = nl == std::string_view::npos ? std::string_view() : all.substr(nl + 1);
    auto direct = ssh::detail::parse_config(text, "f", 0);   // the detail entry and the public one, both on the input's bytes where they lie
    auto c = ssh::config::parse(text, "f");
    check(bool(direct) == bool(c));
    if (!c) {
        check(c.error().code() == net::errc::invalid_ssh_config);
        check(c.error().message().as_string_view().find("f:") != std::string_view::npos);
        return 0;
    }
    size_t at = 0;
    int resolved = 0;
    while (at < hosts.size() && resolved < 8) {
        while (at < hosts.size() && hosts[at] == ' ') {
            ++at;
        }
        size_t e = hosts.find(' ', at);
        if (e == std::string_view::npos) {
            e = hosts.size();
        }
        std::string_view name = hosts.substr(at, e - at);
        at = e;
        if (name.empty()) {
            continue;
        }
        // every Host pattern against the name: the backtracking (with its
        // share) and the parts matched in place agree (fix-ssh-pattern), for
        // the names the library matches (list_match takes no longer one:
        // past MaxPatternName only "*" matches, nothing of it read)
        for (auto& entry : *direct) {
            if (name.size() > ssh::detail::MaxPatternName) {
                break;
            }
            if (entry->kind != ssh::detail::ConfigEntry::host) {
                continue;
            }
            for (auto& word : entry->args) {
                std::string_view pattern = word.as_string_view();
                if (!pattern.empty() && pattern[0] == '!') {
                    pattern.remove_prefix(1);
                }
                for (bool fold : {false, true}) {
                    check(ssh::detail::glob_match(name, pattern, fold) == ssh::detail::glob_match_linear(name, pattern, fold));
                }
            }
        }
        ++resolved;
        auto got = c->resolve(name);
        if (!got) {
            check(got.error().code() == net::errc::invalid_ssh_config);
            continue;
        }
        const ssh::host_config& h = *got;
        check(h.port >= 1);
        for (auto& f : h.identity_files) {
            check(f.size() <= ssh::detail::MaxExpandedPath);
        }
        check(h.proxy_command.size() <= ssh::detail::MaxExpandedCommand);
        std::string_view bare = name.substr(name.rfind('@') == std::string_view::npos ? 0 : name.rfind('@') + 1);
        check(h.host == bare);
        // no host name past MaxPatternName: resolve refuses it with its error (DESIGN 604)
        check(h.host_name.size() <= ssh::detail::MaxPatternName);
        for (auto& hop : h.proxy_jump) {
            check(!hop.empty());
            (void)ssh::detail::parse_hop(hop.as_string_view());
        }
        for (auto& v : h.values) {
            auto got = h.value(v.first);
            check(got && *got == v.second);
        }
        (void)h.value("port");
    }
    return 0;
}
