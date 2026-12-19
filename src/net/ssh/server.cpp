//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/ssh/server.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/blocking.h>
#include <sgcl/async/channel.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/scheduler.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/function.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/error.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/writer.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/error.h>
#include <sgcl/net/ip.h>
#include <sgcl/net/ssh/agent.h>
#include <sgcl/net/ssh/authorized_keys.h>
#include <sgcl/net/ssh/keys.h>
#include <sgcl/net/ssh/server.h>
#include <sgcl/net/socket.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/net/ssh/types.h>
#include <src/crypto/detail/key_gate.h>
#include <src/net/ssh/detail/channel_io.h>
#include <src/async/wake_walk.h>
#include <src/net/ssh/authorized_keys_state.h>
#include <src/net/ssh/detail/conn.h>
#include <src/net/ssh/detail/keys.h>
#include <src/net/ssh/detail/wire.h>
#include <src/net/ssh/keys_state.h>
#include <sgcl/async/wait_group.h>
#include <sgcl/time/datetime.h>
#include <src/net/ssh/agent_state.h>
#include <src/net/ssh/server_state.h>
#include <src/net/detail/thrown.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <algorithm>
#include <atomic>
#include <cassert>
#include <exception>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace sgcl::inline v1::net::ssh {
    namespace detail {
        auto ServerConn::sign_host(const AlgInfo& alg, const Bytes& h, Bytes& signature) -> HostSign {
            Bytes blob;
            const PrivateKeyState* st = _key_of(alg, blob);
            if (!st) {
                return HostSign::failed;
            }
            const crypto::detail::KeyUse<const PrivateKeyState> use(*st);
            if (!use) {
                return HostSign::closed;
            }
            const KeyPair& k = *st->key;
            if (!k.can_sign(alg.signature)) {
                return HostSign::failed;
            }
            return k.try_sign(alg.signature, h.data(), h.size(), signature) ? HostSign::made : HostSign::failed;   // failed on RSA's fault: the handshake's error
        }

        void ServerConn::on_channel_open(std::string_view type, uint32_t sender, uint32_t window, uint32_t max_packet, Reader& r) {
            if (type == "session") {
                if (_sessions() >= cfg->max_sessions) {
                    post_open_failure(sender, OpenResourceShortage, "too many sessions");
                    return;
                }
                tracked_ptr<SshConn> self(this);
                auto c = add_channel([&](uint32_t id) {
                    return tracked_ptr<ChannelImpl>(make_tracked<ServerSessionChannel>(self, id, "session", settings.window, settings.max_packet));
                });
                if (!c) {
                    post_open_failure(sender, OpenResourceShortage, "too many channels");
                    return;
                }
                _confirm(c, sender, window, max_packet);
                return;
            }
            if (type == "direct-tcpip") {
                Span host = r.string();
                uint32_t port = r.u32();
                Span orig = r.string();
                uint32_t orig_port = r.u32();
                if (!r.ok() || port > 65535) {
                    post_open_failure(sender, OpenConnectFailed, "malformed");
                    return;
                }
                // the host one managed string, the hook's and the connect's
                // (DESIGN 1429)
                string target_host(host.view());
                // the certificate's and the line's permits, the line's
                // permitopen places, then the program's hook (package 1490)
                if (!permitted(PermitPortForwarding) || (!permit_open.empty() && !open_permitted(permit_open, host.view(), port)) || !cfg->allow_direct_tcpip ||
                    !_allowed(cfg->allow_direct_tcpip, "allow_direct_tcpip", target_host, port)) {
                    post_open_failure(sender, OpenAdministrativelyProhibited, "forwarding refused");
                    return;
                }
                // the channel's room taken before the connect: past
                // max_channels no socket is made. Until it is confirmed
                // no message of the peer's may name it
                tracked_ptr<SshConn> self(this);
                auto c = add_channel([&](uint32_t id) {
                    tracked_ptr<ChannelImpl> made = make_tracked<ChannelImpl>(self, id, "direct-tcpip", settings.window, settings.max_packet);
                    made->confirming.store(true, std::memory_order_release);
                    made->remote_id = sender;   // the peer's id from the start: a CLOSE of ours never goes to another
                    return made;
                });
                if (!c) {
                    post_open_failure(sender, OpenResourceShortage, "too many channels");
                    return;
                }
                string what = string::concat("ssh ", describe(), " direct-tcpip from ", printable(orig.view()), ":", std::to_string(orig_port));
                async::go(_direct(tracked_ptr<ServerConn>(this), c, target_host, port, what, sender, window, max_packet));
                return;
            }
            post_open_failure(sender, OpenUnknownChannelType, "unknown channel type");
        }

        bool ServerConn::_allowed(const function<bool(const string&, const string&, uint16_t)>& hook, std::string_view name, const string& host, uint32_t port) {
            try {
                return hook(user, host, uint16_t(port));
            } catch (...) {
                // the request refused as a deny refuses it, the connection
                // and its other channels going on (DESIGN 1244)
                cfg->report(net::detail::thrown_text(string::concat(describe(), ": ", name), std::current_exception()));
                return false;
            }
        }

        void ServerConn::on_global_request(std::string_view name, Reader& r, const tracked_ptr<GlobalSlot>& slot) {
            if (name == "tcpip-forward" || name == "cancel-tcpip-forward") {
                Span addr = r.string();
                uint32_t port = r.u32();
                if (!r.ok() || port > 65535) {
                    if (slot) {
                        answer_global(slot, false, Bytes());
                    }
                    return;
                }
                if (name == "cancel-tcpip-forward") {
                    bool found = _cancel(addr.view(), port);
                    if (slot) {
                        answer_global(slot, found, Bytes());
                    }
                    return;
                }
                string address(addr.view());   // the hook's, the listener's and its connections' (DESIGN 1429)
                if (!permitted(PermitPortForwarding) || (!permit_listen.empty() && !listen_permitted(permit_listen, addr.view(), port)) || !cfg->allow_tcpip_forward ||
                    !_allowed(cfg->allow_tcpip_forward, "allow_tcpip_forward", address, port)) {
                    if (slot) {
                        answer_global(slot, false, Bytes());
                    }
                    return;
                }
                async::go(_forward(tracked_ptr<ServerConn>(this), address, port, slot));
                return;
            }
            if (slot) {
                answer_global(slot, false, Bytes());
            }
        }

        void ServerConn::on_closed() {
            vector<net::listener> ls;
            {
                std::lock_guard<std::mutex> g(_fm);
                for (auto& f : _forwards) {
                    ls.push_back(f.l);
                }
            }
            for (auto& l : ls) {
                (void)l.close();
            }
            vector<tracked_ptr<ServerSessionChannel>> sessions;
            {
                std::lock_guard<std::mutex> g(_fm);
                sessions = _live;
            }
            // every session told, then the first error rethrown (DESIGN
            // 1119, 1130): fail_with's walk keeps it
            async::detail::WakeWalk walk;
            for (auto& s : sessions) {
                walk([&s] { s->stop.request_stop(); });
                walk([&s] { s->resized.close(); });
            }
            walk.rethrow();
        }

        void ServerConn::untrack(ServerSessionChannel* s) {
            std::lock_guard<std::mutex> g(_fm);
            for (size_t i = 0; i < _live.size(); ++i) {
                if (_live[i].get() == s) {
                    _live.erase(_live.begin() + ptrdiff_t(i));
                    break;
                }
            }
        }

        auto ServerConn::_key_of(const AlgInfo& alg, Bytes& blob) -> const PrivateKeyState* {
            for (const auto& hk : cfg->host_keys) {
                const KeyPair& k = PrivateKeyAccess::key(hk);
                if (k.kind != alg.kind) {
                    continue;
                }
                if (!alg.cert) {
                    blob = k.public_blob;
                    return &PrivateKeyAccess::state(hk);
                }
                for (const auto& c : cfg->host_certificates) {
                    auto cert = c.certificate();
                    if (cert && cert->type == certificate_type::host && PublicKeyAccess::blob(cert->key).as_string_view() ==
                                                                           std::string_view(reinterpret_cast<const char*>(k.public_blob.data()), k.public_blob.size())) {
                        const string& b = PublicKeyAccess::blob(c);
                        blob.assign(reinterpret_cast<const uint8_t*>(b.data()), reinterpret_cast<const uint8_t*>(b.data()) + b.size());
                        return &PrivateKeyAccess::state(hk);
                    }
                }
            }
            return nullptr;
        }

        void ServerConn::_confirm(const tracked_ptr<ChannelImpl>& c, uint32_t sender, uint32_t window, uint32_t max_packet) {
            {
                std::lock_guard<std::mutex> g(c->m);
                c->remote_id = sender;
                c->remote_window = window;
                c->remote_max_packet = std::max<uint32_t>(1, std::min<uint32_t>(max_packet, 256 * 1024 - 1024));
                c->opened = true;
            }
            if (auto s = c.as<ServerSessionChannel>()) {
                track(tracked_ptr<ServerSessionChannel>(s));
            }
            Bytes b;
            Writer w(b);
            w.u8(MsgChannelOpenConfirmation).u32(sender).u32(c->local_id).u32(c->local_window_size).u32(c->local_max_packet);
            post(std::move(b));
        }

        bool ServerConn::_cancel(std::string_view address, uint32_t port) {
            net::listener l;
            {
                std::lock_guard<std::mutex> g(_fm);
                for (size_t i = 0; i < _forwards.size(); ++i) {
                    if (_forwards[i].address.as_string_view() == address && (_forwards[i].port == port || _forwards[i].bound == port)) {
                        l = _forwards[i].l;
                        _forwards.erase(_forwards.begin() + ptrdiff_t(i));
                        break;
                    }
                }
            }
            if (!l) {
                return false;
            }
            (void)l.close();
            return true;
        }

        auto ServerConn::_bind_host(std::string_view a) -> std::string {
            if (a.empty() || a == "*" || a == "0.0.0.0") {
                return "0.0.0.0";
            }
            if (a == "localhost") {
                return "127.0.0.1";
            }
            if (a.find(':') != std::string_view::npos) {
                return "[" + std::string(a) + "]";
            }
            return std::string(a);
        }
    }

    auto server_session::user() const -> string {
        return static_cast<detail::ServerConn*>(_held()->conn.get())->user;
    }

    auto server_session::kind() const -> session_kind {
        return _held()->kind;
    }

    auto server_session::forced_command() const -> string {
        return static_cast<detail::ServerConn*>(_held()->conn.get())->forced_command;
    }

    auto server_session::command() const -> string {
        const auto& c = _held();
        return c->kind == session_kind::exec ? string(c->command) : string();
    }

    auto server_session::original_command() const -> string {
        const auto& c = _held();
        return string(c->original);
    }

    auto server_session::subsystem() const -> string {
        const auto& c = _held();
        return c->kind == session_kind::subsystem ? string(c->command) : string();
    }

    auto server_session::pty() const -> optional<ssh::pty> {
        const auto& c = _held();
        std::lock_guard<std::mutex> g(c->m);
        return c->terminal;
    }

    auto server_session::window_changes() const -> async::receive_channel<void> {
        return _held()->resized;
    }

    auto server_session::env() const -> vector<pair<string, string>> {
        const auto& c = _held();
        const auto& line = static_cast<detail::ServerConn*>(c->conn.get())->line_env;
        vector<pair<string, string>> client;
        {
            std::lock_guard<std::mutex> g(c->m);
            client = c->env;
        }
        if (line.empty()) {
            return client;
        }
        // the client's, less a name the line sets, then the line's: the
        // line's wins, as sshd's (run as the oracle, package 1490). The
        // line's names sorted once, each client's name searched: at most
        // 256 and 1025 names, O((c + l) log l)
        std::vector<std::string_view> names;
        names.reserve(line.size());
        for (const auto& l : line) {
            names.push_back(l.first.as_string_view());
        }
        std::sort(names.begin(), names.end());
        vector<pair<string, string>> out;
        out.reserve(client.size() + line.size());
        for (const auto& kv : client) {
            if (!std::binary_search(names.begin(), names.end(), kv.first.as_string_view())) {
                out.push_back(kv);
            }
        }
        for (const auto& l : line) {
            out.push_back(l);
        }
        return out;
    }

    auto server_session::last_signal() const -> string {
        const auto& c = _held();
        std::lock_guard<std::mutex> g(c->m);
        return string(c->last_signal);
    }

    auto server_session::stop() const -> async::stop_token {
        return _held()->stop.token();
    }

    auto server_session::remote_endpoint() const -> endpoint {
        return _held()->conn->transport.remote_endpoint();
    }

    auto server_session::key() const -> ssh::public_key {
        return static_cast<detail::ServerConn*>(_held()->conn.get())->login_key;
    }

    auto server_session::input() const -> io::reader {
        return detail::reader_of(tracked_ptr<detail::ChannelImpl>(_held()), 0);
    }

    auto server_session::output() const -> io::writer {
        return detail::writer_of(tracked_ptr<detail::ChannelImpl>(_held()), 0);
    }

    auto server_session::error_output() const -> io::writer {
        return detail::writer_of(tracked_ptr<detail::ChannelImpl>(_held()), 1);
    }

    auto server_session::async_exit(int code) const -> async::task<expected<void, io::error>> {
        detail::Bytes b;
        detail::Writer w(b);
        w.u32(uint32_t(code));
        return _exit(_held(), "exit-status", std::move(b));
    }

    auto server_session::async_exit_signal(string_view name, bool core_dumped, string_view message) const -> async::task<expected<void, io::error>> {
        detail::Bytes b;
        detail::Writer w(b);
        w.string(name).boolean(core_dumped).string(message).string("");   // copied into the request before the task starts
        return _exit(_held(), "exit-signal", std::move(b));
    }

    auto server_session::_co_agent(tracked_ptr<detail::ServerSessionChannel> c) noexcept -> async::task<expected<ssh::agent, io::error>> {
        {
            std::lock_guard<std::mutex> g(c->m);
            if (!c->agent_forwarding) {
                co_return unexpected(detail::ssh_error(net::errc::ssh_request_refused, c->conn->describe() + ": the client did not ask for its agent's forwarding"));
            }
        }
        tracked_ptr<detail::SshConn> conn = c->conn;
        auto ch = conn->add_channel([&](uint32_t id) {
            return tracked_ptr<detail::ChannelImpl>(make_tracked<detail::ChannelImpl>(conn, id, "auth-agent@openssh.com", conn->settings.window, conn->settings.max_packet));
        });
        if (!ch) {
            co_return unexpected(detail::ssh_error(net::errc::ssh_channel_refused, conn->describe() + ": too many channels"));
        }
        auto r = co_await detail::SshConn::co_open_channel(conn, ch, detail::Bytes());
        if (!r) {
            co_return unexpected(r.error());
        }
        {
            std::lock_guard<std::mutex> g(c->m);
            c->agents.push_back(ch);
        }
        tracked_ptr s = make_tracked<detail::AgentState>();
        s->c = detail::connection_of(ch, endpoint(), endpoint(), string("ssh " + conn->describe() + " agent"));
        s->path = string("ssh agent forwarding");
        co_return detail::AgentAccess::make(s);
    }

    // rules-lint: ok the program's exit data, held for the call it awaits
    auto server_session::_exit(tracked_ptr<detail::ServerSessionChannel> c, std::string name, detail::Bytes extra) noexcept -> async::task<expected<void, io::error>> {
        {
            std::lock_guard<std::mutex> g(c->m);
            if (c->exit_sent) {
                co_return expected<void, io::error>();
            }
            c->exit_sent = true;
        }
        // after the output written: requests go out under the channel's write lock
        co_return co_await detail::SshConn::co_channel_request(c->conn, tracked_ptr<detail::ChannelImpl>(c), name, false, std::move(extra));
    }

    namespace detail {
        async::task<void> run_session(tracked_ptr<ServerSessionChannel> c) noexcept {
            // rules-lint: ok V3: sc is c->conn's object; c is the frame's parameter, and a channel's conn is set by its constructor alone
            auto* sc = static_cast<ServerConn*>(c->conn.get());
            tracked_ptr<ServerSettings> cfg = sc->cfg;
            server_session s = ServerSessionAccess::make(c);
            bool threw = false;
            if (cfg->handler.awaited) {
                try {
                    co_await cfg->handler.awaited(s);
                } catch (const std::exception& e) {
                    threw = true;
                    cfg->report(string(std::string("a session handler threw: ") + e.what()));
                } catch (...) {
                    threw = true;
                    cfg->report(string("a session handler threw"));
                }
            } else if (cfg->handler.plain) {
                // a handler of the blocking forms: on a thread of the blocking
                // pool, where a write may wait
                threw = co_await async::spawn_blocking([cfg, s] {
                    try {
                        cfg->handler.plain(s);
                        return false;
                    } catch (const std::exception& e) {
                        cfg->report(string(std::string("a session handler threw: ") + e.what()));
                    } catch (...) {
                        cfg->report(string("a session handler threw"));
                    }
                    return true;
                });
            }
            // the status (0 unless exit() or exit_signal() sent one), EOF and
            // CLOSE in one write; untracked first: a client that opens the
            // next session at once finds the room
            // rules-lint: ok short: a request's name
            std::string request;
            // rules-lint: ok short: an exit status
            Bytes extra;
            {
                std::lock_guard<std::mutex> g(c->m);
                if (!c->exit_sent) {
                    c->exit_sent = true;
                    request = "exit-status";
                    Writer w(extra);
                    w.u32(threw ? 1 : 0);
                }
            }
            sc->untrack(c.get());
            vector<tracked_ptr<ChannelImpl>> agents;
            {
                std::lock_guard<std::mutex> g(c->m);
                agents = c->agents;
                c->agents.clear();
            }
            for (auto& a : agents) {   // the session's agent forwarding ends with it, as sshd ends it
                c->conn->close_channel(a);
            }
            co_await SshConn::co_finish_channel(c->conn, tracked_ptr<ChannelImpl>(c), std::move(request), std::move(extra));
        }

        void ServerSessionChannel::on_peer_close() {
            bool idle;
            {
                std::lock_guard<std::mutex> g(m);
                idle = !started;
            }
            stop.request_stop();
            resized.close();   // window_changes() ends with the session
            if (idle) {
                static_cast<ServerConn*>(conn.get())->untrack(this);
            }
        }

        void ServerSessionChannel::on_request(std::string_view name, bool want_reply, Reader& r) {
            bool ok = false;
            bool start = false;
            {
                std::lock_guard<std::mutex> g(m);
                if (name == "pty-req" && !started && static_cast<ServerConn*>(conn.get())->permitted(PermitPty)) {
                    Span term = r.string();
                    pty p;
                    p.term = string(printable(term.view()));
                    p.columns = r.u32();
                    p.rows = r.u32();
                    p.width_pixels = r.u32();
                    p.height_pixels = r.u32();
                    Span modes = r.string();
                    if (r.ok()) {
                        Reader mr(modes);
                        while (mr.ok() && mr.left()) {
                            uint8_t op = mr.u8();
                            if (op == 0 || op >= 160) {   // TTY_OP_END; 160 and up take no value of 4 bytes we know
                                break;
                            }
                            uint32_t v = mr.u32();
                            if (mr.ok()) {
                                p.modes.push_back(pair<uint8_t, uint32_t>(op, v));
                            }
                        }
                        terminal = std::move(p);
                        ok = true;
                    }
                } else if (name == "env" && !started) {
                    Span n = r.string();
                    Span v = r.string();
                    if (r.ok() && env.size() < 256) {
                        env.push_back(pair<string, string>(string(n.view()), string(v.view())));
                        ok = true;
                    }
                } else if ((name == "exec" || name == "shell" || name == "subsystem") && !started) {
                    if (name == "shell") {
                        kind = session_kind::shell;
                        ok = true;
                    } else {
                        Span v = r.string();
                        if (r.ok()) {
                            kind = name == "exec" ? session_kind::exec : session_kind::subsystem;
                            command.assign(v.view());
                            ok = true;
                        }
                    }
                    // a forced command (the line's command="…", the
                    // certificate's force-command) runs in place of what
                    // the client asked, an exec, a shell or a subsystem, as
                    // sshd runs it; the client's in original (package 1490)
                    const ServerConn* sc = static_cast<ServerConn*>(conn.get());
                    if (ok && sc->command_forced) {
                        original = kind == session_kind::shell ? std::string() : command;
                        kind = session_kind::exec;
                        command.assign(sc->forced_command.as_string_view());
                    }
                    started = ok;
                    start = ok;
                } else if (name == "window-change") {
                    uint32_t cols = r.u32(), rows = r.u32(), wp = r.u32(), hp = r.u32();
                    if (r.ok() && terminal) {
                        terminal->columns = cols;
                        terminal->rows = rows;
                        terminal->width_pixels = wp;
                        terminal->height_pixels = hp;
                        (void)resized.try_send();   // full: one is pending already, and pty() gives the newest size
                    }
                    ok = r.ok();
                } else if (name == "auth-agent-req@openssh.com" && static_cast<ServerConn*>(conn.get())->permitted(PermitAgentForwarding)) {
                    agent_forwarding = true;
                    ok = true;
                } else if (name == "signal") {
                    Span s = r.string();
                    if (r.ok()) {
                        last_signal.assign(printable(s.view()));
                        ok = true;
                    }
                }
            }
            if (want_reply) {
                Bytes b;
                Writer w(b);
                w.u8(ok ? MsgChannelSuccess : MsgChannelFailure).u32(remote_id);
                conn->post(std::move(b));
            }
            if (start) {
                async::go(run_session(tracked_ptr<ServerSessionChannel>(this)));
            }
        }

        async::task<expected<void, io::error>> co_server_auth(tracked_ptr<ServerConn> c) noexcept {
            tracked_ptr<ServerSettings> cfg = c->cfg;
            auto next = [c]() { return c->auth_inbox.receive(); };
            {
                auto m = co_await next();
                if (!m) {
                    co_return fail(c->current_error());
                }
                Reader r(reinterpret_cast<const uint8_t*>(m->data()), m->size());
                if (r.u8() != MsgServiceRequest || r.string().view() != "ssh-userauth") {
                    co_return fail(c->protocol_error("ssh-userauth was not asked for"));
                }
                Bytes b;
                Writer w(b);
                w.u8(MsgServiceAccept).string("ssh-userauth");
                auto s = co_await SshConn::co_send(c, std::move(b));
                if (!s) {
                    co_return fail(s);
                }
                if (!cfg->banner.empty()) {
                    Bytes bb;
                    Writer bw(bb);
                    bw.u8(MsgUserauthBanner).string(cfg->banner.as_string_view()).string("");
                    auto sb = co_await SshConn::co_send(c, std::move(bb));
                    if (!sb) {
                        co_return fail(sb);
                    }
                }
            }
            // rules-lint: ok short: three names
            std::vector<std::string_view> methods;
            // a key asked about: check_key_login (the client's address with
            // it) when set, else check_public_key
            auto check_key = [&cfg, &c](const string& user, const ssh::public_key& key) -> authorization {
                if (cfg->check_key_login) {
                    return cfg->check_key_login(key_login{user, key, c->transport.remote_endpoint()});
                }
                return cfg->check_public_key(user, key);
            };
            // What a key's check answered, held to the certificate's limits
            // (package 1490): its line's options read as sshd reads them,
            // the permits of both, one forced command (two that differ
            // refuse the login, as sshd refuses the certificate). A line
            // sshd's parser refuses lets no one in, the program told (by
            // on_error, as of a hook's own fault) on the attempt that met
            // it, a query or a signed one: a client whose query is refused
            // signs nothing with that key, so a key offered once is told once
            auto held = [&cfg, &c](const authorization& a, uint8_t& permits, bool& forced_set, string& forced, LineLimits& limits) {
                if (!a) {
                    return false;
                }
                if (!a.line()) {
                    return true;
                }
                if (!line_reads(*a.line())) {
                    cfg->report(string::concat(c->describe(), ": ", cfg->check_key_login ? "check_key_login" : "check_public_key",
                                               ": the line of its authorization is one sshd(8) refuses"));
                    return false;
                }
                limits = line_limits(*a.line());
                permits = uint8_t(permits & limits.permits);
                if (limits.forced) {
                    if (forced_set && forced != limits.command) {
                        return false;
                    }
                    forced_set = true;
                    forced = limits.command;
                }
                return true;
            };
            if (cfg->check_public_key || cfg->check_key_login) {
                methods.push_back("publickey");
            }
            if (cfg->check_keyboard_interactive) {
                methods.push_back("keyboard-interactive");
            }
            if (cfg->check_password) {
                methods.push_back("password");
            }
            auto failure = [&]() {
                Bytes b;
                Writer w(b);
                w.u8(MsgUserauthFailure).name_list(methods).boolean(false);
                return b;
            };
            int failures = 0;
            optional<string> pending;   // a request that came in place of keyboard-interactive's answers
            for (;;) {
                string m;
                if (pending) {
                    m = std::move(*pending);
                    pending.reset();
                } else {
                    auto got = co_await next();
                    if (!got) {
                        co_return fail(c->current_error());
                    }
                    m = std::move(*got);
                }
                Reader r(reinterpret_cast<const uint8_t*>(m.data()), m.size());
                if (r.u8() != MsgUserauthRequest) {
                    co_return fail(c->protocol_error("an authentication request was expected"));
                }
                Span user = r.string();
                Span service = r.string();
                Span method = r.string();
                if (!r.ok()) {
                    co_return fail(c->protocol_error("a malformed authentication request"));
                }
                // RFC 4252 §8: a password request carries the password (and
                // with the change flag the new one) in the request's bytes,
                // where the transport put them (m: this frame's copy of the
                // decrypted packet); every byte past the method's name zeroed
                // on every way out — once the hook answered, and for another
                // service, a change asked, a malformed request or no hook,
                // refused before it. m's buffer is this frame's own (and
                // got's, the same object); m holds nothing else of use. The
                // address is kept only until the zeroing (now() clears it)
                struct WipeRest {
                    uint8_t* from;
                    size_t n;

                    void now() noexcept {
                        if (n) {
                            crypto::detail::secure_zero(from, n);
                        }
                        from = nullptr;
                        n = 0;
                    }

                    ~WipeRest() {
                        now();
                    }
                };
                const bool password = method.view() == "password";
                WipeRest wipe{password ? const_cast<uint8_t*>(method.p + method.n) : nullptr,
                              password ? m.size() - size_t(method.p + method.n - reinterpret_cast<const uint8_t*>(m.data())) : 0};
                if (service.view() != "ssh-connection") {
                    c->disconnect(DisconnectServiceNotAvailable, "service not available", ssh_error(net::errc::ssh_protocol, c->describe() + ": a service not offered"));
                    co_return fail(c->current_error());
                }
                const string uname(user.view());
                bool ok = false;
                bool counted = true;
                string forced;
                bool forced_set = false;       // forced holds a command (a certificate's force-command, a line's command=, an empty one too)
                uint8_t permits = PermitAll;   // a certificate's extensions and a line's options; any other login: everything
                LineLimits limits;             // the line's places and environment
                ssh::public_key login_key;
                if (method.view() != "none") {
                    c->auth_asked = true;   // the penalty's no_auth: a request was made
                }
                if (method.view() == "none") {
                    ok = cfg->no_client_auth;
                    counted = false;
                } else if (method.view() == "publickey" && (cfg->check_public_key || cfg->check_key_login)) {
                    bool has_sig = r.boolean();
                    Span alg = r.string();
                    Span blob = r.string();
                    Span sig;
                    if (has_sig) {
                        sig = r.string();
                    }
                    const AlgInfo* ai = find_alg(alg.view());
                    ParsedKey pk;
                    bool usable = r.ok() && ai && parse_key(blob.p, blob.n, pk) && pk.key.kind == ai->kind && pk.cert == ai->cert;
                    ssh::public_key key = usable ? PublicKeyAccess::make(blob.p, blob.n) : ssh::public_key();
                    if (usable && pk.cert) {
                        // a user's certificate: signed (verified by
                        // certificate()), of the user type, valid now, naming
                        // principals, its critical options known and
                        // source-address holding the client's address; the
                        // program's callback decides on its authority and on
                        // its principals (authorized_keys::allows does both)
                        auto cert = key.certificate();
                        usable = cert && user_certificate_usable(*cert, uint64_t(time::now().unix_seconds()), c->transport.remote_endpoint().address());
                        if (usable) {
                            forced = forced_command_of(*cert);
                            for (const auto& o : cert->critical_options) {
                                forced_set = forced_set || o.first.as_string_view() == "force-command";
                            }
                            permits = certificate_permits(*cert);
                        }
                    }
                    if (usable && !has_sig) {
                        // a query: PK_OK when the key would do
                        uint8_t p = permits;
                        bool fs = forced_set;
                        string f = forced;
                        LineLimits l;
                        if (held(check_key(uname, key), p, fs, f, l)) {
                            Bytes b;
                            Writer w(b);
                            w.u8(MsgUserauth60).string(alg).string(blob);
                            auto s = co_await SshConn::co_send(c, std::move(b));
                            if (!s) {
                                co_return fail(s);
                            }
                            continue;
                        }
                    } else if (usable) {
                        Bytes data;
                        Writer dw(data);
                        dw.string(c->session_id);
                        dw.u8(MsgUserauthRequest).string(user).string(service).string("publickey").boolean(true).string(alg).string(blob);
                        ok = verify(pk.key, ai->signature, data.data(), data.size(), sig.p, sig.n);
                        if (ok) {
                            ok = held(check_key(uname, key), permits, forced_set, forced, limits);
                        }
                        if (ok) {
                            login_key = key;
                        }
                    }
                } else if (password) {
                    // the password read from the request's bytes, zeroed by
                    // wipe (above) once the hook answered or refused before it
                    bool change = r.boolean();
                    Span pw = r.string();
                    if (cfg->check_password && r.ok() && !change) {
                        ok = cfg->check_password(uname, pw.view());
                    }
                    wipe.now();
                } else if (method.view() == "keyboard-interactive" && cfg->check_keyboard_interactive) {
                    Bytes b;
                    Writer w(b);
                    w.u8(MsgUserauth60).string("").string("").string("").u32(uint32_t(cfg->prompts.size()));
                    for (const auto& p : cfg->prompts) {
                        w.string(p.text.as_string_view()).boolean(p.echo);
                    }
                    auto s = co_await SshConn::co_send(c, std::move(b));
                    if (!s) {
                        co_return fail(s);
                    }
                    auto ans = co_await next();
                    if (!ans) {
                        co_return fail(c->current_error());
                    }
                    Reader ar(reinterpret_cast<const uint8_t*>(ans->data()), ans->size());
                    const uint8_t answer = ar.u8();
                    if (answer == MsgUserauthRequest) {
                        // the client gave keyboard-interactive up for another
                        // request (RFC 4256 §3): a failure counted, no answer
                        // of its own (the client waits for the new request's),
                        // the request served next
                        pending = std::move(*ans);
                        c->auth_failures = uint32_t(++failures);
                        if (failures >= cfg->max_auth_tries) {
                            auto e = ssh_error(net::errc::ssh_auth_failed, c->describe() + ": too many authentication failures");
                            c->disconnect(DisconnectNoMoreAuthMethods, "too many authentication failures", e);
                            co_return fail(e);
                        }
                        continue;
                    }
                    if (answer != MsgUserauthInfoResponse) {
                        co_return fail(c->protocol_error("a keyboard-interactive response was expected"));
                    }
                    // the answers are secrets (RULES 3.17): read into
                    // secret_texts, the response's bytes past its type
                    // (ans: this frame's copy of the decrypted packet)
                    // zeroed, and the secret_texts cleared, once the
                    // callback answered or the response was refused before it
                    WipeRest ans_wipe{const_cast<uint8_t*>(reinterpret_cast<const uint8_t*>(ans->data())) + 1, ans->size() - 1};
                    uint32_t n = ar.u32();
                    vector<crypto::secret_text> answers;
                    answers.reserve(std::min<size_t>({n, 64, ar.left() / 4}));   // each answer at least its length's 4 bytes: no growth leaves a moved-from copy
                    for (uint32_t i = 0; i < n && ar.ok() && i < 64; ++i) {
                        answers.push_back(crypto::secret_text(ar.string().view()));
                    }
                    if (ar.done() && n == cfg->prompts.size()) {
                        ok = cfg->check_keyboard_interactive(uname, answers);
                    }
                    for (auto& x : answers) {
                        x.clear();
                    }
                    ans_wipe.now();
                }
                if (ok && cfg->max_connections_per_user) {
                    // the user's connections at once (DESIGN 1056): one past
                    // them told so where its success would go, never an
                    // authentication failure (on_error not told)
                    if (!cfg->enter_user(uname.as_string_view())) {
                        auto e = ssh_error(net::errc::ssh_disconnected, c->describe() + ": too many connections of the user");
                        c->disconnect(DisconnectTooManyConnections, "too many connections of the user", e);
                        co_return fail(e);
                    }
                    c->user_counted = true;
                }
                if (ok) {
                    c->user = uname;
                    c->forced_command = forced;
                    c->command_forced = forced_set;
                    c->permit_open = std::move(limits.open);
                    c->permit_listen = std::move(limits.listen);
                    c->line_env = std::move(limits.environment);
                    c->login_key = login_key;
                    // the words above stored before their locals (the
                    // attempt's limits, forced, login_key) go: a release
                    // fence orders them (RULES 3.14)
                    std::atomic_thread_fence(std::memory_order_release);
                    c->permits.store(permits, std::memory_order_release);
                    c->authenticated.store(true);   // before the success: the client's channels may follow it at once
                    c->start_compression_in();
                    // rules-lint: ok short: one byte
                    Bytes b{MsgUserauthSuccess};
                    auto s = co_await SshConn::co_send(c, std::move(b));
                    if (!s) {
                        co_return fail(s);
                    }
                    {
                        auto g = co_await c->write_lock.scoped_lock();
                        c->start_compression_out();
                    }
                    co_return expected<void, io::error>();
                }
                if (counted) {
                    c->auth_failures = uint32_t(++failures);
                }
                if (counted && failures >= cfg->max_auth_tries) {
                    auto e = ssh_error(net::errc::ssh_auth_failed, c->describe() + ": too many authentication failures");
                    c->disconnect(DisconnectNoMoreAuthMethods, "too many authentication failures", e);
                    co_return fail(e);
                }
                auto s = co_await SshConn::co_send(c, failure());
                if (!s) {
                    co_return fail(s);
                }
            }
        }

        constinit std::atomic<void (*)()> server_close_test_hook = {nullptr};
        constinit std::atomic<void (*)()> server_link_test_hook = {nullptr};
        constinit std::atomic<void (*)()> server_end_test_hook = {nullptr};
        constinit std::atomic<void (*)(size_t rows)> server_end_rows_test_hook = {nullptr};

        namespace {
            // A connection's places given back: its startup's (max_startups
            // and its address's), held until its authentication ends
            void leave_startup(ServerSettings& cfg, const optional<ip_address>& peer) noexcept {
                async::detail::QuietWakes quiet;   // noexcept: a connection waiting for the place woken quietly (DESIGN 1130)
                if (cfg.startups) {
                    cfg.startups->leave();
                }
                if (peer) {
                    cfg.leave_address(*peer);
                }
            }
        }

        async::task<void> serve_ssh(tracked_ptr<ServerImpl> s, tracked_ptr<ServerSettings> cfg, net::connection transport, optional<ip_address> peer) noexcept {
            tracked_ptr conn = make_tracked<ServerConn>(transport, cfg);
            if (auto hook = server_link_test_hook.load(std::memory_order_relaxed)) [[unlikely]] {
                hook();
            }
            if (!s->add(conn)) {
                // close() or shutdown() began before this connection was
                // added, past close()'s collection of the list: closed with
                // no version line
                (void)co_await transport.async_close();
                leave_startup(*cfg, peer);   // its places in max_startups given back
                if (cfg->connections) {
                    cfg->connections->leave();
                }
                s->running.done();
                co_return;
            }
            const time_point grace = cfg->login_grace_time > duration::zero() ? sgcl::clock::now() + cfg->login_grace_time : time_point();
            transport.set_deadline(grace);
            // a hook of the program's that throws during the login
            // (check_password, check_public_key, check_key_login,
            // check_keyboard_interactive) ends this connection alone (DESIGN
            // 1244): on_error told, a DISCONNECT sent (by application,
            // "internal error"), its places, its list entry and its running
            // mark given back as at any end; the server goes on. A catch, not
            // a guard whose destructor would run on the sweep's thread (RULES
            // 3.8)
            std::exception_ptr thrown;
            bool left = false;   // the places of max_startups given back
            bool logged_in = false;   // the authentication succeeded: no penalty, whatever came before it
            bool hook_threw = false;  // the program's hook threw: the server's fault, no penalty (DESIGN 1485)
            try {
                auto v = co_await SshConn::co_version(conn);
                expected<void, io::error> r = v;
                if (r) {
                    r = co_await SshConn::co_first_kex(conn);
                }
                if (r) {
                    conn->kex_done = true;
                    SshConn::start(conn);
                    r = co_await co_server_auth(conn);
                }
                leave_startup(*cfg, peer);   // the handshake's places in max_startups given back
                left = true;
                if (!r) {
                    if (conn->disconnecting.load()) {
                        co_await conn->ended->receive();   // the DISCONNECT sent, then the end
                    } else if (!conn->failed.load()) {
                        conn->fail_with(r.error());
                    }
                } else {
                    logged_in = true;
                    transport.set_deadline(time_point());
                    conn->authenticated.store(true);
                    co_await conn->ended->receive();
                }
            } catch (...) {
                thrown = std::current_exception();
            }
            if (thrown) {
                hook_threw = true;
                if (!left) {
                    leave_startup(*cfg, peer);
                }
                cfg->report(net::detail::thrown_text(string::concat(conn->describe(), ": a login hook"), thrown));
                thrown = std::exception_ptr();
                // a DISCONNECT (best effort, a second at most), then the end;
                // a connection ended already has its end closed
                conn->disconnect(DisconnectByApplication, "internal error", ssh_error(net::errc::ssh_disconnected, conn->describe() + ": a hook of the program's threw"));
                co_await conn->ended->receive();
            }
            if (cfg->penalty && !logged_in && !hook_threw && !s->shutting_down.load()) {
                // the penalty per address (DESIGN 1485): the first that
                // applies of the grace passed, failed authentications, no
                // request after the key exchange; read at the end, on the
                // library's clock
                const ip_address a = transport.remote_endpoint().address().unmap();
                if (a.is_v4() || a.is_v6()) {
                    const ssh::penalties& p = *cfg->penalty;
                    duration d = duration::zero();
                    if (grace != time_point() && sgcl::clock::now() >= grace) {
                        d = p.grace_exceeded;
                    } else if (conn->auth_failures) {
                        d = p.auth_failure;
                    } else if (conn->kex_done && !conn->auth_asked) {
                        d = p.no_auth;
                    }
                    if (d > duration::zero()) {
                        cfg->penalise(a, d);
                    }
                }
            }
            if (auto hook = server_end_test_hook.load(std::memory_order_relaxed)) [[unlikely]] {
                hook();
            }
            if (auto hook = server_end_rows_test_hook.load(std::memory_order_relaxed)) [[unlikely]] {
                hook(cfg->penalty_rows());
            }
            if (conn->user_counted) {
                cfg->leave_user(conn->user.as_string_view());   // the user's place, held to the connection's end
            }
            if (cfg->connections) {
                cfg->connections->leave();
            }
            s->remove(conn.get());
            s->running.done();
        }

        // The penalty's options a program got wrong (DESIGN 1485), refused
        // at serve()'s call as an empty host key is: a negative duration, a
        // prefix outside 1 to 32 (IPv4) or 1 to 128 (IPv6), no row to hold
        SGCL_NOINLINE void check_penalties(const ssh::penalties& p) {
            for (duration d : {p.auth_failure, p.grace_exceeded, p.no_auth, p.threshold, p.max}) {
                if (d < duration::zero()) {
                    throw std::invalid_argument("net::ssh::server: penalties: a negative duration");
                }
            }
            if (p.ipv4_prefix < 1 || p.ipv4_prefix > 32) {
                throw std::invalid_argument("net::ssh::server: penalties: ipv4_prefix outside 1 to 32");
            }
            if (p.ipv6_prefix < 1 || p.ipv6_prefix > 128) {
                throw std::invalid_argument("net::ssh::server: penalties: ipv6_prefix outside 1 to 128");
            }
            if (p.max_addresses == 0) {
                throw std::invalid_argument("net::ssh::server: penalties: max_addresses zero (nullopt turns the penalty off)");
            }
        }

        ConnSettings conn_settings(const vector<string>& kex, const vector<string>& host_key, const vector<string>& ciphers, const vector<string>& macs, bool compression,
                                          uint64_t rekey_bytes, duration rekey_interval, duration keepalive, uint32_t max_packet) {
            ConnSettings s;
            auto take = [](const vector<string>& from, std::vector<std::string>& to) {
                if (!from.empty()) {
                    to.clear();
                    for (const auto& x : from) {
                        to.emplace_back(x.as_string_view());
                    }
                }
            };
            take(kex, s.prefs.kex);
            take(host_key, s.prefs.host_key);
            take(ciphers, s.prefs.ciphers);
            take(macs, s.prefs.macs);
            if (compression) {
                s.prefs.compression = {"zlib@openssh.com", "none"};
            }
            s.rekey_bytes = rekey_bytes ? rekey_bytes : uint64_t(1) << 30;
            s.rekey_interval = rekey_interval;
            s.keepalive_interval = keepalive;
            s.max_packet = std::max<uint32_t>(1024, std::min<uint32_t>(max_packet, 256 * 1024 - 1024));
            return s;
        }
    }

    server::server() noexcept
    : _impl(make_tracked<detail::ServerImpl>()) {
    }

    void server::close() const {
        _impl->shutting_down.store(true);
        _impl->close_listeners();
        // Every connection ended, then the first error rethrown (DESIGN
        // 1119, 1130): a wake that cannot start the workers has queued its
        // task, and the connections after it are ended here or by nobody
        async::detail::WakeWalk walk;
        for (auto& c : _impl->snapshot()) {
            walk([&c] { c->fail_with(io::error(io::errc::closed, "ssh", string(c->describe()))); });
        }
        if (auto hook = detail::server_close_test_hook.load(std::memory_order_relaxed)) [[unlikely]] {
            hook();
        }
        walk.rethrow();
    }

    auto server::_settings() const -> tracked_ptr<detail::ServerSettings> {
        for (const auto& k : host_keys) {   // an empty key: its logic_error at the serve's call, before a task (DESIGN 1100)
            if (!k) [[unlikely]] {
                io::detail::used_empty("net::ssh::private_key");
            }
        }
        tracked_ptr cfg = make_tracked<detail::ServerSettings>();
        cfg->conn = detail::conn_settings(kex, host_key_algorithms, ciphers, macs, compression, rekey_bytes, rekey_interval, keepalive_interval, max_packet);
        // the host key algorithms of the keys there are, in the module's order
        std::vector<std::string> hk;
        for (const auto& name : cfg->conn.prefs.host_key) {
            const detail::AlgInfo* a = detail::find_alg(name);
            if (!a) {
                continue;
            }
            bool have = false;
            for (const auto& k : host_keys) {
                if (detail::PrivateKeyAccess::key(k).kind != a->kind) {
                    continue;
                }
                if (!a->cert) {
                    have = true;
                    break;
                }
                for (const auto& c : host_certificates) {
                    auto cert = c.certificate();
                    have |= cert && cert->key == k.public_key();
                }
            }
            if (have) {
                hk.push_back(name);
            }
        }
        cfg->conn.prefs.host_key = hk;
        cfg->host_keys = host_keys;
        cfg->host_certificates = host_certificates;
        cfg->check_password = check_password;
        cfg->check_public_key = check_public_key;
        cfg->check_key_login = check_key_login;
        cfg->check_keyboard_interactive = check_keyboard_interactive;
        cfg->prompts = prompts;
        cfg->no_client_auth = no_client_auth;
        cfg->max_auth_tries = max_auth_tries > 0 ? max_auth_tries : 1;
        cfg->login_grace_time = login_grace_time;
        cfg->max_sessions = max_sessions;
        cfg->allow_direct_tcpip = allow_direct_tcpip;
        cfg->allow_tcpip_forward = allow_tcpip_forward;
        cfg->on_error = on_error;
        cfg->banner = banner;
        if (max_startups) {
            cfg->startups.emplace(max_startups);
        }
        if (max_connections) {
            cfg->connections.emplace(max_connections);
        }
        cfg->max_connections_per_user = max_connections_per_user;
        cfg->max_startups_per_address = max_startups_per_address;
        if (penalties) {
            detail::check_penalties(*penalties);
            cfg->penalty = penalties;
            cfg->penalties.threshold = std::chrono::nanoseconds(penalties->threshold).count();
            cfg->penalties.max = std::chrono::nanoseconds(penalties->max).count();
            cfg->penalties.cap = penalties->max_addresses;
        }
        {
            std::lock_guard<std::mutex> g(_impl->lock);
            cfg->handler = _impl->handler;
        }
        return cfg;
    }

    auto server::_co_serve(tracked_ptr<detail::ServerImpl> impl, tracked_ptr<detail::ServerSettings> cfg, net::listener l) noexcept -> async::task<expected<void, io::error>> {
        if (cfg->conn.prefs.host_key.empty()) {
            (void)l.close();
            co_return unexpected(io::error(std::make_error_code(std::errc::invalid_argument), "ssh serve", string("a server without a host key")));
        }
        if (impl->shutting_down.load()) {
            (void)l.close();
            co_return unexpected(net::detail::net_error(net::errc::server_closed, "ssh serve", l.local_endpoint().to_string()));
        }
        {
            std::lock_guard<std::mutex> g(impl->lock);
            impl->listeners.push_back(l);
        }
        if (impl->shutting_down.load()) {
            (void)l.close();
        }
        for (;;) {
            auto c = co_await l.async_accept();
            if (!c) {
                cfg->clear_penalties();   // the serve()'s rows freed at its end, none added after it (counted: RULES 3.6 e)
                if (impl->shutting_down.load()) {
                    co_return unexpected(net::detail::net_error(net::errc::server_closed, "ssh serve", l.local_endpoint().to_string()));
                }
                if (!async::detail::runtime_exiting()) {   // the end of the program (async/scheduler.h: runtime_exit) is no failure to report
                    cfg->report(string("accept: ") + c.error().message());
                }
                co_return unexpected(c.error());
            }
            // an address its penalty refuses (DESIGN 1485), past
            // max_connections, max_startups or the address's
            // max_startups_per_address: closed at once, nothing read or
            // sent, no key exchange made for it
            if (cfg->penalty) {
                const ip_address a = c->remote_endpoint().address().unmap();
                if ((a.is_v4() || a.is_v6()) && cfg->penalty_refuses(a)) {
                    (void)c->close();
                    continue;
                }
            }
            if (cfg->connections && !cfg->connections->try_enter()) {
                (void)c->close();
                continue;
            }
            if (cfg->startups && !cfg->startups->try_enter()) {
                (void)c->close();
                if (cfg->connections) {
                    cfg->connections->leave();
                }
                continue;
            }
            optional<ip_address> peer;
            if (cfg->max_startups_per_address) {
                const ip_address a = c->remote_endpoint().address().unmap();   // a client counts once, on a listener of both stacks or of IPv4 (DESIGN 1077)
                if (a.is_v4() || a.is_v6()) {   // a connection without an address (a Unix socket's) counts in none
                    if (!cfg->enter_address(a)) {
                        (void)c->close();
                        if (cfg->startups) {
                            cfg->startups->leave();
                        }
                        if (cfg->connections) {
                            cfg->connections->leave();
                        }
                        continue;
                    }
                    peer = a;
                }
            }
            impl->running.add();
            async::go(detail::serve_ssh(impl, cfg, *c, peer));
        }
    }

    auto server::_co_shutdown(tracked_ptr<detail::ServerImpl> impl) noexcept -> async::task<> {
        impl->shutting_down.store(true);
        impl->close_listeners();
        co_await impl->running;
    }

    void server::_set_handler(detail::SessionHandler out) {
        std::lock_guard<std::mutex> g(_impl->lock);
        _impl->handler = std::move(out);
    }
}

