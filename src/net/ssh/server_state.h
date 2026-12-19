//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/net/ssh/server.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/async/channel.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/function.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/io/error.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/ip.h>
#include <sgcl/net/ssh/agent.h>
#include <sgcl/net/ssh/authorized_keys.h>
#include <sgcl/net/ssh/keys.h>
#include <sgcl/net/ssh/server.h>
#include <sgcl/net/socket.h>
#include <sgcl/async/wait_group.h>
#include <sgcl/net/ssh/types.h>
#include <src/net/detail/limits.h>
#include <src/net/ssh/detail/keys.h>
#include <src/net/ssh/detail/wire.h>

#include <src/net/ssh/detail/conn.h>
#include <src/net/ssh/detail/channel_io.h>
#include <src/net/detail/place_table.h>
#include <src/net/ssh/detail/penalty_table.h>
#include <src/net/ssh/authorized_keys_state.h>
#include <atomic>
#include <cassert>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>

#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::net::ssh {
    namespace detail {

        // The tables of places per user and per address: net's (DESIGN 1056,
        // round 1; shared with the mail servers since DESIGN 1044)
        using net::detail::PlaceTable;

        // What a serve() runs with: the server's fields when it was called
        struct ServerSettings {
            ConnSettings conn;   // plain: the connection's preferences, the program's configuration (DESIGN 886)
            vector<ssh::private_key> host_keys;
            vector<ssh::public_key> host_certificates;
            function<bool(const string&, string_view)> check_password;
            function<authorization(const string&, const ssh::public_key&)> check_public_key;
            function<authorization(const key_login&)> check_key_login;
            function<bool(const string&, const vector<crypto::secret_text>&)> check_keyboard_interactive;
            vector<prompt> prompts;
            bool no_client_auth = false;
            int max_auth_tries = 6;
            duration login_grace_time;
            uint32_t max_sessions = 10;
            function<bool(const string&, const string&, uint16_t)> allow_direct_tcpip;
            function<bool(const string&, const string&, uint16_t)> allow_tcpip_forward;
            function<void(const string&)> on_error;
            string banner;
            SessionHandler handler;
            optional<net::detail::Admission> startups;   // max_startups of this serve(): a place per handshake until its authentication ends
            optional<net::detail::Admission> connections;   // max_connections of this serve(): a place per connection until it ends
            uint32_t max_connections_per_user = 0;
            uint32_t max_startups_per_address = 0;

            // The places of each user and each address (DESIGN 1056), under
            // places_lock. users has a row per user name with an
            // authenticated connection: at most max_connections rows, and
            // with max_connections zero no bound but the connections alive;
            // addresses a row per address with a handshake in progress: at
            // most max_startups rows (max_connections when max_startups is
            // zero), and with both zero no bound but the connections alive
            std::mutex places_lock;
            PlaceTable<std::string> users;      // plain: rows freed with their last place (PlaceTable)
            PlaceTable<ip_address> addresses;   // plain: rows freed with their last place (PlaceTable)

            // A place of the user's (address's): false, nothing taken, when
            // the user (address) holds max_connections_per_user
            // (max_startups_per_address) already; a cap of zero always
            // takes one
            SGCL_API bool enter_user(std::string_view user);
            SGCL_API void leave_user(std::string_view user) noexcept;
            SGCL_API bool enter_address(const ip_address& a);
            SGCL_API void leave_address(const ip_address& a) noexcept;

            // The penalty per address (DESIGN 1485): the options when on,
            // the rows under places_lock (PenaltyTable: counted, at most
            // max_addresses rows, emptied at the serve()'s end and none
            // added after it)
            optional<ssh::penalties> penalty;   // plain: the program's configuration (exempt, its trusted networks: a net::ip_set, a value the program keeps in any memory), one copy a serve(), nothing a peer adds; the figure: one copy of the options the program gave, made once at the serve() and kept, DESIGN 886
            PenaltyTable<> penalties;

            // Whether a connection from the address (unmapped) is refused by
            // its penalty now; false for an exempt one and with no penalty
            SGCL_API bool penalty_refuses(const ip_address& a);

            // A connection from the address that ended as `d` of the
            // options says: d added to its prefix's penalty
            SGCL_API void penalise(const ip_address& a, duration d);

            // The address as a penalty is held by: masked to its prefix
            SGCL_API ip_address penalty_key(const ip_address& a) const;

            // The rows freed and none added again: at the serve()'s end
            SGCL_API void clear_penalties() noexcept;

            // The rows held now (server_end_test_hook's figure)
            size_t penalty_rows();

            SGCL_API void report(const string& what) const;
        };

        SGCL_API void check_penalties(const ssh::penalties& p);


        // A session of the server's: what the client asked before it
        // started, and how it ends

        // A listener of a client's tcpip-forward
        struct ServerForward {
            string address;
            uint32_t port = 0;       // as asked
            uint32_t bound = 0;      // as listened on
            net::listener l;
        };

        class ServerConn final : public SshConn {
        public:
            SGCL_API ServerConn(const net::connection& transport, const tracked_ptr<ServerSettings>& s) noexcept;

            tracked_ptr<ServerSettings> cfg;
            string user;
            bool user_counted = false;   // a place of ServerSettings::users held for user until the connection ends
            // the authentication as the penalty per address reads it at the
            // connection's end (written by co_server_auth, read by
            // serve_ssh after it, on the one coroutine's path)
            uint32_t auth_failures = 0;   // the failures max_auth_tries counts
            bool auth_asked = false;      // a request of a method other than none came
            bool kex_done = false;        // the first key exchange ended
            // What the login is held to (package 1490), written once by
            // co_server_auth before authenticated is published, read by the
            // read loop's handlers after it: the command forced (the
            // authorized_keys line's command="…" or the certificate's
            // force-command; an empty one too), the places a forwarding may go
            // (the line's permitopen and permitlisten; empty: none given),
            // the line's environment, the key the user came in by
            string forced_command;
            bool command_forced = false;
            vector<ForwardPermit> permit_open;
            vector<ForwardPermit> permit_listen;
            vector<pair<string, string>> line_env;
            ssh::public_key login_key;
            // what the certificate and the line the user came in by permit
            // (certificate_permits, LineLimits::permits, both); everything
            // for any other login
            std::atomic<uint8_t> permits{PermitAll};

            SGCL_INLINE_HOT bool permitted(uint8_t what) const noexcept {
                return (permits.load(std::memory_order_acquire) & what) != 0;
            }

            SGCL_API bool host_key_of(const AlgInfo& alg, Bytes& blob) override;

            SGCL_API HostSign sign_host(const AlgInfo& alg, const Bytes& h, Bytes& signature) override;

            SGCL_API void on_channel_open(std::string_view type, uint32_t sender, uint32_t window, uint32_t max_packet, Reader& r) override;

            SGCL_API void on_global_request(std::string_view name, Reader& r, const tracked_ptr<GlobalSlot>& slot) override;

            SGCL_API void on_closed() override;

            SGCL_API void track(const tracked_ptr<ServerSessionChannel>& s);

            SGCL_API void untrack(ServerSessionChannel* s);

        private:
            // The host key of the algorithm (its public facts read with no
            // use; the private half under a use of the state's gate)
            SGCL_API const PrivateKeyState* _key_of(const AlgInfo& alg, Bytes& blob);

            SGCL_API size_t _sessions();

            SGCL_API void _confirm(const tracked_ptr<ChannelImpl>& c, uint32_t sender, uint32_t window, uint32_t max_packet);

            SGCL_API bool _cancel(std::string_view address, uint32_t port);

            // A forwarding hook's answer; one that throws refuses the
            // request (on_error told), the connection goes on (DESIGN 1244)
            SGCL_API bool _allowed(const function<bool(const string&, const string&, uint16_t)>& hook, std::string_view name, const string& host, uint32_t port);

            // The host a client's forwarding names, as the server listens on
            // it: "" and "*" every address, "localhost" the loopback
            SGCL_API static std::string _bind_host(std::string_view a);

            // direct-tcpip's connect, its channel's room taken already (given
            // back when the connect fails, the socket closed when the
            // connection ended meanwhile). The host and the connection's
            // description are managed strings a second holder shares (RULES
            // 3.6 c; DESIGN 1429): the host the one string the
            // allow_direct_tcpip hook was given, which the program may keep;
            // the description the piped connection's, which keeps it; the
            // target the connect's task's
            static async::task<void> _direct(tracked_ptr<ServerConn> self, tracked_ptr<ChannelImpl> c, string host, uint32_t port, string what,
                                             uint32_t sender, uint32_t window, uint32_t max_packet) noexcept {
                const std::string_view h = host.as_string_view();
                const string target = h.find(':') != std::string_view::npos ? string::concat("[", h, "]:", std::to_string(port)) : string::concat(h, ":", std::to_string(port));
                auto sock = co_await net::tcp::async_connect(target, 10 * second);
                if (!sock) {
                    if (self->channel(c->local_id).get() == c.get()) {
                        self->remove_channel(c->local_id);
                    }
                    self->post_open_failure(sender, OpenConnectFailed, "connect failed");
                    co_return;
                }
                bool gone;
                {
                    std::lock_guard<std::mutex> g(c->m);
                    gone = c->conn_gone;
                }
                if (gone) {
                    (void)sock->close();
                    co_return;
                }
                c->confirming.store(false, std::memory_order_release);
                self->_confirm(c, sender, window, max_packet);
                co_await co_pipe(connection_of(c, endpoint(), endpoint_of(host.as_string_view(), port), what), *sock);
            }

            // A client's tcpip-forward: the address a managed string a second
            // holder shares (RULES 3.6 c; DESIGN 1429): the allow_tcpip_forward
            // hook was given it, the listener's entry (ServerForward) keeps it,
            // and every forwarded connection's task holds it
            static async::task<void> _forward(tracked_ptr<ServerConn> self, string address, uint32_t port, tracked_ptr<GlobalSlot> slot) noexcept {
                auto l = co_await net::tcp::async_listen(string(_bind_host(address.as_string_view()) + ":" + std::to_string(port)));
                if (!l) {
                    if (slot) {
                        self->answer_global(slot, false, Bytes());
                    }
                    co_return;
                }
                const uint32_t bound = l->local_endpoint().port();
                {
                    std::lock_guard<std::mutex> g(self->_fm);
                    self->_forwards.push_back(ServerForward{address, port, bound, *l});
                }
                if (slot) {
                    Bytes extra;
                    if (port == 0) {
                        Writer w(extra);
                        w.u32(bound);
                    }
                    self->answer_global(slot, true, std::move(extra));
                }
                for (;;) {
                    auto c = co_await l->async_accept();
                    if (!c) {
                        break;
                    }
                    async::go(_forwarded(self, address, bound, *c));
                }
            }

            // A connection to a forwarded port: a forwarded-tcpip channel
            // opened to the client and the two piped
            static async::task<void> _forwarded(tracked_ptr<ServerConn> self, string address, uint32_t port, net::connection sock) noexcept {
                tracked_ptr<SshConn> base(self);
                auto c = self->add_channel([&](uint32_t id) {
                    return tracked_ptr<ChannelImpl>(make_tracked<ChannelImpl>(base, id, "forwarded-tcpip", self->settings.window, self->settings.max_packet));
                });
                if (!c) {
                    (void)sock.close();
                    co_return;
                }
                endpoint from = sock.remote_endpoint();
                // rules-lint: ok short: an open's data
                Bytes extra;
                Writer w(extra);
                w.string(address.as_string_view()).u32(port).string(std::string_view(from.address().to_string().as_string_view())).u32(from.port());
                auto r = co_await SshConn::co_open_channel(base, c, std::move(extra));
                if (!r) {
                    (void)sock.close();
                    co_return;
                }
                string what("ssh " + self->describe() + " forwarded-tcpip");
                co_await co_pipe(connection_of(c, sock.local_endpoint(), from, what), sock);
            }

            std::mutex _fm;
            vector<ServerForward> _forwards;
            vector<tracked_ptr<ServerSessionChannel>> _live;
        };


    }
    namespace detail {

        // The handler of a session, run in a task of its own once exec,
        // shell or subsystem is answered; then the status (0 unless sent),
        // EOF and the close
        SGCL_API async::task<void> run_session(tracked_ptr<ServerSessionChannel> c) noexcept;





        // The user authenticated by the server's callbacks (RFC 4252 and
        // RFC 4256), within max_auth_tries failures
        SGCL_API async::task<expected<void, io::error>> co_server_auth(tracked_ptr<ServerConn> c) noexcept;

        // One connection: the version, the first key exchange and the
        // authentication within login_grace_time, then the read loop serves
        // it until it ends. It holds a place of max_connections to its end,
        // of max_startups (and of its address, peer, when counted) to its
        // authentication's
        SGCL_API async::task<void> serve_ssh(tracked_ptr<ServerImpl> s, tracked_ptr<ServerSettings> cfg, net::connection transport, optional<ip_address> peer) noexcept;

        SGCL_API ConnSettings conn_settings(const vector<string>& kex, const vector<string>& host_key, const vector<string>& ciphers, const vector<string>& macs, bool compression,
                                          uint64_t rekey_bytes, duration rekey_interval, duration keepalive, uint32_t max_packet);
    }
}

