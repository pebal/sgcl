//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/net/ssh/client.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/function.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/io/error.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/error.h>
#include <sgcl/net/ip.h>
#include <sgcl/net/ssh/keys.h>
#include <sgcl/net/ssh/known_hosts.h>
#include <sgcl/net/ssh/types.h>
#include <src/core/detail/counted_memory.h>
#include <src/net/ssh/detail/channel_io.h>
#include <src/net/ssh/detail/keys.h>
#include <src/net/ssh/detail/wire.h>

#include <sgcl/net/ssh/client.h>
#include <sgcl/net/ssh/agent.h>
#include <sgcl/io/exec.h>
#include <src/net/ssh/agent_state.h>
#include <src/net/ssh/detail/channel_io_state.h>
#include <src/net/ssh/detail/conn.h>
#include <src/net/detail/thrown.h>
#include <mutex>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <string>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::net::ssh {
    namespace detail {
        // The client's side of a connection: the host key's check, the
        // channels the server opens (forwarded connections, the agent's)

        // A session of the client's: a channel of the type "session"

        // --- the authentication (RFC 4252) ---------------------------------------

        struct AuthKey {
            ssh::public_key key;                       // a key's or a certificate's blob
            optional<ssh::private_key> priv;           // a key of the program's
            bool from_agent = false;
        };

        struct ClientAuth {
            function<void(const string&)> banner;
            string user;
            vector<AuthKey> keys;
            optional<ssh::agent> agent;
            crypto::secret_text password;   // the options', moved in; zeroed once the password packet is written, or with this struct when the authentication ends
            function<vector<crypto::secret_text>(const string&, const string&, const vector<prompt>&)> keyboard_interactive;
        };

        SGCL_API async::task<expected<string, io::error>> co_auth_next(tracked_ptr<SshConn> c, function<void(const string&)> banner = {}) noexcept;

        // The methods a failure names, and whether it was a partial success.
        // Kept by the authentication's frame across its next attempts: the
        // server's name-list, up to its packet (256 KiB), counted (RULES
        // 3.6 e: the frame's memory; DESIGN 1433)
        using AuthMethods = sgcl::detail::CountedVector<sgcl::detail::CountedString>;
        SGCL_API AuthMethods auth_methods(const string& m, bool& partial);

        // The algorithm a key signs the authentication with: the server's
        // choice for RSA (rsa-sha2-512 or -256 by server-sig-algs, RFC 8332
        // §3.3; rsa-sha2-512 when the server sent none)
        SGCL_API std::string_view auth_alg(const SshConn& c, const ssh::public_key& key);

        // The data a public key's signature covers (RFC 4252 §7)
        SGCL_API Bytes auth_signed_data(const Bytes& session_id, std::string_view user, std::string_view alg, const string& blob);

        // ssh-userauth asked for, then the methods the server lists tried
        // in the order publickey, keyboard-interactive, password: success,
        // or ssh_auth_failed naming the methods
        SGCL_API async::task<expected<void, io::error>> co_client_auth(tracked_ptr<SshConn> c, ClientAuth a) noexcept;

        struct ClientAccess;
        struct SessionAccess;
    }
}

namespace sgcl::inline v1::net::ssh {
    namespace detail {
        // A hop of a jump: "[user@]host[:port]", an IPv6 address in
        // brackets; the port 22 when none is given
        struct JumpHop {
            string user;
            string host;
            uint16_t port = 22;
            bool port_given = false;
        };

        SGCL_API optional<JumpHop> parse_hop(std::string_view spec);

        // "host:port" as dialed, an IPv6 address in brackets
        SGCL_API string hop_address(std::string_view host, uint16_t port);

        // A host and a user of the program's (connect(host, config),
        // options::jump) as ProxyCommand's %h, %n and %r may put them into a
        // shell's command line: OpenSSH 9.6's rules for the names of its
        // command line (CVE-2023-51385), with no control character in either.
        // Neither has a '-' in front or one of ' " ` ; & < > | ( ) { }; a host
        // has no blank and none of $ \ * ? ! # ~ either (it may hold an IPv6
        // address's brackets and zone); a user may hold \ (a Windows domain)
        // but not at its end, $ only at its end (a Windows machine account:
        // "x$IFS-o…" would split into an argument of its own), a blank not
        // before a '-', and none of * ? [ ~ (a shell's globs and home)
        SGCL_API bool shell_safe_name(std::string_view s, bool user) noexcept;

        // "[user@]host" of the program's checked so: invalid_address
        SGCL_API optional<io::error> check_shell_safe(std::string_view spec, std::string_view what);

