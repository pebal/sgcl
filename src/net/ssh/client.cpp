//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/ssh/client.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/channel.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/select.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/connection_buffer.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/text_checks.h>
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
#include <sgcl/io/file.h>
#include <sgcl/io/os.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/writer.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/detail/fd.h>
#include <sgcl/net/error.h>
#include <sgcl/net/ip.h>
#include <sgcl/net/ip_set.h>
#include <sgcl/net/socket.h>
#include <sgcl/net/socks5.h>
#include <sgcl/net/ssh/config.h>
#include <sgcl/net/ssh/keys.h>
#include <sgcl/net/ssh/types.h>
#include <src/core/detail/counted_memory.h>
#include <src/crypto/detail/key_gate.h>
#include <src/net/ssh/detail/channel_io.h>
#include <src/net/ssh/detail/conn.h>
#include <src/net/ssh/detail/keys.h>
#include <src/net/ssh/detail/wire.h>

#include <sgcl/net/ssh/client.h>
#include <sgcl/net/ssh/agent.h>
#include <sgcl/io/exec.h>
#include <src/net/connection_state.h>
#include <src/net/socks5_server_state.h>
#include <src/net/ssh/agent_state.h>
#include <src/net/ssh/detail/channel_io_state.h>
#include <src/net/ssh/client_state.h>
#include <src/net/ssh/keys_state.h>
#include <mutex>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::net::ssh {
    namespace detail {
        // A login's signature by the program's key (publickey): made under a
        // use of the key, in a plain frame of its own (the use never spans a
        // co_await); cannot: the key signs no such algorithm; closed: the
        // key's close() came first (DESIGN 1101); failed: RSA's fault check
        enum class AuthSign : uint8_t { made, cannot, closed, failed };

        SGCL_NOINLINE AuthSign auth_sign(const private_key& key, std::string_view sig_alg, const Bytes& data, Bytes& sig) noexcept {
            const PrivateKeyState& st = PrivateKeyAccess::state(key);
            const crypto::detail::KeyUse<const PrivateKeyState> use(st);
            if (!use) {
                return AuthSign::closed;
            }
            const KeyPair& kp = *st.key;
            if (!kp.can_sign(sig_alg)) {
                return AuthSign::cannot;
            }
            return kp.try_sign(sig_alg, data.data(), data.size(), sig) ? AuthSign::made : AuthSign::failed;
        }

        async::task<expected<string, io::error>> co_auth_next(tracked_ptr<SshConn> c, function<void(const string&)> banner) noexcept {
            for (;;) {
                auto m = co_await c->auth_inbox.receive();
                if (!m) {
                    co_return fail(c->current_error());
                }
                if (!m->empty() && uint8_t(m->data()[0]) == MsgUserauthBanner) {
                    // the server's text for a person (RFC 4252 §5.4), to the
                    // program's callback when it has one
                    Reader r(reinterpret_cast<const uint8_t*>(m->data()) + 1, m->size() - 1);
                    Span text = r.string();
                    if (r.ok() && banner) {
                        banner(string(text.view()));
                    }
                    continue;
                }
                co_return std::move(*m);
            }
        }

        AuthMethods auth_methods(const string& m, bool& partial) {
            Reader r(reinterpret_cast<const uint8_t*>(m.data()) + 1, m.size() - 1);
            AuthMethods out;
            for (auto n : r.name_list()) {
                out.emplace_back(n);
            }
            partial = r.boolean();
            return out;
        }

        std::string_view auth_alg(const SshConn& c, const ssh::public_key& key) {
            ParsedKey pk;
            const string& blob = PublicKeyAccess::blob(key);
            parse_key(reinterpret_cast<const uint8_t*>(blob.data()), blob.size(), pk);
            if (pk.key.kind == KeyKind::rsa) {
                const bool has512 = contains_name(c.server_sig_algs, "rsa-sha2-512");
                const bool has256 = contains_name(c.server_sig_algs, "rsa-sha2-256");
                if (!has512 && has256) {
                    return pk.cert ? "rsa-sha2-256-cert-v01@openssh.com" : "rsa-sha2-256";
                }
                return pk.cert ? "rsa-sha2-512-cert-v01@openssh.com" : "rsa-sha2-512";
            }
            return pk.cert ? cert_name(pk.key.kind) : key_name(pk.key.kind);
        }

        Bytes auth_signed_data(const Bytes& session_id, std::string_view user, std::string_view alg, const string& blob) {
            Bytes d;
            Writer w(d);
            w.string(session_id);
            w.u8(MsgUserauthRequest).string(user).string("ssh-connection").string("publickey").boolean(true).string(alg).string(blob.as_string_view());
            return d;
        }

        async::task<expected<void, io::error>> co_client_auth(tracked_ptr<SshConn> c, ClientAuth a) noexcept {
            {
                Bytes b;
                Writer w(b);
                w.u8(MsgServiceRequest).string("ssh-userauth");
                auto s = co_await SshConn::co_send(c, std::move(b));
                if (!s) {
                    co_return fail(s);
                }
                auto m = co_await co_auth_next(c, a.banner);
                if (!m) {
                    co_return fail(m);
                }
                if (m->empty() || uint8_t(m->data()[0]) != MsgServiceAccept) {
                    co_return fail(c->protocol_error("ssh-userauth was not accepted"));
                }
            }
            // rules-lint: ok the program's user, held for the call it awaits
            const std::string user(a.user.as_string_view());
            auto request = [&](std::string_view method) {
                Bytes b;
                Writer w(b);
                w.u8(MsgUserauthRequest).string(user).string("ssh-connection").string(method);
                return b;
            };
            // none: the methods the server takes (its name-list, up to its
            // packet's 256 KiB, counted: auth_methods)
            AuthMethods methods;
            {
                auto s = co_await SshConn::co_send(c, request("none"));
                if (!s) {
                    co_return fail(s);
                }
                auto m = co_await co_auth_next(c, a.banner);
                if (!m) {
                    co_return fail(m);
                }
                const uint8_t t = m->empty() ? 0 : uint8_t(m->data()[0]);
                if (t == MsgUserauthSuccess) {
                    co_return expected<void, io::error>();
                }
                if (t != MsgUserauthFailure) {
                    co_return fail(c->protocol_error("an unexpected authentication answer"));
                }
                bool partial;
                methods = auth_methods(*m, partial);
            }
            // rules-lint: ok short: the methods tried
            std::string tried;
            auto offered = [&](std::string_view m) { return contains_name(methods, m); };
            // the answer of one attempt: true success, false failure (the
            // methods taken from it), or the connection's error
            auto outcome = [&](const string& m, bool& success) -> optional<io::error> {
                const uint8_t t = m.empty() ? 0 : uint8_t(m.data()[0]);
                if (t == MsgUserauthSuccess) {
                    success = true;
                    return nullopt;
                }
                if (t == MsgUserauthFailure) {
                    bool partial;
                    methods = auth_methods(m, partial);
                    success = false;
                    return nullopt;
                }
                return c->protocol_error("an unexpected authentication answer");
            };
            // publickey: each key signed and sent (no query first)
            for (const auto& k : a.keys) {
                if (!offered("publickey")) {
                    break;
                }
                const std::string_view alg = auth_alg(*c, k.key);
                const string& blob = PublicKeyAccess::blob(k.key);
                // rules-lint: ok short: a signature's data
                Bytes data = auth_signed_data(c->session_id, user, alg, blob);
                // rules-lint: ok short: a signature
                Bytes sig;
                const std::string_view sig_alg = find_alg(alg) ? find_alg(alg)->signature : alg;
                if (k.priv) {
                    const AuthSign signed_by = auth_sign(*k.priv, sig_alg, data, sig);
                    if (signed_by == AuthSign::cannot) {
                        continue;
                    }
                    if (signed_by == AuthSign::closed) {
                        co_return fail(io::error(io::errc::closed, "ssh", string(c->describe() + ": the private key " + std::string(alg) + " is closed")));
                    }
                    if (signed_by == AuthSign::failed) {
                        co_return fail(ssh_error(net::errc::ssh_auth_failed, c->describe() + ": the key " + std::string(alg) +
                                                                                 " did not sign (its RSA signature did not verify with its public key: a fault in the computation)"));
                    }
                } else if (k.from_agent && a.agent) {
                    uint32_t flags = sig_alg == "rsa-sha2-256" ? AgentRsaSha256 : sig_alg == "rsa-sha2-512" ? AgentRsaSha512 : 0;
                    auto s = co_await co_agent_sign(AgentAccess::state(*a.agent), blob, bytes_of(data), flags);
                    if (!s) {
                        continue;
                    }
                    sig = std::move(*s);
                } else {
                    continue;
                }
                Bytes b = request("publickey");
                Writer w(b);
                w.boolean(true).string(alg).string(blob.as_string_view()).string(sig);
                auto s = co_await SshConn::co_send(c, std::move(b));
                if (!s) {
                    co_return fail(s);
                }
                auto m = co_await co_auth_next(c, a.banner);
                if (!m) {
                    co_return fail(m);
                }
                bool success;
                if (auto e = outcome(*m, success)) {
                    co_return fail(*e);
                }
                if (success) {
                    co_return expected<void, io::error>();
                }
                tried = "publickey";
            }
            // keyboard-interactive (RFC 4256): the questions answered by the
            // program's callback
            if (a.keyboard_interactive && offered("keyboard-interactive")) {
                Bytes b = request("keyboard-interactive");
                Writer w(b);
                w.string("").string("");
                auto s = co_await SshConn::co_send(c, std::move(b));
                if (!s) {
                    co_return fail(s);
                }
                for (;;) {
                    auto m = co_await co_auth_next(c, a.banner);
                    if (!m) {
                        co_return fail(m);
                    }
                    const uint8_t t = m->empty() ? 0 : uint8_t(m->data()[0]);
                    if (t != MsgUserauth60) {
                        bool success;
                        if (auto e = outcome(*m, success)) {
                            co_return fail(*e);
                        }
                        if (success) {
                            co_return expected<void, io::error>();
                        }
                        tried += tried.empty() ? "keyboard-interactive" : ", keyboard-interactive";
                        break;
                    }
                    Reader r(reinterpret_cast<const uint8_t*>(m->data()) + 1, m->size() - 1);
                    Span name = r.string();
                    Span instruction = r.string();
                    (void)r.string();
                    uint32_t count = r.u32();
                    if (count > 64) {
                        co_return fail(c->protocol_error("too many keyboard-interactive prompts"));
                    }
                    vector<prompt> prompts;
                    for (uint32_t i = 0; i < count && r.ok(); ++i) {
                        Span text = r.string();
                        bool echo = r.boolean();
                        prompts.push_back(prompt{string(text.view()), echo});
                    }
                    if (!r.ok()) {
                        co_return fail(c->protocol_error("a malformed keyboard-interactive request"));
                    }
                    // the answers are secrets (RULES 3.17): written into the
                    // response, then zeroed before the send suspends, the
                    // response itself zeroed once sealed
                    vector<crypto::secret_text> answers = a.keyboard_interactive(string(name.view()), string(instruction.view()), prompts);
                    // rules-lint: ok the program's answers, held for the call it awaits
                    Bytes resp;
                    size_t size = 5;
                    for (const auto& x : answers) {
                        size += 4 + x.size();
                    }
                    resp.reserve(size);   // one block: no copy of the answers left behind by a growth
                    Writer rw(resp);
                    rw.u8(MsgUserauthInfoResponse).u32(uint32_t(answers.size()));
                    for (auto& x : answers) {
                        rw.string(x.as_string_view());
                        x.clear();
                    }
                    auto s2 = co_await SshConn::co_send_parts(c, std::move(resp), nullptr, 0, true);   // the answers zeroed once sealed
                    if (!s2) {
                        co_return fail(s2);
                    }
                }
            }
            // password
            if (!a.password.empty() && offered("password")) {
                Bytes b = request("password");
                Writer w(b);
                w.boolean(false).string(a.password.as_string_view());
                a.password.clear();   // in the packet now, which is zeroed once sealed; the attempt's answer decides the rest
                auto s = co_await SshConn::co_send_parts(c, std::move(b), nullptr, 0, true);   // zeroed once sealed
                if (!s) {
                    co_return fail(s);
                }
                auto m = co_await co_auth_next(c, a.banner);
                if (!m) {
                    co_return fail(m);
                }
                bool success = false;
                if (!m->empty() && uint8_t(m->data()[0]) == MsgUserauth60) {
                    success = false;   // a password change asked for: not done here
                } else if (auto e = outcome(*m, success)) {
                    co_return fail(*e);
                }
                if (success) {
                    co_return expected<void, io::error>();
                }
                tried += tried.empty() ? "password" : ", password";
            }
            std::string offered_list;
            for (const auto& m : methods) {
                offered_list += offered_list.empty() ? m : "," + m;
            }
            co_return fail(ssh_error(net::errc::ssh_auth_failed, c->describe() + ": no method succeeded (tried: " + (tried.empty() ? std::string("none") : tried) +
                                                                     "; the server takes: " + offered_list + ")"));
        }
    }

    auto session::async_set_env(string_view name, string_view value) const -> async::task<expected<void, io::error>> {
        detail::Bytes b;
        detail::Writer w(b);
        w.string(name).string(value);   // copied into the request before the task starts
        return _request("env", std::move(b));
    }

    auto session::async_request_pty(const ssh::pty& p) const -> async::task<expected<void, io::error>> {
        detail::Bytes b;
        detail::Writer w(b);
        w.string(p.term.as_string_view()).u32(p.columns).u32(p.rows).u32(p.width_pixels).u32(p.height_pixels);
        size_t at = w.begin_string();
        for (const auto& m : p.modes) {
            w.u8(m.first).u32(m.second);
        }
        w.u8(0);   // TTY_OP_END
        w.end_string(at);
        return _request("pty-req", std::move(b));
    }

    auto session::async_exec(string_view command) const -> async::task<expected<void, io::error>> {
        detail::Bytes b;
        detail::Writer w(b);
        w.string(command);   // copied into the request before the task starts
        return _start("exec", std::move(b));
    }

    auto session::async_subsystem(string_view name) const -> async::task<expected<void, io::error>> {
        detail::Bytes b;
        detail::Writer w(b);
        w.string(name);   // copied into the request before the task starts
        return _start("subsystem", std::move(b));
    }

    auto session::async_window_change(uint32_t columns, uint32_t rows) const -> async::task<expected<void, io::error>> {
        detail::Bytes b;
        detail::Writer w(b);
        w.u32(columns).u32(rows).u32(0).u32(0);
        const auto& c = _held();
        return detail::SshConn::co_channel_request(c->conn, tracked_ptr<detail::ChannelImpl>(c), "window-change", false, std::move(b));
    }

    auto session::async_signal(string_view name) const -> async::task<expected<void, io::error>> {
        detail::Bytes b;
        detail::Writer w(b);
        w.string(name);   // copied into the request before the task starts
        const auto& c = _held();
        return detail::SshConn::co_channel_request(c->conn, tracked_ptr<detail::ChannelImpl>(c), "signal", false, std::move(b));
    }

    auto session::input() const -> io::writer {
        return detail::writer_of(tracked_ptr<detail::ChannelImpl>(_held()), 0);
    }

    auto session::output() const -> io::reader {
        return detail::reader_of(tracked_ptr<detail::ChannelImpl>(_held()), 0);
    }

    auto session::error_output() const -> io::reader {
        return detail::reader_of(tracked_ptr<detail::ChannelImpl>(_held()), 1);
    }

    auto session::async_close_input() const -> async::task<expected<void, io::error>> {
        const auto& c = _held();
        return detail::SshConn::co_channel_eof(c->conn, tracked_ptr<detail::ChannelImpl>(c));
    }

    auto session::close() const -> expected<void, io::error> {
        const auto& c = _held();
        c->conn->close_channel(tracked_ptr<detail::ChannelImpl>(c));
        return {};
    }

    auto session::_request(const char* name, detail::Bytes extra) const -> async::task<expected<void, io::error>> {
        const auto& c = _held();
        return detail::SshConn::co_channel_request(c->conn, tracked_ptr<detail::ChannelImpl>(c), name, true, std::move(extra));
    }

    // rules-lint: ok the program's request data, held for the call it awaits
    auto session::_co_start(tracked_ptr<detail::SessionChannel> c, std::string name, detail::Bytes extra) noexcept -> async::task<expected<void, io::error>> {
        auto* cc = static_cast<detail::ClientConn*>(c->conn.get());
        if (cc->forward_agent && !c->agent_requested) {
            c->agent_requested = true;
            cc->agent_asked.store(true);
            (void)co_await detail::SshConn::co_channel_request(c->conn, tracked_ptr<detail::ChannelImpl>(c), "auth-agent-req@openssh.com", true, detail::Bytes());
        }
        co_return co_await detail::SshConn::co_channel_request(c->conn, tracked_ptr<detail::ChannelImpl>(c), name, true, std::move(extra));
    }

    auto session::_co_wait(tracked_ptr<detail::SessionChannel> c, bool discard) noexcept -> async::task<expected<exit_status, io::error>> {
        {
            std::lock_guard<std::mutex> g(c->m);
            if (discard && !c->discard) {
                c->discard = true;
                // what waits unread is dropped, its window given back
                // (posted under the channel's lock: never after our CLOSE);
                // nothing is read from here on: the blocks zeroed and given
                // back (DESIGN 1402)
                uint32_t adjust = 0;
                for (int s = 0; s < 2; ++s) {
                    adjust += uint32_t(c->in[s].size() - c->in_pos[s]);
                    detail::wipe_block(c->in[s]);
                    c->in_pos[s] = 0;
                }
                adjust += c->consumed;
                c->consumed = 0;
                if (adjust && !c->close_out && !c->close_in) {
                    c->local_window += adjust;   // the peer's view: the window it gets back is ours again
                    detail::Bytes b;
                    detail::Writer w(b);
                    w.u8(detail::MsgChannelWindowAdjust).u32(c->remote_id).u32(adjust);
                    // rules-lint: ok no run takes post's way to the channel's lock: its inline flush passes `refused` to _start_out, where a refused write returns before _out_done and a taken one gives _out_done no error, so fail_with runs only in _fail_soon's task, which holds no channel's lock (DESIGN 1433)
                    c->conn->post(std::move(b));
                }
            }
        }
        for (;;) {
            tracked_ptr<async::detail::ChannelState<void>> r;
            {
                std::lock_guard<std::mutex> g(c->m);
                if (c->close_in) {
                    exit_status s;
                    if (c->exit_status) {
                        s.code = int(*c->exit_status);
                    }
                    s.signal = string(c->exit_signal);
                    s.core_dumped = c->core_dumped;
                    s.message = string(c->exit_message);
                    co_return s;
                }
                if (c->conn_gone) {
                    co_return unexpected(c->conn->current_error());
                }
                r = c->rearm_locked();
            }
            co_await r->receive();
        }
    }

    namespace detail {
        SGCL_NOINLINE io::error user_known_hosts_error(const io::error& e) {
            const bool line = e.code() == net::errc::invalid_known_hosts;
            return io::error(e.code(), "ssh connect",
                             string::concat(line ? e.path().as_string_view() : e.message().as_string_view(),
                                            line ? std::string_view("; the user's known_hosts, read when the options set no known_hosts, does not load: fix or remove that line, or give the options a known_hosts")
                                                 : std::string_view("; the user's known_hosts, read when the options set no known_hosts, does not load: make it readable, or give the options a known_hosts")));
        }

        // The ProxyJumps a configuration's chain follows past its first hop
        // (DESIGN 1213), 9 hops in all
        constexpr int MaxJumpDepth = 8;

        // The error of a chain past MaxJumpDepth (DESIGN 1485): the hop that
        // names a further ProxyJump, and the chain's length, the hop's name
        // escaped as text from a file is; built on the failure path alone
        SGCL_NOINLINE io::error past_jump_limit(const string& hop, size_t hops) {
            return net::detail::net_error(net::errc::invalid_ssh_config, "ssh ProxyJump",
                                          string::concat(sgcl::detail::escape_controls(hop.as_string_view()), ": hop ", std::to_string(hops),
                                                         " of the chain names a further ProxyJump; a chain follows ", std::to_string(MaxJumpDepth),
                                                         " ProxyJumps past its first hop, ", std::to_string(MaxJumpDepth + 1), " hops in all"));
        }

        optional<JumpHop> parse_hop(std::string_view spec) {
            JumpHop h;
            if (spec.starts_with("ssh://")) {
                spec.remove_prefix(6);
            }
            if (auto at = spec.rfind('@'); at != std::string_view::npos) {
                h.user = string(spec.substr(0, at));
                spec.remove_prefix(at + 1);
            }
            std::string_view host = spec, port;
            if (spec.starts_with('[')) {
                auto close = spec.find(']');
                if (close == std::string_view::npos) {
                    return nullopt;
                }
                host = spec.substr(1, close - 1);
                std::string_view rest = spec.substr(close + 1);
                if (!rest.empty()) {
                    if (rest.front() != ':') {
                        return nullopt;
                    }
                    port = rest.substr(1);
                }
            } else if (auto colon = spec.find(':'); colon != std::string_view::npos) {
                if (spec.find(':', colon + 1) != std::string_view::npos) {
                    return nullopt;   // an IPv6 address without its brackets
                }
                host = spec.substr(0, colon);
                port = spec.substr(colon + 1);
            }
            if (host.empty()) {
                return nullopt;
            }
            h.host = string(host);
            if (!port.empty()) {
                unsigned v = 0;
                if (port.size() > 5) {
                    return nullopt;
                }
                for (char c : port) {
                    if (c < '0' || c > '9') {
                        return nullopt;
                    }
                    v = v * 10 + unsigned(c - '0');
                }
                if (v == 0 || v > 65535) {
                    return nullopt;
                }
                h.port = uint16_t(v);
                h.port_given = true;
            }
            return h;
        }

        string hop_address(std::string_view host, uint16_t port) {
            std::string out;
            if (host.find(':') != std::string_view::npos) {
                out = "[" + std::string(host) + "]";
            } else {
                out = std::string(host);
            }
            out += ':';
            out += std::to_string(port);
            return string(std::string_view(out));
        }

        bool shell_safe_name(std::string_view s, bool user) noexcept {
            if (!s.empty() && s.front() == '-') {
                return false;
            }
            for (size_t i = 0; i < s.size(); ++i) {
                const char ch = s[i];
                const uint8_t c = uint8_t(ch);
                if (c < 0x20 || c == 0x7F || std::string_view("'\"`;&<>|(){}").find(ch) != std::string_view::npos) {
                    return false;
                }
                if (!user && (ch == ' ' || std::string_view("$\\*?!#~").find(ch) != std::string_view::npos)) {
                    return false;
                }
                if (user && ((ch == ' ' && i + 1 < s.size() && s[i + 1] == '-') || (ch == '\\' && i + 1 == s.size()) || (ch == '$' && i + 1 < s.size()) ||
                             std::string_view("*?[~").find(ch) != std::string_view::npos)) {
                    return false;
                }
            }
            return true;
        }

        optional<io::error> check_shell_safe(std::string_view spec, std::string_view what) {
            std::string_view host = spec, user;
            if (auto at = spec.rfind('@'); at != std::string_view::npos) {
                user = spec.substr(0, at);
                host = spec.substr(at + 1);
            }
            if (host.empty() || !shell_safe_name(host, false) || !shell_safe_name(user, true)) {
                return net::detail::net_error(net::errc::invalid_address, string(what), string(printable(spec)));
            }
            return nullopt;
        }

        expected<net::connection, io::error> proxy_command_dial(const string& command) {
            int fds[2];
            if (::socketpair(AF_UNIX, SOCK_STREAM, 0, fds) != 0) {
                return unexpected(net::detail::system_error(errno, "ProxyCommand", command));
            }
            if (!net::detail::prepare_socket(fds[0])) {
                int e = errno;
                ::close(fds[0]);
                ::close(fds[1]);
                return unexpected(net::detail::system_error(e, "ProxyCommand", command));
            }
            io::file child = io::from_fd(fds[1], string("ProxyCommand"));
            io::command c("/bin/sh", "-c", string(std::string("exec ") + std::string(command.as_string_view())));
            c.in = io::reader(child);
            c.out = io::writer(child);
            auto started = c.start();
            (void)child.close();   // the child has it now
            if (!started) {
                ::close(fds[0]);
                return unexpected(started.error());
            }
            async::go(reap(std::move(c)));
            return net::detail::ConnectionAccess::make(tracked_ptr<net::detail::ConnImpl>(make_tracked<net::detail::SocketConn>(fds[0], false, endpoint(), endpoint(), string("proxy command"))));
        }
    }

    auto client::close() const -> expected<void, io::error> {
        const auto& c = _held();
        c->fail_with(io::error(io::errc::closed, "ssh", string(c->describe())));
        return {};
    }

    bool client::is_closed() const {
        return _held()->failed.load();
    }

    auto client::host_key() const -> ssh::public_key {
        const auto& c = _held();
        return detail::PublicKeyAccess::make(c->host_key_blob.data(), c->host_key_blob.size());
    }

    auto client::server_version() const -> string {
        return string(_held()->peer_version);
    }

    auto client::user() const -> string {
        return _held()->user;
    }

    auto client::_auth_of(options o) noexcept -> async::task<detail::ClientAuth> {
            detail::ClientAuth a;
            a.user = o.user;
            if (a.user.empty()) {
                auto u = io::getenv(string("USER"));
                a.user = u ? *u : string();
            }
            vector<ssh::private_key> keys = o.keys;
            if (keys.empty()) {
                auto home = io::getenv(string("HOME"));
                if (home) {
                    for (const char* name : {"id_ed25519", "id_ecdsa", "id_rsa"}) {
                        auto k = ssh::private_key::load(string(std::string(home->as_string_view()) + "/.ssh/" + name));
                        if (k) {
                            keys.push_back(*k);
                        }
                    }
                }
            }
            for (const auto& k : keys) {
                ssh::public_key pub = k.public_key();
                for (const auto& cert : o.certificates) {
                    auto c = cert.certificate();
                    if (c && c->key == pub) {
                        a.keys.push_back(detail::AuthKey{cert, k, false});
                    }
                }
                a.keys.push_back(detail::AuthKey{pub, k, false});
            }
            if (o.agent && io::getenv(string("SSH_AUTH_SOCK"))) {
                auto ag = co_await ssh::agent::async_connect();
                if (ag) {
                    auto listed = co_await ag->async_list();
                    if (listed) {
                        for (const auto& k : *listed) {
                            bool dup = false;
                            for (const auto& x : a.keys) {
                                dup |= x.key == k;
                            }
                            if (!dup) {
                                a.keys.push_back(detail::AuthKey{k, nullopt, true});
                            }
                        }
                        a.agent = *ag;
                    }
                }
            }
            a.password = std::move(o.password);   // the options are this call's copy: the one secret moves on
            a.keyboard_interactive = o.keyboard_interactive;
            a.banner = o.banner;
            co_return a;
        }

    void client::_for_hop(const options& base, const string& address, options& x) {
        _as_hop(x);
        if (base.jump_options) {
            auto dial = x.dial;
            base.jump_options(address, x);
            x.dial = dial;
            x.jump.clear();
            x.forward_agent = false;
            x.jump_options = {};
        }
    }

    async::task<expected<client, io::error>> client::_co_jump(string address, options o) noexcept {
        vector<string> addresses;
        vector<options> each;
        for (auto& spec : o.jump) {
            auto h = detail::parse_hop(spec.as_string_view());
            if (!h) {
                co_return unexpected(net::detail::net_error(net::errc::invalid_address, "ssh jump", spec));
            }
            options x = o;
            x.jump.clear();
            if (!each.empty()) {
                x.dial = {};
            }
            if (!h->user.empty()) {
                x.user = h->user;
            }
            const string hop = detail::hop_address(h->host.as_string_view(), h->port);
            _for_hop(o, hop, x);
            addresses.push_back(hop);
            each.push_back(std::move(x));
        }
        options x = o;
        x.jump.clear();
        x.jump_options = {};
        x.dial = {};
        addresses.push_back(address);
        each.push_back(std::move(x));
        co_return co_await _co_through(std::move(addresses), std::move(each));
    }

    async::task<expected<client, io::error>> client::_co_through(vector<string> addresses, vector<options> each) noexcept {
        vector<tracked_ptr<detail::ClientConn>> chain;
        auto close_chain = [&chain] {
            for (size_t i = chain.size(); i-- > 0;) {
                chain[i]->fail_with(io::error(io::errc::closed, "ssh", string(chain[i]->describe())));
            }
        };
        optional<client> prev;
        for (size_t i = 0; i < addresses.size(); ++i) {
            net::connection transport;
            if (prev) {
                auto t = co_await prev->async_dial(addresses[i]);
                if (!t) {
                    close_chain();
                    co_return unexpected(t.error());
                }
                transport = *t;
            }
            auto c = co_await _co_connect(addresses[i], transport, each[i]);
            if (!c) {
                close_chain();
                co_return unexpected(c.error());
            }
            if (i + 1 < addresses.size()) {
                chain.push_back(c->_c);
            }
            prev = *c;
        }
        prev->_c->hops = chain;
        co_return *prev;
    }

    auto client::_options_for(const options& base, const host_config& h, bool target) -> options {
        options x = base;
        x.jump.clear();
        if (!target || x.user.empty()) {
            x.user = h.user;
        }
        if (base.keys.empty() && !h.identity_files.empty()) {
            for (auto& f : h.identity_files) {
                if (auto k = ssh::private_key::load(f)) {
                    x.keys.push_back(*k);
                }
            }
        }
        return x;
    }

    // A ProxyJump's first hop and the chain its configuration names before
    // it, 8 hops at most past depth: a loop, not a call a hop (DESIGN 545,
    // 1213). The hops are resolved from this one down the chain, then put
    // from the deepest up, each one's further hops after the hops before it
    // (the order and the errors of the calls before). A hop past the limit
    // whose configuration names a further ProxyJump ends the attempt with
    // invalid_ssh_config before anything is dialled (DESIGN 1485): dialling
    // it without its ProxyJump would reach, from this host, a host the
    // configuration reaches only through a bastion
    auto client::_expand_first(const ssh::config& c, std::string_view spec, const options& base, vector<string>& addresses, vector<options>& each, int depth) -> optional<io::error> {
        struct Hop {
            options x;
            string address;
            vector<string> jumps;   // its configuration's ProxyJump, when followed
        };
        vector<Hop> chain;
        string at = string(spec);
        for (;;) {
            auto h = detail::parse_hop(at.as_string_view());
            if (!h) {
                return net::detail::net_error(net::errc::invalid_address, "ssh ProxyJump", at);
            }
            auto resolved = c.resolve(h->user.empty() ? h->host : string::concat(h->user, '@', h->host));
            if (!resolved) {
                return resolved.error();   // a name, a user or an expansion past its limit
            }
            host_config& hc = *resolved;
            if (hc.host_name.empty()) {
                return net::detail::net_error(net::errc::invalid_address, "ssh ProxyJump", at);   // no host name
            }
            if (h->port_given) {
                hc.port = h->port;
            }
            options x = _options_for(base, hc, false);
            const string hop = detail::hop_address(hc.host_name.as_string_view(), hc.port);
            _for_hop(base, hop, x);
            if (!hc.proxy_jump.empty() && depth >= detail::MaxJumpDepth) {
                return detail::past_jump_limit(at, chain.size() + 1);
            }
            const bool follow = !hc.proxy_jump.empty();
            if (follow) {
                x.dial = {};
            } else if (!hc.proxy_command.empty() && !base.dial) {
                string command = hc.proxy_command;
                x.dial = [command](const string&, async::stop_token) {
                    return detail::co_proxy_command(command);
                };
            }
            chain.push_back(Hop{std::move(x), hop, follow ? hc.proxy_jump : vector<string>()});
            if (!follow) {
                break;
            }
            at = hc.proxy_jump[0];
            ++depth;
        }
        for (size_t k = chain.size(); k-- > 0;) {
            Hop& h = chain[k];
            for (size_t i = 1; i < h.jumps.size(); ++i) {
                if (auto e = _expand_rest(c, h.jumps[i].as_string_view(), base, addresses, each)) {
                    return e;
                }
            }
            addresses.push_back(h.address);
            each.push_back(std::move(h.x));
        }
        return nullopt;
    }

    auto client::_expand_rest(const ssh::config& c, std::string_view spec, const options& base, vector<string>& addresses, vector<options>& each) -> optional<io::error> {
        auto h = detail::parse_hop(spec);
        if (!h) {
            return net::detail::net_error(net::errc::invalid_address, "ssh ProxyJump", string(spec));
        }
        auto resolved = c.resolve(h->user.empty() ? h->host : string::concat(h->user, '@', h->host));
        if (!resolved) {
            return resolved.error();
        }
        host_config& hc = *resolved;
        if (hc.host_name.empty()) {
            return net::detail::net_error(net::errc::invalid_address, "ssh ProxyJump", string(spec));   // no host name
        }
        if (h->port_given) {
            hc.port = h->port;
        }
        options x = _options_for(base, hc, false);
        x.dial = {};
        const string hop = detail::hop_address(hc.host_name.as_string_view(), hc.port);
        _for_hop(base, hop, x);
        addresses.push_back(hop);
        each.push_back(std::move(x));
        return nullopt;
    }

    async::task<expected<client, io::error>> client::_co_connect_config(string host, ssh::config c, options o) noexcept {
        // the program's names, which a ProxyCommand's tokens may put into
        // a shell's line (the configuration's own are taken as written)
        if (auto e = detail::check_shell_safe(host.as_string_view(), "ssh connect")) {
            co_return unexpected(*e);
        }
        for (const auto& spec : o.jump) {
            if (auto e = detail::check_shell_safe(spec.as_string_view().starts_with("ssh://") ? spec.as_string_view().substr(6) : spec.as_string_view(), "ssh jump")) {
                co_return unexpected(*e);
            }
        }
        auto resolved = c.resolve(host);
        if (!resolved) {
            co_return unexpected(resolved.error());   // a name, a user or an expansion past its limit
        }
        host_config& hc = *resolved;
        if (hc.host_name.empty()) {
            co_return unexpected(net::detail::net_error(net::errc::invalid_address, "ssh connect", host));   // no host name ("", HostName "")
        }
        options x = _options_for(o, hc, true);
        const string address = detail::hop_address(hc.host_name.as_string_view(), hc.port);
        vector<string> jumps = o.jump.empty() ? hc.proxy_jump : o.jump;
        if (!jumps.empty()) {
            vector<string> addresses;
            vector<options> each;
            if (auto e = _expand_first(c, jumps[0].as_string_view(), o, addresses, each, 0)) {
                co_return unexpected(*e);
            }
            for (size_t i = 1; i < jumps.size(); ++i) {
                if (auto e = _expand_rest(c, jumps[i].as_string_view(), o, addresses, each)) {
                    co_return unexpected(*e);
                }
            }
            x.dial = {};
            addresses.push_back(address);
            each.push_back(std::move(x));
            co_return co_await _co_through(std::move(addresses), std::move(each));
        }
        if (!hc.proxy_command.empty() && !x.dial) {
            auto t = detail::proxy_command_dial(hc.proxy_command);
            if (!t) {
                co_return unexpected(t.error());
            }
            co_return co_await _co_connect(address, *t, std::move(x));
        }
        co_return co_await _co_connect(address, net::connection(), std::move(x));
    }

    async::task<expected<client, io::error>> client::_co_connect(string address, net::connection transport, options o) noexcept {
        if (!transport && !o.jump.empty()) {
            co_return co_await _co_jump(std::move(address), std::move(o));
        }
        const time_point deadline = o.timeout > duration::zero() ? sgcl::clock::now() + o.timeout : time_point();
        if (o.stop.stop_requested()) {
            if (transport) {
                (void)transport.close();
            }
            co_return unexpected(net::detail::system_error(ECANCELED, "ssh", address));
        }
        if (!transport) {
            if (o.dial) {
                auto c = co_await o.dial(address, o.stop);
                if (!c) {
                    co_return unexpected(c.error());
                }
                transport = *c;
            } else {
                auto c = co_await net::detail::dial(address, o.stop, deadline);
                if (!c) {
                    co_return unexpected(c.error());
                }
                transport = *c;
            }
        }
        tracked_ptr conn = make_tracked<detail::ClientConn>(transport, _settings(o));
        conn->address = address;
        conn->known = o.known_hosts;
        conn->host_key_callback = o.host_key_callback;
        conn->ignore_host_key = o.insecure_ignore_host_key;
        conn->forward_agent = o.forward_agent;
        transport.set_deadline(deadline);
        tracked_ptr done = make_tracked<async::detail::ChannelState<void>>();
        if (o.stop.stop_possible()) {
            async::go(_watch_stop(conn, o.stop, done));
        }
        auto r = co_await _co_handshake(conn, std::move(o));
        done->close();
        if (!r) {
            // the first error is the connection's: a stop's, a timeout's,
            // before the transport's close that followed it
            conn->fail_with(r.error());
            co_return unexpected(conn->current_error());
        }
        transport.set_deadline(time_point());
        co_return client(conn);
    }

    auto client::_co_handshake(tracked_ptr<detail::ClientConn> conn, options o) noexcept -> async::task<expected<void, io::error>> {
        auto v = co_await detail::SshConn::co_version(conn);
        if (!v) {
            co_return v;
        }
        auto k = co_await detail::SshConn::co_first_kex(conn);
        if (!k) {
            co_return k;
        }
        detail::SshConn::start(conn);
        detail::ClientAuth a = co_await _auth_of(std::move(o));
        conn->user = a.user;
        auto r = co_await detail::co_client_auth(conn, std::move(a));
        if (!r) {
            co_return r;
        }
        conn->authenticated.store(true);
        co_return expected<void, io::error>();
    }

    auto client::_watch_stop(tracked_ptr<detail::ClientConn> conn, async::stop_token stop, tracked_ptr<async::detail::ChannelState<void>> done) noexcept -> async::task<void> {
        bool stopped = false;
        co_await sgcl::async::select(stop.on_stop([&] { stopped = true; }), done->on_receive([] {}));
        if (stopped && !done->closed()) {
            conn->fail_with(net::detail::system_error(ECANCELED, "ssh", conn->address));
        }
    }

    auto client::_co_session(tracked_ptr<detail::ClientConn> conn) noexcept -> async::task<expected<session, io::error>> {
        tracked_ptr<detail::SshConn> base(conn);
        auto c = conn->add_channel([&](uint32_t id) {
            return tracked_ptr<detail::ChannelImpl>(make_tracked<detail::SessionChannel>(base, id, "session", conn->settings.window, conn->settings.max_packet));
        });
        if (!c) {
            co_return unexpected(conn->failed.load() ? conn->current_error() : detail::ssh_error(net::errc::ssh_channel_refused, conn->describe() + ": too many channels"));
        }
        auto r = co_await detail::SshConn::co_open_channel(base, c, detail::Bytes());
        if (!r) {
            co_return unexpected(r.error());
        }
        co_return session(tracked_ptr<detail::SessionChannel>(c.as<detail::SessionChannel>()));
    }

    auto client::_co_run(tracked_ptr<detail::ClientConn> conn, string command) noexcept -> async::task<expected<run_result, io::error>> {
        auto s = co_await _co_session(conn);
        if (!s) {
            co_return unexpected(s.error());
        }
        // the command and the end of its input sent together (the agent's
        // forwarding asked for first when the connection forwards it)
        tracked_ptr<detail::SessionChannel> sc = s->_c;
        if (conn->forward_agent) {
            sc->agent_requested = true;
            conn->agent_asked.store(true);
            (void)co_await detail::SshConn::co_channel_request(tracked_ptr<detail::SshConn>(conn), tracked_ptr<detail::ChannelImpl>(sc), "auth-agent-req@openssh.com", true,
                                                               detail::Bytes());
        }
        // rules-lint: ok the program's command, held for the call it awaits
        detail::Bytes cmd;
        detail::Writer cw(cmd);
        cw.string(command.as_string_view());
        auto reply = co_await detail::SshConn::co_start_request_then_eof(tracked_ptr<detail::SshConn>(conn), tracked_ptr<detail::ChannelImpl>(sc), "exec", std::move(cmd));
        if (!reply) {
            (void)s->close();
            co_return unexpected(reply.error());
        }
        bool answered = false;
        // both streams drained as they come, in this task, to the
        // session's close
        tracked_ptr<detail::SessionChannel> c = s->_c;
        // the command's output as the server sends it, gathered across the
        // waits for the channel: counted (RULES 3.6 e, DESIGN 1433)
        sgcl::detail::CountedString out, err;
        for (;;) {
            tracked_ptr<async::detail::ChannelState<void>> wait;
            bool refused = false;   // the command refused: the channel closed after the lock, which close_channel takes (DESIGN 1433)
            {
                std::lock_guard<std::mutex> g(c->m);
                uint32_t took = 0;
                for (int k = 0; k < 2; ++k) {
                    detail::CountedBytes& b = c->in[k];
                    size_t at = c->in_pos[k];
                    (k == 0 ? out : err).append(reinterpret_cast<const char*>(b.data()) + at, b.size() - at);
                    took += uint32_t(b.size() - at);
                    if (c->eof_in || c->close_in || c->conn_gone) {
                        detail::wipe_block(b);   // read out and nothing more comes: zeroed and given back (DESIGN 1402)
                    } else {
                        sgcl::detail::clear_buffer(b);   // a burst's room not kept (DESIGN 561)
                    }
                    c->in_pos[k] = 0;
                }
                c->consumed += took;
                if (c->consumed >= c->local_window_size / 2 && !c->close_in && !c->close_out && !c->eof_in) {
                    c->local_window += c->consumed;
                    detail::Bytes a;
                    detail::Writer w(a);
                    w.u8(detail::MsgChannelWindowAdjust).u32(c->remote_id).u32(c->consumed);
                    // rules-lint: ok no run takes post's way to the channel's lock: its inline flush passes `refused` to _start_out, where a refused write returns before _out_done and a taken one gives _out_done no error, so fail_with runs only in _fail_soon's task, which holds no channel's lock (DESIGN 1433)
                    c->conn->post(std::move(a));
                    c->consumed = 0;
                }
                if (!answered) {
                    // the command's answer, which comes before its output
                    if (auto ok = (*reply)->try_receive()) {
                        refused = !*ok;
                        answered = *ok;
                    } else if ((*reply)->closed()) {
                        co_return unexpected(c->conn_gone ? conn->current_error() : detail::ssh_error(net::errc::ssh_request_refused, conn->describe() + ": exec (the channel closed)"));
                    }
                }
                if (!refused) {
                    if (c->close_in && answered) {
                        break;
                    }
                    if (c->conn_gone) {
                        co_return unexpected(conn->current_error());
                    }
                    wait = c->rearm_locked();
                }
            }
            if (refused) {
                conn->close_channel(tracked_ptr<detail::ChannelImpl>(c));
                co_return unexpected(detail::ssh_error(net::errc::ssh_request_refused, conn->describe() + ": exec"));
            }
            co_await wait->receive();
        }
        auto status = co_await s->async_wait();
        if (!status) {
            co_return unexpected(status.error());
        }
        run_result r;
        r.out = string(std::string_view(out));
        r.err = string(std::string_view(err));
        r.status = std::move(*status);
        co_return r;
    }

    net::socks5::server client::_default_socks5() {
        // every client of a local proxy is one address, 127.0.0.1: a share
        // of it would be the proxy's whole cap (DESIGN 1144, the
        // coordinator's decision); max_connections stays the default's.
        // Its clients are this machine's alone, judged per connection
        // (DESIGN 1465, round 2): one with a network address by it, the
        // loopback networks, whatever the listener and whatever address the
        // program gave (a PROXY header's source is such an address); one
        // without, only when its connection is a Unix socket's own (no
        // header gave or withheld its address: Socks5ServerImpl::unix_peers),
        // reached from this machine alone and guarded by the socket file's
        // permissions. Never allow_anonymous. A program wanting more passes
        // its own server
        net::socks5::server proxy;
        proxy.max_connections_per_address = 0;
        proxy.clients = net::ip_set{net::ip_network(net::ip_address::loopback_v4(), 8), net::ip_network(net::ip_address::loopback_v6(), 128)};
        net::detail::Socks5ServerAccess::serve_unix_peers(proxy);
        return proxy;
    }

    auto client::async_serve_socks5(net::listener l) const -> async::task<expected<void, io::error>> {
        io::detail::held(l, "net::listener");   // an empty listener: its logic_error at the call, before a task (DESIGN 1100)
        return _co_socks5(_held(), string(), std::move(l), _default_socks5());
    }

    auto client::async_serve_socks5(net::listener l, net::socks5::server proxy) const -> async::task<expected<void, io::error>> {
        io::detail::held(l, "net::listener");   // an empty listener: its logic_error at the call, before a task (DESIGN 1100)
        return _co_socks5(_held(), string(), std::move(l), std::move(proxy));
    }

    // rules-lint: ok the program's options, held for the call it awaits
    auto client::_co_socks5(tracked_ptr<detail::ClientConn> conn, string address, net::listener l, net::socks5::server proxy) noexcept -> async::task<expected<void, io::error>> {
        if (!l) {
            auto made = net::tcp::listen(address);
            if (!made) {
                co_return unexpected(made.error());
            }
            l = *made;
        }
        proxy.dial = [conn](string target, async::stop_token) -> async::task<expected<net::connection, io::error>> {
            return _co_dial(conn, std::move(target));
        };
        proxy.bind = false;
        proxy.udp = false;
        // the proxy ends with this connection: a task waits for the end and closes it
        // rules-lint: ok the program's options, held for the call it awaits
        auto ender = async::spawn([](tracked_ptr<detail::ClientConn> conn, net::socks5::server proxy) -> async::task<> {
            (void)co_await _co_wait(conn);
            proxy.close();
        }(conn, proxy));
        auto served = co_await proxy.async_serve(l);
        proxy.close();
        if (!conn->failed.load()) {
            co_return served;   // the listener closed by the program: server_closed
        }
        auto end = co_await _co_wait(conn);
        co_await ender;
        if (!end && end.error().code() != io::errc::closed && end.error().code() != net::errc::ssh_disconnected) {
            co_return end;
        }
        co_return expected<void, io::error>();
    }

    auto client::_co_dial(tracked_ptr<detail::ClientConn> conn, string address) noexcept -> async::task<expected<net::connection, io::error>> {
        auto hp = net::detail::split_host_port(address.as_string_view());
        auto port = hp ? net::detail::parse_port(hp->port) : nullopt;
        if (!hp || !port || hp->host.empty()) {
            co_return unexpected(net::detail::net_error(net::errc::invalid_address, "ssh dial", address));
        }
        tracked_ptr<detail::SshConn> base(conn);
        auto c = conn->add_channel([&](uint32_t id) {
            return tracked_ptr<detail::ChannelImpl>(make_tracked<detail::ChannelImpl>(base, id, "direct-tcpip", conn->settings.window, conn->settings.max_packet));
        });
        if (!c) {
            co_return unexpected(conn->failed.load() ? conn->current_error() : detail::ssh_error(net::errc::ssh_channel_refused, conn->describe() + ": too many channels"));
        }
        // rules-lint: ok short: a dial's data
        detail::Bytes extra;
        detail::Writer w(extra);
        w.string(hp->host).u32(*port).string("127.0.0.1").u32(0);
        auto r = co_await detail::SshConn::co_open_channel(base, c, std::move(extra));
        if (!r) {
            co_return unexpected(r.error());
        }
        string what("ssh " + conn->describe() + "->" + std::string(address.as_string_view()));
        co_return detail::connection_of(c, endpoint(), detail::endpoint_of(hp->host, *port), what);
    }

    auto client::_co_listen(tracked_ptr<detail::ClientConn> conn, string address) noexcept -> async::task<expected<net::listener, io::error>> {
        auto hp = net::detail::split_host_port(address.as_string_view());
        auto port = hp ? net::detail::parse_port(hp->port) : nullopt;
        if (!hp || !port) {
            co_return unexpected(net::detail::net_error(net::errc::invalid_address, "ssh listen", address));
        }
        // rules-lint: ok the program's host, held for the call it awaits
        std::string host(hp->host);
        detail::Bytes b;
        detail::Writer w(b);
        w.u8(detail::MsgGlobalRequest).string("tcpip-forward").boolean(true).string(host).u32(*port);
        auto r = co_await detail::SshConn::co_global_request(conn, std::move(b));
        if (!r) {
            co_return unexpected(r.error());
        }
        if (!r->first) {
            co_return unexpected(detail::ssh_error(net::errc::ssh_request_refused, conn->describe() + ": tcpip-forward " + std::string(address.as_string_view())));
        }
        uint32_t bound = *port;
        if (bound == 0) {
            detail::Reader rd(reinterpret_cast<const uint8_t*>(r->second.data()), r->second.size());
            bound = rd.u32();
            if (!rd.ok() || bound == 0 || bound > 65535) {
                co_return unexpected(conn->protocol_error("tcpip-forward answered without the port"));
            }
        }
        tracked_ptr<detail::SshConn> base(conn);
        tracked_ptr l = make_tracked<detail::ForwardListener>(base, host, bound, detail::endpoint_of(host.empty() ? std::string_view("0.0.0.0") : std::string_view(host), bound));
        detail::ForwardListener* raw = l.get();
        l->on_close = [conn, host, bound, raw] {
            conn->remove_listener(raw);
            if (!conn->failed.load()) {
                detail::Bytes c;
                detail::Writer cw(c);
                cw.u8(detail::MsgGlobalRequest).string("cancel-tcpip-forward").boolean(false).string(host).u32(bound);
                conn->post(std::move(c));
            }
        };
        conn->add_listener(l);
        co_return net::detail::ListenerAccess::make(tracked_ptr<net::detail::ListenerImpl>(l));
    }

    auto client::_co_keepalive(tracked_ptr<detail::ClientConn> conn) noexcept -> async::task<expected<void, io::error>> {
        // rules-lint: ok short: a keepalive request
        detail::Bytes b;
        detail::Writer w(b);
        w.u8(detail::MsgGlobalRequest).string("keepalive@openssh.com").boolean(true);
        auto r = co_await detail::SshConn::co_global_request(conn, std::move(b));
        if (!r) {
            co_return unexpected(r.error());
        }
        co_return expected<void, io::error>();   // a failure is an answer too, as OpenSSH answers it
    }

    auto client::_co_wait(tracked_ptr<detail::ClientConn> conn) noexcept -> async::task<expected<void, io::error>> {
        co_await conn->ended->receive();
        co_return unexpected(conn->current_error());
    }

    namespace detail {
        void SessionAccess::set_read_deadline(const session& s, time_point t) noexcept {
            {
                std::lock_guard<std::mutex> g(s._c->m);
                s._c->deadlines[0] = t;
            }
            async::detail::QuietWakes quiet;   // noexcept, as a descriptor's deadline: the waits woken quietly (DESIGN 1119, 1130)
            s._c->wake();
        }
    }
}