namespace sgcl::inline v1::net::ssh {
    namespace detail {
        class ServerSessionChannel final : public ChannelImpl {
        public:
            using ChannelImpl::ChannelImpl;

            bool started = false;
            session_kind kind = session_kind::shell;
            // plain: the exec command or subsystem name, one packet's at most (DESIGN 886)
            std::string command;     // exec's (the forced one under a forced command); subsystem's name
            // plain: what the client asked under a forced command, one packet's at most (DESIGN 886)
            std::string original;
            optional<pty> terminal;
            vector<pair<string, string>> env;
            std::string last_signal;   // plain: a name (the last signal) (DESIGN 886)
            bool exit_sent = false;
            bool agent_forwarding = false;   // the client asked for it (auth-agent-req@openssh.com)
            vector<tracked_ptr<ChannelImpl>> agents;   // the agent channels opened for it, closed with it
            async::stop_source stop;
            async::channel<void> resized = async::channel<void>(1);   // a window-change came: one pending at most, the size in terminal

            void on_request(std::string_view name, bool want_reply, Reader& r) override;

            // The client closed the session: its stop stopped; one that never
            // started gives its room back now (a started one when its handler
            // returns)
            void on_peer_close() override;
        };
    }
}
namespace sgcl::inline v1::net::ssh {
    namespace detail {
        // Called by server::close() after it has collected the connections,
        // and by a connection's task just before it adds itself to the
        // list, when set: a test's way to hold a connection accepted before
        // close() until close() has collected the list
        SGCL_API extern constinit std::atomic<void (*)()> server_close_test_hook;
        SGCL_API extern constinit std::atomic<void (*)()> server_link_test_hook;
        // Called at every connection's end, after its penalty was decided
        // (DESIGN 1485): the tests' signal that a connection's end is done;
        // the second with the rows the serve's penalty table holds then
        SGCL_API extern constinit std::atomic<void (*)()> server_end_test_hook;
        SGCL_API extern constinit std::atomic<void (*)(size_t rows)> server_end_rows_test_hook;

