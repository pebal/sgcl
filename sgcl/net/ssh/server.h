//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/error.h>
#include <sgcl/io/writer.h>
#include <sgcl/net/ssh/agent.h>
#include <sgcl/net/ssh/authorized_keys.h>
#include <sgcl/net/ssh/keys.h>
#include <sgcl/net/ssh/types.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/family.h>
#include <sgcl/net/ip_set.h>
#include <sgcl/net/mixin/server.h>
#include <sgcl/async/channel.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/function.h>
#include <sgcl/crypto/secret.h>

#include <cstdint>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

// An SSH server (RFC 4251-4254) in the manner of http::server: host keys,
// the user authenticated by the program's callbacks (a password, a public
// key or certificate, keyboard-interactive answers), and a handler that
// gets each session — an exec's command, a shell, a subsystem — with its
// terminal, its environment and its streams, and decides what it does: no
// system login, no PAM, nothing run by the server on its own. Port
// forwarding both ways when the program's callbacks allow it.
//
//   net::ssh::server srv;
//   srv.host_keys = {net::ssh::private_key::generate()};
//   srv.check_password = [](const string& user, string_view pw) { return pw == "secret"; };
//   srv.handle([](net::ssh::server_session s) { (void)s.output().write("hello\n"); });
//   srv.serve(":2222");
namespace sgcl::inline v1::net::ssh {
    class server;
    class server_session;

    // What a session runs (RFC 4254 §6.5)
    enum class session_kind : uint8_t {
        exec,        // a command (server_session::command)
        shell,       // the user's shell
        subsystem,   // a subsystem by name (server_session::subsystem, "sftp")
    };

    namespace detail {
        struct SessionHandler {
            function<void(server_session)> plain;
            function<async::task<>(server_session)> awaited;
        };

        struct ServerSettings;         // src/net/ssh/server_state.h (the library's alone)
        class ServerConn;              // src/net/ssh/server_state.h
        class ServerSessionChannel;    // src/net/ssh/server_state.h
        struct ServerImpl;             // src/net/ssh/server_state.h
        struct ServerSessionAccess;
    }

    // A session as the server's handler gets it: what the client asked for
    // and the streams of the program the handler is. A handle of one word,
    // its copies the same session. The session ends when the handler
    // returns: the exit status (0 unless exit() said otherwise), the end of
    // the output, the close
    class server_session {
    public:
        server_session() noexcept = default;

        // The user authenticated
        SGCL_API string user() const;

        // What the session runs: exec when a command is forced on it
        // (forced_command), whatever the client asked
        SGCL_API session_kind kind() const;

        // The command forced on the user: its authorized_keys line's
        // command="…" or its certificate's force-command (PROTOCOL.certkeys);
        // empty when there is none. The server applies it as sshd does: the
        // session is an exec of it (kind(), command()) whatever the client
        // asked, an exec, a shell or a subsystem; what the client asked is
        // original_command()
        SGCL_API string forced_command() const;

        // exec's command (the forced one when a command is forced); empty
        // for the other kinds
        SGCL_API string command() const;

        // What the client asked to run when a command is forced on it: an
        // exec's command, a subsystem's name; empty for a shell and when
        // nothing is forced (sshd's SSH_ORIGINAL_COMMAND)
        SGCL_API string original_command() const;

        // subsystem's name; empty for the other kinds (and under a forced
        // command)
        SGCL_API string subsystem() const;

        // The terminal asked for, with its size as window-change last set
        // it; nullopt when none was
        SGCL_API optional<ssh::pty> pty() const;

        // A notification of every window-change the client sends, a burst
        // coalesced to one: received, the new size is pty()'s; closed when
        // the client closes the session or the connection ends. For the
        // terminal of a program the handler runs on an io::pty, resized to
        // it (pty::resize, which the program gets as its SIGWINCH)
        SGCL_API async::receive_channel<void> window_changes() const;

        // The variables the client set, in their order, then the
        // environment="NAME=value" of the user's authorized_keys line (the
        // first of a name), a client's variable of a name the line sets left
        // out: the line's wins, as in sshd (which applies it only under
        // PermitUserEnvironment)
        SGCL_API vector<pair<string, string>> env() const;

        // The last signal the client sent ("INT", "TERM" …); empty when none
        SGCL_API string last_signal() const;

        // Stopped when the client closes the session or the connection ends
        SGCL_API async::stop_token stop() const;

        // The client's address
        SGCL_API endpoint remote_endpoint() const;

