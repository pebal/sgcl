//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/async/channel.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/api.h>   // SGCL_API
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/error.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/writer.h>
#include <sgcl/net/ssh/config.h>
#include <sgcl/net/ssh/keys.h>
#include <sgcl/net/ssh/known_hosts.h>
#include <sgcl/net/ssh/types.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/socks5.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/core/function.h>

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// An SSH client (RFC 4251-4254): a connection to a server, its host key
// checked against known_hosts (or a callback of the program's), the user
// authenticated by keys (given, the user's files, the agent's), a password
// or keyboard-interactive answers; then sessions that run commands, shells
// and subsystems, connections opened through the server (direct-tcpip) and
// a listener on the server whose connections come back here
// (tcpip-forward).
//
//   auto c = net::ssh::client::connect("example.com:22", {.user = "me"});
//   auto r = c->run("uname -a");                     // r->out, r->status.code
//   net::connection db = *c->dial("10.0.0.5:5432");  // through the server
namespace sgcl::inline v1::net::ssh {
    class client;
    class session;

    namespace detail {
        class ClientConn;       // src/net/ssh/client_state.h (the library's alone)
        class SessionChannel;   // src/net/ssh/client_state.h
        struct ConnSettings;    // src/net/ssh/detail/conn.h
        struct ClientAuth;      // src/net/ssh/client_state.h
        struct ClientAccess;
        struct SessionAccess;
    }

    // A session (RFC 4254 §6): a remote program, a shell or a subsystem,
    // with its standard streams. A handle of one word, its copies the same
    // session. The requests come before the program starts (set_env,
    // request_pty), then one of exec, shell and subsystem; the streams are
    // read and written while it runs, and wait() gives how it ended
    class session {
    public:
        session() noexcept = default;

        // An environment variable for the program (the server may refuse:
        // OpenSSH takes only those its AcceptEnv names)
        // `set_env(...)` on this thread, `co_await async_set_env(...)` in a task
        expected<void, io::error> set_env(string_view name, string_view value) const {
            return async_set_env(name, value).wait();
        }

        SGCL_API async::task<expected<void, io::error>> async_set_env(string_view name, string_view value) const;

        // A pseudo-terminal for the program
        // `request_pty(...)` on this thread, `co_await async_request_pty(...)` in a task
        expected<void, io::error> request_pty(const ssh::pty& p = {}) const {
            return async_request_pty(p).wait();
        }

        SGCL_API async::task<expected<void, io::error>> async_request_pty(const ssh::pty& p = {}) const;

        // A command started (the user's shell runs it on the server)
        // `exec(...)` on this thread, `co_await async_exec(...)` in a task
        expected<void, io::error> exec(string_view command) const {
            return async_exec(command).wait();
        }

        SGCL_API async::task<expected<void, io::error>> async_exec(string_view command) const;

        // The user's login shell started
        // `shell(...)` on this thread, `co_await async_shell(...)` in a task
        expected<void, io::error> shell() const {
            return async_shell().wait();
        }

        async::task<expected<void, io::error>> async_shell() const {
            return _start("shell", std::vector<uint8_t>());
        }

        // A subsystem started ("sftp")
        // `subsystem(...)` on this thread, `co_await async_subsystem(...)` in a task
        expected<void, io::error> subsystem(string_view name) const {
            return async_subsystem(name).wait();
        }

        SGCL_API async::task<expected<void, io::error>> async_subsystem(string_view name) const;

        // The terminal's new size (no answer is asked for)
        // `window_change(...)` on this thread, `co_await async_window_change(...)` in a task
        expected<void, io::error> window_change(uint32_t columns, uint32_t rows) const {
            return async_window_change(columns, rows).wait();
        }

        SGCL_API async::task<expected<void, io::error>> async_window_change(uint32_t columns, uint32_t rows) const;

