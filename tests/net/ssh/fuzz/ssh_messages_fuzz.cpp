//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::ssh's messages after the packets are opened, on any bytes: a
// sequence of payloads (each a 2-byte length and its bytes) fed to a
// server's or a client's connection as its read loop feeds them (channel
// opens, requests, data, windows, EOF, CLOSE, global requests and their
// answers, key exchange messages), or to the authentication of either side
// (RFC 4252 and 4256: the server's checks of requests, the client's reading
// of answers, keyboard-interactive's questions). The transport swallows
// what is written. What must hold:
//   - every payload is acted on or ends the connection with an error, and
//     nothing after an error is fed;
//   - the authentication ends, with success or an error, when its messages
//     run out; the server's success only for a password, an answer or a key
//     its callbacks take.
// With bit 3 of the first byte set, the first payload is the options of an
// authorized_keys line (DESIGN 1490): a server's connection (mode 0) is held
// to its limits, as a login by that line holds it, so the payloads' channel
// opens, forwardings and session requests meet them; a server's
// authentication (mode 2) answers every key with that line, a query's
// check running it through sshd's parser and its limits. What must hold of
// a connection held to a line (mode 0), the line read as the model:
//   - a direct-tcpip reaches allow_direct_tcpip only when the permits give
//     port forwarding and permitopen's places (if any) hold the host and
//     port; a tcpip-forward reaches allow_tcpip_forward only so, by
//     permitlisten's places (the hooks answer true and count each call);
//   - a session reaching the handler has a terminal only when the permits
//     give one, and under a forced command is an exec of that command.
// The inputs that reached each of these are counted and printed at the
// end; a run of 1000 inputs or more in which no line held a connection
// fails.
#include <sgcl/net/ssh/client.h>
#include <src/net/ssh/server_state.h>
#include <sgcl/net/ssh/server.h>
// the library's own states the test reads (DESIGN 571 point 2: src/, never installed)
#include <src/net/connection_state.h>
#include <src/net/ssh/agent_state.h>
#include <src/net/ssh/detail/channel_io_state.h>
#include <src/net/ssh/client_state.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace {
    using namespace sgcl;
    namespace d = sgcl::net::ssh::detail;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    // A transport that takes every write and has nothing to read
    class NullConn final : public net::detail::ConnImpl {
    public:
        expected<size_t, io::error> raw_read(span<byte>) override {
            return size_t(0);
        }

        async::task<expected<size_t, io::error>> awaited_raw_read(span<byte>) noexcept override {
            co_return size_t(0);
        }

        expected<size_t, io::error> raw_write(span<const byte> data) override {
            return data.size();
        }

        async::task<expected<size_t, io::error>> awaited_raw_write(span<const byte> data) noexcept override {
            co_return data.size();
        }

        expected<void, io::error> close() noexcept override {
            _closed = true;
            return {};
        }

        bool is_closed() const noexcept override {
            return _closed;
        }

        expected<void, io::error> close_write() override {
            return {};
        }

        void set_deadline(int, time_point) noexcept override {
        }

        time_point deadline(int) const noexcept override {
            return time_point();
        }

        string describe() const noexcept override {
            return string("null");
        }

    private:
        std::atomic<bool> _closed{false};
    };

    net::connection null_connection() {
        return net::detail::ConnectionAccess::make(tracked_ptr<net::detail::ConnImpl>(make_tracked<NullConn>()));
    }

    // The payloads of the input
    template<class F>
    void payloads(const uint8_t* p, size_t n, F f) {
        while (n >= 2) {
            size_t len = size_t(p[0]) << 8 | p[1];
            p += 2;
            n -= 2;
            if (len > n) {
                len = n;
            }
            if (!f(p, len)) {
                return;
            }
            p += len;
            n -= len;
        }
    }

    // The first payload as the options of a line of a key made now, read as
    // authorized_keys reads one; false when there is none or it does not read
    bool line_of(const uint8_t*& p, size_t& n, net::ssh::authorized_keys::entry& e) {
        if (n < 2) {
            return false;
        }
        const size_t len = std::min(size_t(p[0]) << 8 | p[1], n - 2);
        std::string text(reinterpret_cast<const char*>(p + 2), len);
        p += 2 + len;
        n -= 2 + len;
        text += ' ';
        text += net::ssh::private_key::generate().public_key().to_string().as_string_view();
        return d::read_authorized_line(text, e);
    }

    // How many inputs reached the paths of a line: printed at the end, and a
    // run of 1000 inputs or more in which no line held a connection fails
    struct Reached {
        std::atomic<size_t> inputs{0}, held{0}, dials{0}, listens{0}, sessions{0};   // the handler may run on another thread
    };
    Reached reached;
    constexpr size_t ReachInputs = 1000;

    void report_reached() {
        std::fprintf(stderr, "ssh_messages_fuzz: %zu inputs, %zu held to a line, hooks reached: %zu allow_direct_tcpip, %zu allow_tcpip_forward, %zu sessions\n",
                     reached.inputs.load(), reached.held.load(), reached.dials.load(), reached.listens.load(), reached.sessions.load());
        if (reached.inputs >= ReachInputs && reached.held == 0) {
            __builtin_trap();
        }
    }

    tracked_ptr<d::ServerSettings> server_settings() {
        tracked_ptr cfg = make_tracked<d::ServerSettings>();
        cfg->host_keys = {net::ssh::private_key::generate()};
        cfg->check_password = [](const string& user, string_view pw) { return user == "u" && pw == "pw"; };
        cfg->check_public_key = [](const string&, const net::ssh::public_key&) { return false; };
        cfg->check_keyboard_interactive = [](const string&, const vector<crypto::secret_text>& a) { return a.size() == 1 && a[0].as_string_view() == "ok"; };
        cfg->prompts = {net::ssh::prompt{string("Q: "), false}};
        cfg->max_auth_tries = 3;
        cfg->max_sessions = 4;
        cfg->allow_direct_tcpip = [](const string&, const string&, uint16_t) { return false; };
        cfg->allow_tcpip_forward = [](const string&, const string&, uint16_t) { return false; };
        cfg->handler.plain = function<void(net::ssh::server_session)>([](net::ssh::server_session) {});
        cfg->on_error = [](const string&) {};
        return cfg;
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    static const bool reported = std::atexit(report_reached) == 0;
    (void)reported;
    ++reached.inputs;
    if (size < 1) {
        return 0;
    }
    const uint8_t mode = data[0] & 3;
    const uint8_t* p = data + 1;
    size_t n = size - 1;
    net::ssh::authorized_keys::entry line;
    const bool lined = (data[0] & 8) != 0 && line_of(p, n, line);
    if (mode == 0 || mode == 1) {
        tracked_ptr<d::SshConn> conn;
        if (mode == 0) {
            tracked_ptr cfg = server_settings();
            const bool held = lined && d::line_reads(line);
            d::LineLimits limits;
            if (held) {
                limits = d::line_limits(line);
                ++reached.held;
                // the model: the line's permits over the connection's (all
                // given before a login), its places and its forced command
                const d::LineLimits model = limits;
                cfg->allow_direct_tcpip = [model](const string&, const string& host, uint16_t port) {
                    ++reached.dials;
                    check((model.permits & net::ssh::detail::PermitPortForwarding) != 0);
                    check(model.open.empty() || d::open_permitted(model.open, host.as_string_view(), port));
                    return true;
                };
                cfg->allow_tcpip_forward = [model](const string&, const string& host, uint16_t port) {
                    ++reached.listens;
                    check((model.permits & net::ssh::detail::PermitPortForwarding) != 0);
                    check(model.listen.empty() || d::listen_permitted(model.listen, host.as_string_view(), port));
                    return true;
                };
                cfg->handler.plain = function<void(net::ssh::server_session)>([model](net::ssh::server_session s) {
                    ++reached.sessions;
                    check(!s.pty() || (model.permits & net::ssh::detail::PermitPty) != 0);
                    check(!model.forced || (s.kind() == net::ssh::session_kind::exec && s.command() == model.command));
                });
            }
            tracked_ptr<d::ServerConn> sc = make_tracked<d::ServerConn>(null_connection(), cfg);
            if (held) {
                // what the authentication keeps of a login by the line
                sc->forced_command = limits.command;
                sc->command_forced = limits.forced;
                sc->permit_open = limits.open;
                sc->permit_listen = limits.listen;
                sc->line_env = limits.environment;
                sc->login_key = line.key;
                sc->permits.store(uint8_t(sc->permits.load() & limits.permits), std::memory_order_release);
            }
            conn = tracked_ptr<d::SshConn>(sc);
        } else {
            tracked_ptr c = make_tracked<d::ClientConn>(null_connection(), d::ConnSettings());
            conn = tracked_ptr<d::SshConn>(c);
        }
        conn->authenticated.store((data[0] & 4) == 0);
        payloads(p, n, [&](const uint8_t* q, size_t len) {
            auto e = conn->dispatch(q, len);
            if (e) {
                check(!e->message().empty());
                conn->fail_with(*e);
                return false;
            }
            return true;
        });
        conn->fail_with(io::error(io::errc::closed, "fuzz"));
        return 0;
    }
    if (mode == 2) {
        tracked_ptr cfg = server_settings();
        if (lined) {
            cfg->check_public_key = [line](const string&, const net::ssh::public_key&) { return net::ssh::authorization(line); };
        }
        tracked_ptr c = make_tracked<d::ServerConn>(null_connection(), cfg);
        c->session_id = d::Bytes(32, 7);
        bool good_password = false;
        payloads(p, n, [&](const uint8_t* q, size_t len) {
            std::string_view v(reinterpret_cast<const char*>(q), len);
            good_password |= v.find("pw") != std::string_view::npos || v.find("ok") != std::string_view::npos;
            return c->auth_inbox.try_send(string(v));
        });
        c->auth_inbox.close();
        auto r = d::co_server_auth(c).wait();
        if (r) {
            check(good_password);
        }
        c->fail_with(io::error(io::errc::closed, "fuzz"));
        return 0;
    }
    tracked_ptr c = make_tracked<d::ClientConn>(null_connection(), d::ConnSettings());
    c->session_id = d::Bytes(32, 7);
    payloads(p, n, [&](const uint8_t* q, size_t len) { return c->auth_inbox.try_send(string(std::string_view(reinterpret_cast<const char*>(q), len))); });
    c->auth_inbox.close();
    d::ClientAuth a;
    a.user = "u";
    a.password = "pw";
    a.keyboard_interactive = [](const string&, const string&, const vector<net::ssh::prompt>& prompts) {
        vector<crypto::secret_text> out;
        for (size_t i = 0; i < prompts.size(); ++i) {
            out.push_back(crypto::secret_text("x"));
        }
        return out;
    };
    a.keys.push_back(d::AuthKey{net::ssh::private_key::generate().public_key(), net::ssh::private_key::generate(), false});
    (void)d::co_client_auth(c, std::move(a)).wait();
    c->fail_with(io::error(io::errc::closed, "fuzz"));
    return 0;
}
