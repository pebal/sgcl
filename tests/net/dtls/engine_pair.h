//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// Two DTLS engines (src/net/tls/detail/dtls.h) joined by a network of the
// test's own, without sockets or real time: each datagram either side
// writes goes to the other unless the network's rule drops, duplicates or
// holds it back; the time is the test's. The server's first datagrams go
// through first_datagram (stateless, its cookie checked by a jar of the
// test's), as a listener sends them.
#include <tests/net/dtls/dtls_test.h>
#include <src/net/tls/detail/dtls.h>
#include <src/net/tls_state.h>

#include <deque>
#include <functional>
#include <memory>
#include <vector>

namespace dtls_test {
    namespace td = sgcl::net::tls::detail;
    using Datagram = std::vector<uint8_t>;

    // The test's cookies: the info behind a fixed tag, any peer
    struct Jar {
        static size_t make(void*, const uint8_t* info, size_t n, uint8_t* out) {
            out[0] = 0xC0;
            out[1] = 0x0C;
            std::copy(info, info + n, out + 2);
            return n + 2;
        }

        static td::CookieCheck check(void*, const uint8_t* c, size_t n, uint8_t* info, size_t& size) {
            if (n < 2 || c[0] != 0xC0 || c[1] != 0x0C || n - 2 > 64) {
                return td::CookieCheck::invalid;
            }
            size = n - 2;
            std::copy(c + 2, c + n, info);
            return td::CookieCheck::taken;
        }
    };

    inline td::ClientSettings client_settings(const tls::config& c, sgcl::vector<sgcl::tracked_ptr<const void>>& keep) {
        td::ClientSettings s = td::client_settings(c);
        td::identities_of(c.identities, s.identities, keep);
        s.dtls = true;
        s.compatibility_mode = false;
        return s;
    }

    inline td::ServerSettings server_settings(const tls::config& c, sgcl::vector<sgcl::tracked_ptr<const void>>& keep) {
        td::ServerSetup setup = td::server_setup(c);
        for (auto& k : setup.keep) {
            keep.push_back(k);
        }
        td::ServerSettings s = setup.settings;
        s.dtls = true;
        s.tls13 = c.max_version >= tls::version::tls13;
        s.cookies.make = &Jar::make;
        s.cookies.check = &Jar::check;
        return s;
    }

    // What the network does to a datagram: 0 drops it, 1 delivers it, 2 delivers it twice, 3 holds it back until
    // the next datagram of that side has gone (reordering)
    using Rule = std::function<int(bool from_client, size_t index, const Datagram& d)>;

    struct Pair {
        sgcl::vector<sgcl::tracked_ptr<const void>> keep;
        td::ClientSettings cs;
        td::ServerSettings ss;
        td::DtlsParams params;
        sgcl::optional<td::DtlsEngine> client;   // the engines hold managed values: in the test's frame, never on the heap
        sgcl::optional<td::DtlsEngine> server;
        int64_t now = 1000000000;
        size_t sent_by_client = 0, sent_by_server = 0;
        size_t stateless_replies = 0;
        size_t refused_hellos = 0;
        bool storm = false;
        std::string last_refusal;
        Rule rule;
        std::deque<std::pair<bool, Datagram>> held;   // reordered: delivered after the next ones

        Pair(const tls::config& client_config, const tls::config& server_config, td::DtlsParams p = td::DtlsParams())
        : params(p) {
            cs = client_settings(client_config, keep);
            ss = server_settings(server_config, keep);
            client.emplace(cs, params);
        }

        void to_server(const Datagram& d) {
            if (!server) {
                server.emplace(ss, params);
                if (!server->first_datagram(d.data(), d.size(), now)) {
                    ++refused_hellos;
                    if (server->alert() && server->alert()->what) {
                        last_refusal = server->alert()->what;
                    }
                    server.reset();
                    return;
                }
                if (server->stateless()) {
                    ++stateless_replies;
                    deliver_all(*server, false);
                    server.reset();   // nothing of the peer kept, as a listener keeps nothing
                    return;
                }
                return;
            }
            server->datagram(d.data(), d.size(), now);
        }

        void deliver_one(bool from_client, const Datagram& d) {
            if (from_client) {
                to_server(d);
            } else {
                client->datagram(d.data(), d.size(), now);
            }
        }

        void deliver_all(td::DtlsEngine& from, bool from_client) {
            std::vector<Datagram> out;
            out.swap(from.out);
            for (auto& d : out) {
                const size_t i = from_client ? sent_by_client++ : sent_by_server++;
                const int what = rule ? rule(from_client, i, d) : 1;
                if (what == 0) {
                    continue;
                }
                if (what == 3) {
                    held.emplace_back(from_client, d);
                    continue;
                }
                deliver_one(from_client, d);
                if (what == 2) {
                    deliver_one(from_client, d);
                }
                // what was held back goes after this one
                for (size_t k = 0; k < held.size();) {
                    if (held[k].first == from_client) {
                        Datagram h = held[k].second;
                        held.erase(held.begin() + long(k));
                        deliver_one(from_client, h);
                    } else {
                        ++k;
                    }
                }
            }
        }

        // The datagrams held back delivered now (none came after them)
        void flush_held() {
            while (!held.empty()) {
                auto h = held.front();
                held.pop_front();
                deliver_one(h.first, h.second);
            }
        }

        // Datagrams back and forth until neither side has any; then the
        // timers run (the time moved to the earlier one) up to `rounds`
        // times
        void run(int rounds = 50) {
            for (int r = 0; r < rounds; ++r) {
                bool moved = true;
                while (moved) {
                    if (sent_by_client + sent_by_server > 20000) {
                        storm = true;
                        return;   // a storm of datagrams: the test fails on `storm`
                    }
                    moved = false;
                    if (!client->out.empty()) {
                        deliver_all(*client, true);
                        moved = true;
                    }
                    if (server && !server->out.empty()) {
                        deliver_all(*server, false);
                        moved = true;
                    }
                }
                flush_held();
                if (!client->out.empty() || (server && !server->out.empty())) {
                    --r;
                    continue;
                }
                if (done()) {
                    return;
                }
                int64_t next = client->deadline();
                if (server && server->deadline() && (next == 0 || server->deadline() < next)) {
                    next = server->deadline();
                }
                if (next == 0) {
                    return;
                }
                now = next;
                client->timer(now);
                if (server) {
                    server->timer(now);
                }
            }
        }

        bool done() const {
            const bool c = client->status() != td::DtlsStatus::handshaking;
            const bool s = server && server->status() != td::DtlsStatus::handshaking;
            return c && s && client->out.empty() && server->out.empty() && client->deadline() == 0 && server->deadline() == 0;
        }

        void start() {
            client->start(now);
            run();
        }

        bool established() const {
            return client->status() == td::DtlsStatus::established && server && server->status() == td::DtlsStatus::established;
        }
    };
}