        struct ServerImpl {
            std::mutex lock;
            vector<net::listener> listeners;
            vector<tracked_ptr<ServerConn>> conns;
            async::wait_group running;
            std::atomic<bool> shutting_down{false};
            SessionHandler handler;

            // Added unless close() or shutdown() has begun: false then, and
            // the connection is closed without a word. They store
            // shutting_down before they take this lock (close() to collect
            // the list), so a connection is either in close()'s collection
            // or refused here; one added past it sent its version line and
            // ran its key exchange with a closed server
            [[nodiscard]] bool add(const tracked_ptr<ServerConn>& c) {
                std::lock_guard<std::mutex> g(lock);
                if (shutting_down.load()) {
                    return false;
                }
                conns.push_back(c);
                return true;
            }

            void remove(ServerConn* c) {
                std::lock_guard<std::mutex> g(lock);
                for (size_t i = 0; i < conns.size(); ++i) {
                    if (conns[i].get() == c) {
                        conns.erase(conns.begin() + ptrdiff_t(i));
                        break;
                    }
                }
            }

            vector<tracked_ptr<ServerConn>> snapshot() {
                std::lock_guard<std::mutex> g(lock);
                return conns;
            }

            void close_listeners() {
                vector<net::listener> ls;
                {
                    std::lock_guard<std::mutex> g(lock);
                    ls = listeners;
                }
                for (auto& l : ls) {
                    (void)l.close();
                }
            }
        };
    }
}