namespace sgcl::inline v1::net::ssh {
    async::task<expected<client, io::error>> client::async_connect(string address) noexcept {
        return _co_connect(std::move(address), net::connection(), options());
    }

    async::task<expected<client, io::error>> client::async_connect(string address, options o) {
        _check_keys(o);   // an empty key: its logic_error at the call, before the task (DESIGN 1100)
        return _co_connect(std::move(address), net::connection(), std::move(o));
    }

    async::task<expected<client, io::error>> client::async_connect(net::connection transport, options o) {
        string address = transport.remote_endpoint().to_string();   // an empty transport: the logic_error at the call, before the task (DESIGN 782)
        _check_keys(o);                                             // then an empty key's (DESIGN 1100)
        return _co_connect(std::move(address), std::move(transport), std::move(o));
    }

    async::task<expected<client, io::error>> client::async_connect(string host, ssh::config c) noexcept {
        return _co_connect_config(std::move(host), std::move(c), options());
    }

    async::task<expected<client, io::error>> client::async_connect(string host, ssh::config c, options o) {
        _check_keys(o);   // an empty key: its logic_error at the call, before the task (DESIGN 1100)
        return _co_connect_config(std::move(host), std::move(c), std::move(o));
    }

    void client::_check_keys(const options& o) {
        for (const auto& k : o.keys) {
            if (!k) [[unlikely]] {
                io::detail::used_empty("net::ssh::private_key");
            }
        }
    }

    auto client::_settings(const options& o) -> detail::ConnSettings {
        detail::ConnSettings s;
        auto take = [](const vector<string>& from, std::vector<std::string>& to) {
            if (!from.empty()) {
                to.clear();
                for (const auto& x : from) {
                    to.emplace_back(x.as_string_view());
                }
            }
        };
        take(o.kex, s.prefs.kex);
        take(o.host_key_algorithms, s.prefs.host_key);
        take(o.ciphers, s.prefs.ciphers);
        take(o.macs, s.prefs.macs);
        if (o.compression) {
            s.prefs.compression = {"zlib@openssh.com", "none"};
        }
        s.rekey_bytes = o.rekey_bytes ? o.rekey_bytes : uint64_t(1) << 30;
        s.rekey_interval = o.rekey_interval;
        s.keepalive_interval = o.keepalive_interval;
        return s;
    }

    void client::_as_hop(options& x) noexcept {
        x.forward_agent = false;
        x.password.clear();
        x.keyboard_interactive = {};
    }
}

namespace sgcl::inline v1::net::ssh {
    auto client::_co_read_all(io::reader r) noexcept -> async::task<expected<string, io::error>> {
        co_return co_await r.async_read_all_text();
    }
}