        // A signal to the program: "TERM", "INT", "KILL", "HUP" … without
        // "SIG" (no answer is asked for; OpenSSH delivers them since 7.9)
        // `signal(...)` on this thread, `co_await async_signal(...)` in a task
        expected<void, io::error> signal(string_view name) const {
            return async_signal(name).wait();
        }

        SGCL_API async::task<expected<void, io::error>> async_signal(string_view name) const;

        // The program's standard input: what is written goes to it; close()
        // sends the end (EOF)
        SGCL_API io::writer input() const;

        // The program's standard output and error, read as they come
        SGCL_API io::reader output() const;

        SGCL_API io::reader error_output() const;

        // The end of the program's input (EOF): input().close()
        // `close_input(...)` on this thread, `co_await async_close_input(...)` in a task
        expected<void, io::error> close_input() const {
            return async_close_input().wait();
        }

        SGCL_API async::task<expected<void, io::error>> async_close_input() const;

        // How the program ended, once the server closed the session: its
        // exit code or signal. What the program writes from here on and
        // what is not read yet of its output is dropped (a session waited
        // for never holds the server up on a full window)
        // `wait(...)` on this thread, `co_await async_wait(...)` in a task
        expected<exit_status, io::error> wait() const {
            return async_wait().wait();
        }

        async::task<expected<exit_status, io::error>> async_wait() const {
            return _co_wait(_held(), true);
        }

        // The session closed at once (the program may go on; the server
        // decides)
        SGCL_API expected<void, io::error> close() const;

        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return (bool)_c;
        }

    private:
        friend class client;
        friend struct detail::SessionAccess;
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT explicit session(tracked_ptr<detail::SessionChannel> c) noexcept
        : _c(std::move(c)) {
        }