        // The key the user came in by (a certificate, as the client offered
        // it); an empty key for a password, keyboard-interactive or none
        // login
        SGCL_API ssh::public_key key() const;

        // What the client writes to the program; the end of it is the
        // client's EOF
        SGCL_API io::reader input() const;

        // The program's standard output and error, to the client
        SGCL_API io::writer output() const;

        SGCL_API io::writer error_output() const;

        // The exit status sent (RFC 4254 §6.10); once: a second is ignored
        // `exit(...)` on this thread, `co_await async_exit(...)` in a task
        expected<void, io::error> exit(int code) const {
            return async_exit(code).wait();
        }

        SGCL_API async::task<expected<void, io::error>> async_exit(int code) const;

        // The program's end by a signal ("TERM", "KILL" … without "SIG")
        // sent instead of a status; once
        // `exit_signal(...)` on this thread, `co_await async_exit_signal(...)` in a task
        expected<void, io::error> exit_signal(string_view name, bool core_dumped = false, string_view message = {}) const {
            return async_exit_signal(name, core_dumped, message).wait();
        }

        SGCL_API async::task<expected<void, io::error>> async_exit_signal(string_view name, bool core_dumped = false, string_view message = {}) const;

        // The client's agent, when it asked for its forwarding (ssh -A,
        // client::options::forward_agent): an auth-agent@openssh.com channel
        // opened to the client, as an agent of this side's; ssh_request_refused
        // when it did not ask, ssh_channel_refused when it refuses the channel
        // `agent(...)` on this thread, `co_await async_agent(...)` in a task
        expected<ssh::agent, io::error> agent() const {
            return async_agent().wait();
        }

        async::task<expected<ssh::agent, io::error>> async_agent() const {
            return _co_agent(_held());
        }

        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return (bool)_c;
        }

    private:
        SGCL_API static async::task<expected<ssh::agent, io::error>> _co_agent(tracked_ptr<detail::ServerSessionChannel> c) noexcept;

        friend struct detail::ServerSessionAccess;
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT explicit server_session(tracked_ptr<detail::ServerSessionChannel> c) noexcept
        : _c(std::move(c)) {
        }