namespace sgcl::inline v1::net::ssh {
    namespace detail {
        bool ServerSettings::enter_user(std::string_view user) {
            std::lock_guard<std::mutex> g(places_lock);
            return users.enter(user, max_connections_per_user);
        }

        void ServerSettings::leave_user(std::string_view user) noexcept {
            std::lock_guard<std::mutex> g(places_lock);
            users.leave(user);
        }

        bool ServerSettings::penalty_refuses(const ip_address& a) {
            if (!penalty || penalty->exempt.contains(a)) {
                return false;
            }
            const ip_address key = penalty_key(a);
            const int64_t now = std::chrono::nanoseconds(sgcl::clock::now().time_since_epoch()).count();
            std::lock_guard<std::mutex> g(places_lock);
            return penalties.refused(key, now);
        }

        void ServerSettings::clear_penalties() noexcept {
            std::lock_guard<std::mutex> g(places_lock);
            penalties.end();   // a connection that ends after this adds no row (DESIGN 1485)
        }

        size_t ServerSettings::penalty_rows() {
            std::lock_guard<std::mutex> g(places_lock);
            return penalties.size();
        }

        void ServerSettings::penalise(const ip_address& a, duration d) {
            if (!penalty || penalty->exempt.contains(a)) {
                return;
            }
            const ip_address key = penalty_key(a);
            const int64_t now = std::chrono::nanoseconds(sgcl::clock::now().time_since_epoch()).count();
            std::lock_guard<std::mutex> g(places_lock);
            penalties.add(key, std::chrono::nanoseconds(d).count(), now);
        }