        // The child of a ProxyCommand reaped when it ends
        inline async::task<void> reap(io::command c) noexcept {
            (void)co_await c.async_wait();
        }

        SGCL_API expected<net::connection, io::error> proxy_command_dial(const string& command);

        inline async::task<expected<net::connection, io::error>> co_proxy_command(string command) noexcept {
            co_return proxy_command_dial(command);
        }

        // ProxyCommand's connection: the command run by /bin/sh ("exec
        // command", as ssh runs it) with its standard input and output one
        // end of a socket pair, the other end the connection
        SGCL_API expected<net::connection, io::error> proxy_command_dial(const string& command);
    }
}

namespace sgcl::inline v1::net::ssh {
    namespace detail {
        // The error of a connection whose client reads the user's
        // known_hosts (options' known_hosts unset) and finds it does not
        // load: load's error, its file and line, with what the user does
        // about it (DESIGN 1485); src/net/ssh/client.cpp
        SGCL_API io::error user_known_hosts_error(const io::error& e);

        class ClientConn final : public SshConn {
        public:
            ClientConn(const net::connection& transport, const ConnSettings& s) noexcept
            : SshConn(transport, true, s) {
            }

            string address;                          // what known_hosts is asked about
            optional<ssh::known_hosts> known;
            function<expected<void, io::error>(const string&, const ssh::public_key&)> host_key_callback;
            bool ignore_host_key = false;
            bool forward_agent = false;
            std::atomic<bool> agent_asked{false};    // a session of this connection sent auth-agent-req@openssh.com
            string agent_path;                       // forwarded to: $SSH_AUTH_SOCK's when empty
            string user;
            vector<tracked_ptr<ClientConn>> hops;    // the jump hosts this connection goes through, closed with it

            optional<io::error> check_host_key(const Bytes& blob, const AlgInfo& alg, const Bytes& h, const Span& signature) override {
                ParsedKey pk;
                if (!parse_key(blob.data(), blob.size(), pk) || pk.key.kind != alg.kind || pk.cert != alg.cert) {
                    return ssh_error(net::errc::ssh_handshake, describe() + ": a host key not of the algorithm negotiated");
                }
                if (!verify(pk.key, alg.signature, h.data(), h.size(), signature.p, signature.n)) {
                    return ssh_error(net::errc::ssh_handshake, describe() + ": the host key's signature does not verify");
                }
                if (pk.cert && !cert_signature_ok(blob.data(), pk)) {
                    return ssh_error(net::errc::ssh_handshake, describe() + ": the host certificate's signature does not verify");
                }
                if (ignore_host_key) {
                    return nullopt;
                }
                ssh::public_key key = PublicKeyAccess::make(blob.data(), blob.size());
                if (host_key_callback) {
                    return _asked(key);
                }
                if (!known) {
                    auto k = ssh::known_hosts::load();
                    if (!k) {
                        return user_known_hosts_error(k.error());
                    }
                    known = *k;
                }
                auto r = known->check(address, key);
                if (!r) {
                    return r.error();
                }
                return nullopt;
            }

            // host_key_callback asked: a refusal is its own error; a throw
            // refuses the key as well (DESIGN 1244, round 1: a server's key
            // reaches the program's callable, which once ended the process
            // through the first key exchange's noexcept), the client's
            // error for a key not accepted carrying the callable's text, as
            // a refusal's own error carries it; the client has no on_error
            SGCL_NOINLINE optional<io::error> _asked(const ssh::public_key& key) noexcept {
                try {
                    auto r = host_key_callback(address, key);
                    if (!r) {
                        return r.error();
                    }
                    return nullopt;
                } catch (...) {
                    string what = net::detail::thrown_text("host_key_callback", std::current_exception());
                    return ssh_error(net::errc::ssh_host_key_unknown, string::concat(describe(), ": the host key was not accepted: ", what).as_string_view());
                }
            }