        SGCL_INLINE_HOT server_session(sgcl::detail::FromWord, const tracked_ptr<detail::ServerSessionChannel>& w) noexcept
        : _c(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::ServerSessionChannel>& _handle_word() noexcept {
            return _c;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::ServerSessionChannel>& _handle_word() const noexcept {
            return _c;
        }

        SGCL_API static async::task<expected<void, io::error>> _exit(tracked_ptr<detail::ServerSessionChannel> c, std::string name, std::vector<uint8_t> extra) noexcept;

        // The word, or the logic_error of an empty handle: the one test of
        // every operation, before a task is made (DESIGN 1100)
        const tracked_ptr<detail::ServerSessionChannel>& _held() const {
            return io::detail::held(_c, "net::ssh::server_session");
        }

        tracked_ptr<detail::ServerSessionChannel> _c;
    };

    namespace detail {
        struct ServerSessionAccess {
            SGCL_INLINE_HOT static server_session make(const tracked_ptr<ServerSessionChannel>& c) noexcept {
                return server_session(c);
            }

            // The session's channel (the tests reach its connection so)
            SGCL_INLINE_HOT static const tracked_ptr<ServerSessionChannel>& channel(const server_session& s) noexcept {
                return s._c;
            }
        };
    }

    // A penalty per client address over failed logins (OpenSSH's
    // PerSourcePenalties, its figures): a connection that ends as a field
    // below says adds that time to its address's penalty; an address whose
    // penalty reaches `threshold` is refused new connections until the
    // penalty has run down (closed at the accept, nothing read or sent, as
    // past max_startups_per_address); connections in progress go on. The
    // penalty runs down in real time and holds `max` at most. Not counted: a
    // login that succeeded, a hook of the program's that threw, a
    // connection a cap refused, one without an IP address, an exempt one,
    // the server's own close() or shutdown()
    struct penalties {
        duration auth_failure = 5 * second;       // ended after failed authentications, none succeeding (sshd's authfail)
        duration grace_exceeded = 10 * second;    // login_grace_time passed before the authentication ended
        duration no_auth = duration::zero();      // ended after the key exchange with no authentication request but none (sshd: 1 s); zero: not counted
        duration threshold = 15 * second;         // refused only from this penalty on (min)
        duration max = 600 * second;              // the most an address holds
        uint32_t max_addresses = 65536;           // addresses held; when full, the one whose penalty ends first is dropped
        // The bits of an address a penalty is held by (sshd's
        // PerSourceNetBlockSize, 32:128): a peer changes its address
        // within its prefix and leaves its penalty behind, and fills the
        // table with as many rows; a server open to the IPv6 internet sets
        // ipv6_prefix 64, which puts a LAN behind one /64 under one
        // penalty. 1 to 32, 1 to 128: another is refused where serve() reads
        // the options (std::invalid_argument)
        uint8_t ipv4_prefix = 32;
        uint8_t ipv6_prefix = 128;
        net::ip_set exempt;                       // never penalised, asked of the address itself: a proxy, a monitor, a bastion
    };

    // An SSH server: a handle of one word with its settings beside it (as
    // http::server has them): copies share the connections and the
    // handler, the fields are read when serve() is called
    class server
    : public net::mixin::server<server> {
    public:
        using families = sgcl::families<net::family::server>;

        SGCL_API server() noexcept;

        server(const server&) = default;
        server& operator=(const server&) = default;

        // The handler of the sessions: a function of a server_session,
        // returning void, run on a thread of the blocking pool where it uses
        // the blocking forms (s.output().write(...)), or async::task<>, run
        // as a task that awaits the async_ forms; it runs once the client
        // started an exec, a shell or a subsystem, and the session ends when
        // it returns
        template<class Handler>
        server& handle(Handler h) {
            using R = std::invoke_result_t<Handler&, server_session>;
            detail::SessionHandler out;
            if constexpr (std::is_void_v<R>) {
                out.plain = function<void(server_session)>(std::move(h));
            } else {
                static_assert(std::is_same_v<R, async::task<>>, "a session handler returns void or async::task<>");
                out.awaited = function<async::task<>(server_session)>(std::move(h));
            }
            _set_handler(std::move(out));
            return *this;
        }

        // Listens on the address (":2222") and serves until shutdown() or
        // close(): then net::errc::server_closed
        // `serve(...)` on this thread, `co_await async_serve(...)` in a task
        async::task<expected<void, io::error>> async_serve(const string& address) const {
            return _co_serve_address(_impl, _settings(), address);
        }

        // The connections of a listener the program made
        // `serve(...)` on this thread, `co_await async_serve(...)` in a task
        SGCL_API async::task<expected<void, io::error>> async_serve(const net::listener& l) const;

        // The listeners closed, then the connections waited for until they
        // end (a limit: `co_await async::with_timeout(s.async_shutdown(), 10s)`,
        // then close())
        // `shutdown(...)` on this thread, `co_await async_shutdown(...)` in a task
        async::task<> async_shutdown() const noexcept {
            return _co_shutdown(_impl);
        }

        // At once: every listener and connection closed, every session's
        // stop() stopped
        SGCL_API void close() const;

        vector<ssh::private_key> host_keys;                 // one per kind at most is used; none: serve() fails; an empty key: serve() throws std::logic_error at the call
        vector<ssh::public_key> host_certificates;          // host certificates of those keys, offered as such
        // The authentication: a callback per method, the method offered when
        // its callback is set. The password as the client sent it, a view
        // read for the call: the server zeroes the packet's bytes after it
        // (a program keeping it writes crypto::secret_text(password))
        function<bool(const string& user, string_view password)> check_password;
        // A certificate reaches it once the server has checked it is
        // signed, of the user type, valid now, naming principals, its
        // critical options known and its source-address holding the
        // client's address; whether its authority and its principals let
        // the user in is the callback's (authorized_keys::allows decides
        // both as sshd does). It answers an authorization: a bool (true lets
        // in with no line, as so far) or one carrying an authorized_keys
        // line (allows' answer), whose options the server applies to the
        // login: no terminal, no forwarding or only to permitopen's and
        // permitlisten's places, no agent, a forced command, an
        // environment; with a certificate, both its extensions and the line
        // hold, and two forced commands that differ refuse the login. A line
        // sshd(8)'s parser refuses lets no one in, on_error told
        function<authorization(const string& user, const ssh::public_key& key)> check_public_key;
        // The same with the client's address (a key_login: the user, the
        // key, the client's endpoint), for a check that holds a key to where
        // it comes from (authorized_keys::allows(login) reads from="…");
        // asked in check_public_key's place when set
        function<authorization(const key_login& login)> check_key_login;
        // keyboard-interactive's answers to `prompts`, in their order, each
        // a secret read through as_string_view(): zeroed with the
        // response's bytes once the callback answered (a program keeping
        // one copies it, answers[i].clone())
        function<bool(const string& user, const vector<crypto::secret_text>& answers)> check_keyboard_interactive;
        vector<ssh::prompt> prompts = {ssh::prompt{string("Password: "), false}};   // keyboard-interactive's questions
        bool no_client_auth = false;                        // "none" lets anyone in
        int max_auth_tries = 6;                             // failures before the connection is ended
        duration login_grace_time = 120 * second;           // the handshake and the authentication; zero: none
        uint32_t max_sessions = 10;                         // a connection's sessions at once
        uint32_t max_packet = 32768;                        // a channel's largest data packet
        // Port forwarding: the user, the host and port asked for; refused
        // when unset, and before them when the user's certificate or
        // authorized_keys line forbids it or names other places
        // (permitopen, permitlisten). direct-tcpip is dialed by the server,
        // tcpip-forward listened on by it
        function<bool(const string& user, const string& host, uint16_t port)> allow_direct_tcpip;
        function<bool(const string& user, const string& host, uint16_t port)> allow_tcpip_forward;
        vector<string> kex;                                 // the algorithms, in order of preference; empty: the module's
        vector<string> host_key_algorithms;
        vector<string> ciphers;
        vector<string> macs;
        bool compression = false;                           // zlib@openssh.com taken when a client offers it first
        uint64_t rekey_bytes = uint64_t(1) << 30;
        duration rekey_interval = 3600 * second;
        duration keepalive_interval = duration::zero();     // keepalive@openssh.com when the client is silent this long
        string banner;                                      // sent before the authentication (RFC 4252 §5.4); empty: none
        function<void(const string&)> on_error;             // a handler's or a hook's exception, an accept's failure; a line on stderr by default
        // Handshakes and authentications in progress at once, of one serve()
        // (OpenSSH's MaxStartups, as a hard limit): a connection past them is
        // closed at once, nothing read or computed for it; zero: none. A
        // place is held until the authentication ends or login_grace_time
        // passes (with login_grace_time zero, a silent connection holds one
        // until it closes)
        uint32_t max_startups = 64;
        // Connections at once, of one serve(), from the accept to the
        // connection's end: one past them is closed at once, nothing read or
        // sent; zero: none. A connection may hold max_sessions sessions, each
        // up to 16 MiB of an SFTP listing
        uint32_t max_connections = 1000;
        // Authenticated connections of one user name at once, of one
        // serve(): one past them is sent SSH_MSG_DISCONNECT, too many
        // connections, where its USERAUTH_SUCCESS would go (no
        // authentication failure, on_error not told); zero: none. A shared
        // account (git hosting) raises it or sets zero
        uint32_t max_connections_per_user = 100;
        // Handshakes and authentications in progress at once from one IP
        // address (an IPv4-mapped one as its IPv4 one), of one serve(): one
        // past them is closed at once, as past max_startups; zero: none.
        // Clients behind one NAT share an address and its places
        uint32_t max_startups_per_address = 10;
        // The penalty per address of one serve() (ssh::penalties), on by
        // default; nullopt: none. Clients behind one NAT or one proxy share
        // an address and its penalty: such a server lists that address in
        // exempt or sets nullopt. A negative duration, a prefix out of its
        // range or max_addresses zero: serve() throws std::invalid_argument
        // at the call
        optional<ssh::penalties> penalties = ssh::penalties{};

    private:
        SGCL_API tracked_ptr<detail::ServerSettings> _settings() const;

        SGCL_API static async::task<expected<void, io::error>> _co_serve(tracked_ptr<detail::ServerImpl> impl, tracked_ptr<detail::ServerSettings> cfg, net::listener l) noexcept;

        SGCL_API static async::task<expected<void, io::error>> _co_serve_address(tracked_ptr<detail::ServerImpl> impl, tracked_ptr<detail::ServerSettings> cfg, string address) noexcept;

        SGCL_API static async::task<> _co_shutdown(tracked_ptr<detail::ServerImpl> impl) noexcept;

        SGCL_API void _set_handler(detail::SessionHandler out);

        tracked_ptr<detail::ServerImpl> _impl;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::ssh::server_session) == 8);
    static_assert(alignof(sgcl::net::ssh::server_session) == 8);
    static_assert(sizeof(sgcl::net::ssh::server) == 584);
    static_assert(alignof(sgcl::net::ssh::server) == 8);
}
#endif
// ABI layout end