        SGCL_INLINE_HOT session(sgcl::detail::FromWord, const tracked_ptr<detail::SessionChannel>& w) noexcept
        : _c(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::SessionChannel>& _handle_word() noexcept {
            return _c;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::SessionChannel>& _handle_word() const noexcept {
            return _c;
        }

        SGCL_API async::task<expected<void, io::error>> _request(const char* name, std::vector<uint8_t> extra) const;

        // exec, shell or subsystem: the agent's forwarding asked for first
        // when the connection forwards it
        async::task<expected<void, io::error>> _start(const char* name, std::vector<uint8_t> extra) const {
            return _co_start(_held(), name, std::move(extra));
        }

        // The word, or the logic_error of an empty handle: the one test of
        // every operation, before a task is made (DESIGN 1100)
        const tracked_ptr<detail::SessionChannel>& _held() const {
            return io::detail::held(_c, "net::ssh::session");
        }

        SGCL_API static async::task<expected<void, io::error>> _co_start(tracked_ptr<detail::SessionChannel> c, std::string name, std::vector<uint8_t> extra) noexcept;

        SGCL_API static async::task<expected<exit_status, io::error>> _co_wait(tracked_ptr<detail::SessionChannel> c, bool discard) noexcept;

        tracked_ptr<detail::SessionChannel> _c;
    };

    // An SSH client connection: a handle of one word, its copies the same
    // connection, safe from many tasks and threads (sessions, forwarded
    // connections and requests share it). close() ends it, and with it
    // every session and forwarded connection

    class client {
    public:
        // How a connection is made and authenticated
        struct options {
            string user;                                    // empty: $USER
            vector<ssh::private_key> keys;                  // tried in order; none: ~/.ssh/id_ed25519, id_ecdsa, id_rsa (those without a passphrase); an empty key: connect throws std::logic_error at the call
            vector<ssh::public_key> certificates;           // offered before the key each certifies
            bool agent = true;                              // the keys of the agent at $SSH_AUTH_SOCK after those
            crypto::secret_text password;                   // tried after the keys when not empty; zeroed when the authentication ends
            // keyboard-interactive (RFC 4256): the answers to the server's
            // questions (name, instruction, prompts), each a secret (a
            // password, a one-time code), zeroed once written into the
            // response; none: not tried
            function<vector<crypto::secret_text>(const string&, const string&, const vector<ssh::prompt>&)> keyboard_interactive;
            optional<ssh::known_hosts> known_hosts;         // none: known_hosts::load() of the user's file
            // the host key decided by the program instead of known_hosts:
            // the address ("host:port") and the key; an error refuses it
            function<expected<void, io::error>(const string&, const ssh::public_key&)> host_key_callback;
            bool insecure_ignore_host_key = false;          // any host key taken unchecked (tests only)
            duration timeout = 30 * second;                 // the dial, the handshake and the authentication together
            async::stop_token stop;                         // the connect cancelled
            // How the connection is made; tcp::connect by default
            function<async::task<expected<net::connection, io::error>>(const string&, async::stop_token)> dial;
            vector<string> kex;                             // the algorithms, in order of preference; empty: the module's
            vector<string> host_key_algorithms;
            vector<string> ciphers;
            vector<string> macs;
            bool compression = false;                       // zlib@openssh.com offered first
            uint64_t rekey_bytes = uint64_t(1) << 30;       // a new key exchange after this many bytes either way
            duration rekey_interval = 3600 * second;        // or after this long
            duration keepalive_interval = duration::zero(); // keepalive@openssh.com when the server is silent this long; zero: none
            bool forward_agent = false;                     // the agent forwarded to the sessions' servers
            function<void(const string&)> banner;           // the server's banner before the authentication (RFC 4252 §5.4); none: dropped
            // Jump hosts (ssh -J, ProxyJump): "[user@]host[:port]" in order,
            // each reached through the one before it (direct-tcpip), the
            // first by `dial`; each authenticated with these options' keys
            // and agent, its own user when it names one (the password,
            // keyboard-interactive and forward_agent are the target's
            // alone); empty: none
            vector<string> jump;
            // A jump host's own credentials: called for each one (of jump,
            // or of the configuration's ProxyJump) with its address
            // ("host:port") and the options it is to be authenticated with
            // (these options' user, keys, certificates and agent; no
            // password, keyboard-interactive or agent forwarding), which it
            // may change: a bastion's password or its two-factor prompts.
            // What chains the hops (jump, dial, forward_agent) stays as the
            // client sets it. Unset: the hops get these options as said
            function<void(const string& address, options& hop)> jump_options;
        };

        client() noexcept = default;

        // A connection to "host:port", authenticated
        // `connect(...)` on this thread, `co_await async_connect(...)` in a task
        static expected<client, io::error> connect(const string& address) {
            return async_connect(address, options()).wait();
        }

        SGCL_API static async::task<expected<client, io::error>> async_connect(string address) noexcept;

        // `connect(...)` on this thread, `co_await async_connect(...)` in a task
        static expected<client, io::error> connect(const string& address, const options& o) {
            return async_connect(address, o).wait();
        }

        SGCL_API static async::task<expected<client, io::error>> async_connect(string address, options o);

        // The same over a connection there is (one through a proxy, a
        // test's pipe in memory); known_hosts is asked about its remote
        // endpoint. The transport is closed when it fails
        // `connect(...)` on this thread, `co_await async_connect(...)` in a task
        static expected<client, io::error> connect(const net::connection& transport, const options& o) {
            return async_connect(transport, o).wait();
        }

        SGCL_API static async::task<expected<client, io::error>> async_connect(net::connection transport, options o);

        // A connection to a host as the user's `ssh host` makes it, its
        // settings resolved by the configuration (config::resolve, `ssh
        // -G`): HostName, Port, User (the options' when set), IdentityFile
        // (the options' keys when given), ProxyJump (each hop resolved by
        // the configuration too, the first one's own ProxyJump and
        // ProxyCommand honoured), ProxyCommand (the options' dial when set).
        // "user@host" names the user. known_hosts is asked about the
        // HostName and port. A host or user (here or in options::jump) that
        // breaks OpenSSH 9.6's rules for names (detail::shell_safe_name: a
        // shell's character, a control character, a '-' in front …) is
        // invalid_address: ProxyCommand's %h, %n and %r put them into a
        // shell's line. config::resolve's error for the host or a hop
        // (invalid_ssh_config: a name, a user or an expansion past its
        // limit) before anything is dialed; an empty host name (an empty
        // name, HostName "") is invalid_address
        // `connect(...)` on this thread, `co_await async_connect(...)` in a task
        static expected<client, io::error> connect(const string& host, const ssh::config& c) {
            return async_connect(host, c, options()).wait();
        }

        SGCL_API static async::task<expected<client, io::error>> async_connect(string host, ssh::config c) noexcept;

        static expected<client, io::error> connect(const string& host, const ssh::config& c, const options& o) {
            return async_connect(host, c, o).wait();
        }

        SGCL_API static async::task<expected<client, io::error>> async_connect(string host, ssh::config c, options o);

        // A command run in a session of its own, its output and error read
        // whole, how it ended (a code other than 0 is not an error: it is
        // in the result's status)
        // `run(...)` on this thread, `co_await async_run(...)` in a task
        expected<run_result, io::error> run(const string& command) const {
            return async_run(command).wait();
        }

        async::task<expected<run_result, io::error>> async_run(const string& command) const {
            return _co_run(_held(), command);
        }

        // A new session
        // `open_session(...)` on this thread, `co_await async_open_session(...)` in a task
        [[nodiscard]] expected<session, io::error> open_session() const {
            return async_open_session().wait();
        }

        async::task<expected<session, io::error>> async_open_session() const {
            return _co_session(_held());
        }

        // A connection to "host:port" made by the server (direct-tcpip, RFC
        // 4254 §7.2): ssh -L's way
        // `dial(...)` on this thread, `co_await async_dial(...)` in a task
        expected<net::connection, io::error> dial(const string& address) const {
            return async_dial(address).wait();
        }

        async::task<expected<net::connection, io::error>> async_dial(const string& address) const {
            return _co_dial(_held(), address);
        }

        // A listener on the server at "host:port" (tcpip-forward, RFC 4254
        // §7.1: ssh -R's way); its connections come here. ":0" lets the
        // server choose the port, which local_endpoint() then holds; an
        // empty host is every address of the server's, "localhost" its
        // loopback. Its close cancels the forwarding
        // `listen(...)` on this thread, `co_await async_listen(...)` in a task
        expected<net::listener, io::error> listen(const string& address) const {
            return async_listen(address).wait();
        }

        async::task<expected<net::listener, io::error>> async_listen(const string& address) const {
            return _co_listen(_held(), address);
        }

        // A SOCKS5 proxy here whose connections the server makes (ssh -D,
        // OpenSSH's DynamicForward): each CONNECT a direct-tcpip channel to
        // its target, the name resolved by the server. Serves the address
        // ("127.0.0.1:1080") or the listener until this connection ends
        // (then nothing for its close, its error otherwise) or the
        // listener is closed (net::errc::server_closed). BIND and UDP
        // ASSOCIATE are refused (SSH has no way for them); the options'
        // authentication and rules, a socks5::server's, are taken as given.
        // The forms without a server serve through a default one without a
        // share of one address (every client of a local proxy is
        // 127.0.0.1): max_connections_per_address 0, its max_connections
        // the default's (DESIGN 1144); it serves this machine's clients
        // alone, judged per client, never per listener (DESIGN 1465): a
        // client with an address (a TCP peer's, or the source a PROXY
        // header gives) by the loopback networks (clients 127.0.0.0/8 and
        // ::1), also where the address listened on is wider (":1080" is
        // every interface), a client from elsewhere closed at once; a
        // client without one only when its connection is a Unix socket's
        // own, reached from this machine alone (one whose PROXY header
        // gives no address is closed). A gateway passes a server of its
        // own, with authenticate
        // `serve_socks5(...)` on this thread, `co_await async_serve_socks5(...)` in a task
        expected<void, io::error> serve_socks5(const string& address) const {
            return async_serve_socks5(address).wait();
        }

        async::task<expected<void, io::error>> async_serve_socks5(string address) const {
            return _co_socks5(_held(), std::move(address), net::listener(), _default_socks5());
        }

        expected<void, io::error> serve_socks5(const net::listener& l) const {
            return async_serve_socks5(l).wait();
        }

        SGCL_API async::task<expected<void, io::error>> async_serve_socks5(net::listener l) const;

        expected<void, io::error> serve_socks5(const net::listener& l, const net::socks5::server& proxy) const {
            return async_serve_socks5(l, proxy).wait();
        }

        SGCL_API async::task<expected<void, io::error>> async_serve_socks5(net::listener l, net::socks5::server proxy) const;

        // keepalive@openssh.com sent and its answer awaited: whether the
        // server still answers
        // `keepalive(...)` on this thread, `co_await async_keepalive(...)` in a task
        expected<void, io::error> keepalive() const {
            return async_keepalive().wait();
        }

        async::task<expected<void, io::error>> async_keepalive() const {
            return _co_keepalive(_held());
        }

        // Until the connection ends (the server's disconnect, a failure,
        // close()): its error, ssh_disconnected for a plain end
        // `wait(...)` on this thread, `co_await async_wait(...)` in a task
        expected<void, io::error> wait() const {
            return async_wait().wait();
        }

        async::task<expected<void, io::error>> async_wait() const {
            return _co_wait(_held());
        }

        // The connection ended now: every session, forwarded connection and
        // listener ends with it
        SGCL_API expected<void, io::error> close() const;

        SGCL_API bool is_closed() const;

        // The server's host key (a certificate's blob when it sent one)
        SGCL_API ssh::public_key host_key() const;

        // The server's version line ("SSH-2.0-OpenSSH_10.2")
        SGCL_API string server_version() const;

        // The user authenticated
        SGCL_API string user() const;

        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return (bool)_c;
        }

    private:
        friend struct detail::ClientAccess;
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT explicit client(tracked_ptr<detail::ClientConn> c) noexcept
        : _c(std::move(c)) {
        }

        SGCL_INLINE_HOT client(sgcl::detail::FromWord, const tracked_ptr<detail::ClientConn>& w) noexcept
        : _c(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::ClientConn>& _handle_word() noexcept {
            return _c;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::ClientConn>& _handle_word() const noexcept {
            return _c;
        }

        SGCL_API static detail::ConnSettings _settings(const options& o);

        // An empty key in o.keys: its logic_error, at the call of a connect
        // before a task is made (DESIGN 1100)
        SGCL_API static void _check_keys(const options& o);

        // The keys the authentication offers: the program's (each after the
        // certificates of it), or the user's files; then the agent's
        SGCL_API static async::task<detail::ClientAuth> _auth_of(options o) noexcept;

        // A jump host's options: what is the target's kept from it. The
        // password and keyboard-interactive's answers go to the target only,
        // and the agent is forwarded to the target only (ssh -J's hops are
        // ssh -W without -A): a jump host authenticates the user by the
        // keys and the agent's keys, which sign for its session alone
        SGCL_API static void _as_hop(options& x) noexcept;

        // A jump host's options: _as_hop's, then the program's own for it
        // (options::jump_options), what chains the hops kept as it was
        SGCL_API static void _for_hop(const options& base, const string& address, options& x);

        // The hops of options::jump and the target: each through the one before
        SGCL_API static async::task<expected<client, io::error>> _co_jump(string address, options o) noexcept;

        // A chain of connections: the first dialed, each next through the
        // one before it; the last one's client holds the others, closed with it
        SGCL_API static async::task<expected<client, io::error>> _co_through(vector<string> addresses, vector<options> each) noexcept;

        // The options of a host resolved by the configuration
        SGCL_API static options _options_for(const options& base, const host_config& h, bool target);

        // The first hop of a chain resolved: its own ProxyJump before it
        // (as ssh's ProxyJump honours the first hop's), at most 8 deep
        SGCL_API static optional<io::error> _expand_first(const ssh::config& c, std::string_view spec, const options& base, vector<string>& addresses, vector<options>& each, int depth);

        // A later hop: resolved by the configuration, its own ProxyJump and
        // ProxyCommand not used (the chain reaches it)
        SGCL_API static optional<io::error> _expand_rest(const ssh::config& c, std::string_view spec, const options& base, vector<string>& addresses, vector<options>& each);

        SGCL_API static async::task<expected<client, io::error>> _co_connect_config(string host, ssh::config c, options o) noexcept;

        SGCL_API static async::task<expected<client, io::error>> _co_connect(string address, net::connection transport, options o) noexcept;

        SGCL_API static async::task<expected<void, io::error>> _co_handshake(tracked_ptr<detail::ClientConn> conn, options o) noexcept;

        SGCL_API static async::task<void> _watch_stop(tracked_ptr<detail::ClientConn> conn, async::stop_token stop, tracked_ptr<async::detail::ChannelState<void>> done) noexcept;

        SGCL_API static async::task<expected<session, io::error>> _co_session(tracked_ptr<detail::ClientConn> conn) noexcept;

        SGCL_API static async::task<expected<string, io::error>> _co_read_all(io::reader r) noexcept;

        SGCL_API static async::task<expected<run_result, io::error>> _co_run(tracked_ptr<detail::ClientConn> conn, string command) noexcept;

        SGCL_API static async::task<expected<void, io::error>> _co_socks5(tracked_ptr<detail::ClientConn> conn, string address, net::listener l, net::socks5::server proxy) noexcept;
        // the server of the forms that take none: no share of one address
        SGCL_API static net::socks5::server _default_socks5();

        SGCL_API static async::task<expected<net::connection, io::error>> _co_dial(tracked_ptr<detail::ClientConn> conn, string address) noexcept;

        SGCL_API static async::task<expected<net::listener, io::error>> _co_listen(tracked_ptr<detail::ClientConn> conn, string address) noexcept;

        SGCL_API static async::task<expected<void, io::error>> _co_keepalive(tracked_ptr<detail::ClientConn> conn) noexcept;

        SGCL_API static async::task<expected<void, io::error>> _co_wait(tracked_ptr<detail::ClientConn> conn) noexcept;

        // The word, or the logic_error of an empty handle: the one test of
        // every operation, before a task is made (DESIGN 1100)
        const tracked_ptr<detail::ClientConn>& _held() const {
            return io::detail::held(_c, "net::ssh::client");
        }

        tracked_ptr<detail::ClientConn> _c;
    };

    namespace detail {
        // A session's channel, for the modules over it (sftp: a deadline on
        // its reads while it waits for the server's VERSION)
        struct SessionAccess {
            SGCL_API static void set_read_deadline(const session& s, time_point t) noexcept;
        };

        struct ClientAccess {
            SGCL_INLINE_HOT static const tracked_ptr<ClientConn>& conn(const client& c) noexcept {
                return c._c;
            }

            // the server the forms of serve_socks5 without one run, for tests
            static net::socks5::server default_socks5() {
                return client::_default_socks5();
            }
        };
    }
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::ssh::session) == 8);
    static_assert(alignof(sgcl::net::ssh::session) == 8);
    static_assert(sizeof(sgcl::net::ssh::client) == 8);
    static_assert(alignof(sgcl::net::ssh::client) == 8);
    static_assert(sizeof(sgcl::net::ssh::client::options) == 512);
    static_assert(alignof(sgcl::net::ssh::client::options) == 8);
}
#endif
// ABI layout end