        ip_address ServerSettings::penalty_key(const ip_address& a) const {
            const int bits = a.is_v4() ? penalty->ipv4_prefix : penalty->ipv6_prefix;
            return ip_network(a, bits).masked().address();   // bits checked where serve() read them: in range
        }

        bool ServerSettings::enter_address(const ip_address& a) {
            std::lock_guard<std::mutex> g(places_lock);
            return addresses.enter(a, max_startups_per_address);
        }

        void ServerSettings::leave_address(const ip_address& a) noexcept {
            std::lock_guard<std::mutex> g(places_lock);
            addresses.leave(a);
        }

        void ServerSettings::report(const string& what) const {
            if (on_error) {
                // a hook of the log that throws never skips a connection's
                // cleanup (DESIGN 1144, as http's and dns's report)
                try {
                    on_error(what);
                } catch (...) {
                }
            } else {
                std::cerr << "ssh: " << what.as_string_view() << '\n';
            }
        }

        ServerConn::ServerConn(const net::connection& transport, const tracked_ptr<ServerSettings>& s) noexcept
        : SshConn(transport, false, s->conn)
        , cfg(s) {
        }

        bool ServerConn::host_key_of(const AlgInfo& alg, Bytes& blob) {
            return _key_of(alg, blob) != nullptr;
        }

        void ServerConn::track(const tracked_ptr<ServerSessionChannel>& s) {
            std::lock_guard<std::mutex> g(_fm);
            _live.push_back(s);
        }

        size_t ServerConn::_sessions() {
            std::lock_guard<std::mutex> g(_fm);
            return _live.size();
        }
    }

    auto server::async_serve(const net::listener& l) const -> async::task<expected<void, io::error>> {
        io::detail::held(l, "net::listener");   // an empty listener: its logic_error at the call, before a task (DESIGN 1100)
        return _co_serve(_impl, _settings(), l);
    }

    auto server::_co_serve_address(tracked_ptr<detail::ServerImpl> impl, tracked_ptr<detail::ServerSettings> cfg, string address) noexcept -> async::task<expected<void, io::error>> {
        auto l = co_await net::tcp::async_listen(address);
        if (!l) {
            co_return unexpected(l.error());
        }
        co_return co_await _co_serve(impl, cfg, *l);
    }
}