            void on_channel_open(std::string_view type, uint32_t sender, uint32_t window, uint32_t max_packet, Reader& r) override {
                if (type == "forwarded-tcpip") {
                    Span addr = r.string();
                    uint32_t port = r.u32();
                    Span orig = r.string();
                    uint32_t orig_port = r.u32();
                    if (!r.ok()) {
                        post_open_failure(sender, OpenConnectFailed, "malformed");
                        return;
                    }
                    tracked_ptr<ForwardListener> l = _listener_of(addr.view(), port);
                    if (!l) {
                        post_open_failure(sender, OpenAdministrativelyProhibited, "no such forwarding");
                        return;
                    }
                    auto c = _accept_channel(type, sender, window, max_packet);
                    if (!c) {
                        post_open_failure(sender, OpenResourceShortage, "too many channels");
                        return;
                    }
                    string what("ssh " + describe() + " forwarded " + std::string(printable(orig.view())) + ":" + std::to_string(orig_port));
                    net::connection conn = connection_of(c, l->local_endpoint(), endpoint_of(orig.view(), orig_port), what);
                    if (!l->offer(conn)) {
                        close_channel(c);
                    }
                    return;
                }
                // the agent's channel only where it was asked for: a server
                // (a jump host among them) that no session asked opens none
                if (type == "auth-agent@openssh.com" && forward_agent && agent_asked.load()) {
                    async::go(_open_agent(tracked_ptr<ClientConn>(this), sender, window, max_packet));
                    return;
                }
                post_open_failure(sender, OpenAdministrativelyProhibited, "refused");
            }

            void on_closed() override {
                vector<tracked_ptr<ForwardListener>> all;
                {
                    std::lock_guard<std::mutex> g(_lm);
                    all = _listeners;
                    _listeners.clear();
                }
                for (auto& l : all) {
                    (void)l->close();
                }
                for (size_t i = hops.size(); i-- > 0;) {
                    hops[i]->fail_with(io::error(io::errc::closed, "ssh", string(hops[i]->describe())));
                }
            }

            void add_listener(const tracked_ptr<ForwardListener>& l) {
                std::lock_guard<std::mutex> g(_lm);
                _listeners.push_back(l);
            }

            void remove_listener(ForwardListener* l) {
                std::lock_guard<std::mutex> g(_lm);
                for (size_t i = 0; i < _listeners.size(); ++i) {
                    if (_listeners[i].get() == l) {
                        _listeners.erase(_listeners.begin() + ptrdiff_t(i));
                        break;
                    }
                }
            }

            // A channel the server opened, taken: its ids and windows, the
            // confirmation posted
            tracked_ptr<ChannelImpl> _accept_channel(std::string_view type, uint32_t sender, uint32_t window, uint32_t max_packet) {
                tracked_ptr<SshConn> self(this);
                auto c = add_channel([&](uint32_t id) {
                    return tracked_ptr<ChannelImpl>(make_tracked<ChannelImpl>(self, id, type, settings.window, settings.max_packet));
                });
                if (!c) {
                    return c;
                }
                {
                    std::lock_guard<std::mutex> g(c->m);
                    c->remote_id = sender;
                    c->remote_window = window;
                    c->remote_max_packet = std::max<uint32_t>(1, std::min<uint32_t>(max_packet, 256 * 1024 - 1024));
                    c->opened = true;
                }
                Bytes b;
                Writer w(b);
                w.u8(MsgChannelOpenConfirmation).u32(sender).u32(c->local_id).u32(c->local_window_size).u32(c->local_max_packet);
                post(std::move(b));
                return c;
            }

        private:
            tracked_ptr<ForwardListener> _listener_of(std::string_view address, uint32_t port) {
                std::lock_guard<std::mutex> g(_lm);
                for (auto& l : _listeners) {
                    if (l->port == port && (l->address == address || l->address.empty() || address.empty())) {
                        return l;
                    }
                }
                for (auto& l : _listeners) {   // a server that names the address its own way
                    if (l->port == port) {
                        return l;
                    }
                }
                return tracked_ptr<ForwardListener>();
            }

            static async::task<void> _open_agent(tracked_ptr<ClientConn> self, uint32_t sender, uint32_t window, uint32_t max_packet) noexcept {
                auto s = co_await co_agent_connect(self->agent_path);
                if (!s) {
                    self->post_open_failure(sender, OpenConnectFailed, "no agent");
                    co_return;
                }
                auto c = self->_accept_channel("auth-agent@openssh.com", sender, window, max_packet);
                if (!c) {
                    (void)(*s)->c.close();
                    self->post_open_failure(sender, OpenResourceShortage, "too many channels");
                    co_return;
                }
                net::connection ch = connection_of(c, endpoint(), endpoint(), string("ssh agent forwarding"));
                co_await co_pipe(ch, (*s)->c);
            }

            std::mutex _lm;
            vector<tracked_ptr<ForwardListener>> _listeners;
        };
    }
}
namespace sgcl::inline v1::net::ssh {
    namespace detail {
        class SessionChannel final : public ChannelImpl {
        public:
            using ChannelImpl::ChannelImpl;
            bool agent_requested = false;
        };
    }
}
