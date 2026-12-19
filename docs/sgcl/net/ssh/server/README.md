[sgcl](../../../README.md) › [net](../../README.md) › [ssh](../README.md)

# sgcl::net::ssh::server

```cpp
#include <sgcl/net/ssh/server.h>   // or <sgcl/net/ssh.h>

namespace sgcl::net::ssh {
    class server
    : public net::mixin::server<server> {
    public:
        using families = sgcl::families<net::family::server>;
    };
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

`net::ssh::server` is an SSH server built the way [http::server](../../http/server/README.md) is: its host keys and
settings are fields, a [handler](handle.md) gets each session, [serve](serve.md) listens and runs a task per
connection, [shutdown](shutdown.md) or [close](close.md) ends it. Go's `ssh.ServerConfig` and the loop a program
writes around `ssh.NewServerConn`, in one. The user is authenticated by the program's callbacks, one per method:
`check_password`, `check_public_key` (with [authorized_keys::allows](../authorized_keys/allows.md) for OpenSSH's file
and its certificate authorities) or `check_key_login` (the same with the client's address) and
`check_keyboard_interactive`; a method is offered when its callback is set. A key's check answers an
[authorization](../authorization/README.md), the line `allows` decided by carried in it, and the server holds the
login to that line's options as sshd(8) does. A session is handed to the handler as a
[server_session](../server_session/README.md) once the client started a command, a shell or a subsystem, with its
terminal, its environment and its streams; the handler is the program, and the session ends when it returns. Port
forwarding both ways is the program's to allow, by `allow_direct_tcpip` and `allow_tcpip_forward`.

Nothing is run by the server on its own: no system login, no shell, no PAM, no privilege separation. What a user may
do is what the handler does.

## Rules

- A handler is a function of a `server_session` that returns `void`, run on a thread of the blocking pool, where it
  uses the blocking forms (`s.output().write(...)`), or `async::task<>`, run as a task that awaits the `async_` forms.
  It runs in a task of its own per session; one that throws sends exit status 1, and `on_error` hears of it.
- When the handler returns, the session ends: the exit status (0 unless [exit](../server_session/exit.md) or
  [exit_signal](../server_session/exit_signal.md) sent one), the end of its output and the close go out together.
- The fields are read when `serve` is called, for the connections that `serve` accepts; the handler is shared by the
  copies of the server.
- `login_grace_time` (120 s) bounds the handshake and the authentication of a connection; `max_auth_tries` (6)
  failures end it, as OpenSSH's MaxAuthTries; `max_sessions` (10) bounds its sessions at once; `max_startups` (64)
  bounds the connections in their handshake or authentication at once, as OpenSSH's MaxStartups: one past it is
  closed as it is accepted.
- Three more bounds hold what one client may take: `max_connections` (1000) the connections at once, from the accept
  to their end, one past it closed as it is accepted; `max_startups_per_address` (10) the handshakes and
  authentications at once from one IP address (the connection's remote address without its port, an IPv4-mapped one
  counted as its IPv4 one, so a client counts once whichever listener it reaches), one past it closed as past
  `max_startups`; `max_connections_per_user` (100) the authenticated connections of one user name at once, one past
  it ended where its success would be sent, by SSH_MSG_DISCONNECT with reason 12, too many connections (RFC 4253
  §11.1), "too many connections of the user": not a failed authentication (`max_auth_tries` does not count it,
  `on_error` does not hear of it), and its client's [connect](../client/connect.md) fails with
  `net::errc::ssh_disconnected` and that text. A place goes back when what it bounds ends: a connection's at its end,
  a handshake's when its authentication ends or the connection closes before. Clients behind one NAT share an address
  and its places, and the users of a shared account (git hosting's) one name: such a server raises the bound or sets
  it to zero, no limit.
- An address that keeps failing to log in is held back by `penalties` ([penalties](../penalties.md), OpenSSH's
  PerSourcePenalties, on by default): a connection that ends after failed authentications, or when
  `login_grace_time` passed, adds to its address's penalty, and from 15 s of penalty on the address's new
  connections are closed as they are accepted, as past `max_startups`, until the penalty has run down. A login that
  succeeded and a callback that threw add nothing. Clients behind one NAT or proxy share the penalty: such a server
  lists the address in `exempt` or sets `nullopt`.
- Every bound counts the connections of one `serve` (or `async_serve`) call: a server serving two listeners counts
  each apart.
- A login callback of the program's that throws (`check_password`, `check_public_key`, `check_key_login`,
  `check_keyboard_interactive`) ends that connection alone: the client is sent SSH_MSG_DISCONNECT, reason 11 (by
  application, RFC 4253 §11.1), "internal error", and its [connect](../client/connect.md) fails with
  `net::errc::ssh_disconnected`; the connection's places are given back (its connection's, its handshake's, its
  user's) as at any end. `allow_direct_tcpip` or `allow_tcpip_forward` that throws refuses that request alone (the
  client's dial or forward fails, as when the callback answers `false`) and the connection goes on. Either way
  `on_error` is told once, with the client's address, the callback's name and the exception's `what()` (a constant
  text for an exception that is no `std::exception`), nothing of it reaches the client, and the server goes on
  serving; nothing reaches [on_unhandled](../../../async/on_unhandled.md). What `on_error` itself throws is dropped: it
  never ends a connection or skips its end.
- A user certificate is checked before `check_public_key` sees it: its signature, the user type, its validity now,
  principals named (one without them is refused, as sshd refuses it), no critical option but `force-command` and
  `source-address`, each once, and the client's address within `source-address`. The callback decides on the
  authority that signed it and on its principals: [authorized_keys::allows](../authorized_keys/allows.md) holds the
  user to them, or to a cert-authority line's `principals="…"`; a callback that checks the authority alone lets a
  certificate in as any user ([public_key::certified_for](../public_key/certified_for.md) checks both in one call).
  `check_key_login` gets the same with the client's address ([key_login](../key_login.md)), for a key held to where it
  comes from.
- A user certificate's extensions hold its session, as sshd holds them: without `permit-pty` no terminal, without
  `permit-port-forwarding` neither direct-tcpip nor tcpip-forward (whatever `allow_direct_tcpip` and
  `allow_tcpip_forward` say), without `permit-agent-forwarding` no agent; X11 is not served. A login by a plain key, a
  password or keyboard-interactive is held by the callbacks alone, and by the line of a key's authorization.
- The authorized_keys line of a key's [authorization](../authorization/README.md) (the one
  [allows](../authorized_keys/allows.md) let the key in by, or one the program made) holds the login as sshd(8)
  holds it, in the line's order: `no-pty`, `no-port-forwarding`, `no-agent-forwarding` and `restrict` refuse what
  they name (the flags `pty`, `port-forwarding`, `agent-forwarding` after `restrict` allow it again), `permitopen` and
  `permitlisten` let a forwarding go only to a listed place before its callback is asked, `command="…"` runs in place
  of what the client asked, an exec, a shell or a subsystem, and `environment` is in the session's
  [env](../server_session/env.md) over the client's variables (the table on
  [authorized_keys](../authorized_keys/README.md)). With a certificate, the line of its authority and the
  certificate's extensions hold it together, the most restrictive of the two; the certificate's `force-command` runs
  as a line's `command` does, and one that differs from its line's lets no one in, as sshd accepts such a certificate
  only when the two commands are identical. The line is read once, when the login succeeds, and every later request
  of the connection meets it: a session's requests, a second session, a forwarding before any session, after a new
  key exchange. A line whose options sshd's parser refuses lets no one in: the attempt fails as a refused one
  (counted by `max_auth_tries` and the penalties) and `on_error` is told
  `check_public_key: the line of its authorization is one sshd(8) refuses` (or `check_key_login`), once for a key
  offered.
- A host key whose RSA signature does not verify with its public key (a fault in the computation) signs nothing:
  the key exchange of a connection that negotiated its algorithm ends (`net::errc::ssh_handshake`, which `on_error`
  does not hear of), its client sees the connection closed at once, and the server goes on serving the next
  connection.
- A peer that keeps sending and does not read what the server answers meets TCP's backpressure: past 1 MB of answers
  not yet written the server reads nothing more from it until they are; past it during a key exchange the
  connection is ended.
- A client may give keyboard-interactive up for another request (RFC 4256 §3): the request is served, and the method
  given up counts as a failure.
- The password reaches `check_password` as `string_view`, the bytes the client sent, read for the call and not kept:
  the password string of the USERAUTH_REQUEST (RFC 4252 §8) is read in the server's copy of the decrypted packet,
  whose bytes the server zeroes once the request is answered, by the hook or by a refusal before it (a service
  other than ssh-connection, a password change with its old and new password, a malformed request, no hook); a
  program that keeps the password copies it
  into a [crypto::secret_text](../../../crypto/secret_text/README.md). A lambda written
  `(const string&, const string&)` does not compile, since a `string` is made of a view only explicitly; it would
  make a managed copy of the password for each call, which nobody zeroes: the hook is written
  `(const string& user, string_view password)`.
- `serve` and `shutdown` block the calling thread, the connections served on the scheduler meanwhile; a task awaits
  `async_serve` and `async_shutdown`.

## How it works

Each accepted connection is checked against its address's penalty, `max_connections`, `max_startups` and its
address's `max_startups_per_address` before anything is read from it: one refused or past a bound is closed there,
with nothing read, sent or computed, and its descriptor goes back at once. The penalties are a table of their own,
bounded by `max_addresses` rows, as [penalties](../penalties.md) says. The places of each user and each address are counted in two tables
of the `serve` call, each a tree ordered by its key under a lock of the call, never hashed (the keys come from the
peers): a row per user with an authenticated connection, at most `max_connections` rows, and a row per address
(without its port, an IPv4-mapped one as its IPv4 one) with a handshake in progress, at most `max_startups` rows
(`max_connections` when `max_startups` is zero); with `max_connections` zero the users' table, and with both zero the
addresses' table, has no bound but the connections alive. A row goes when its count comes back to zero. A
connection's entry and its end each cost O(log rows) comparisons in one table, under its lock, and make or free at
most one row, whatever the order the keys come in; the users' table takes 96 bytes a user name, a row of 64 and the
name's block of 32, as its test measures with names of 24 bytes. A connection without an IP address (a Unix socket's)
counts in no address's row.

A connection's transport zeroes its packets once handled, and its blocking channel writes run on the calling thread
when nothing stands before them, as the [client](../client/README.md)'s section "How it works" says of both sides.

## Member objects

| Member | Description |
|---|---|
| `host_keys` | the server's keys, one of each kind at most used; the host key algorithms offered are those of the keys given; none: `serve` refuses (`EINVAL`); an empty key (default-constructed): `serve` throws its `std::logic_error` at the call |
| `host_certificates` | host certificates of those keys, offered as their own algorithms (`ssh-ed25519-cert-v01@openssh.com` …); none by default |
| `check_password` | a `function<bool(const string& user, string_view password)>`: whether a user's password lets them in; unset: the method not offered |
| `check_public_key` | a `function<authorization(const string& user, const ssh::public_key& key)>`: whether a user's key lets them in, and the authorized_keys line it holds the login to ([authorization](../authorization/README.md); a callback answering `bool` lets in with no line); a certificate once the server has checked it (see the rules), its authority and principals the callback's; unset: not offered |
| `check_key_login` | the same with the client's address, a `function<authorization(const key_login& login)>`: a [key_login](../key_login.md) (user, key, client's endpoint); asked in `check_public_key`'s place when set; unset by default |
| `check_keyboard_interactive` | a `function<bool(const string& user, const vector<crypto::secret_text>& answers)>`: whether a user's answers to `prompts`, in their order, let them in; each answer a secret read through `as_string_view()`, zeroed with the response's bytes once the callback has answered, and when the response is refused before it (a count of answers other than the prompts'); a program that keeps one copies it, `answers[i].clone()`; unset: not offered |
| `prompts` | keyboard-interactive's questions, `Password: ` without echo by default |
| `no_client_auth` | the method `none` lets anyone in; `false` by default |
| `max_auth_tries` | the failures before the connection is ended, 6 by default |
| `login_grace_time` | the handshake and the authentication of a connection, 120 s by default; zero: none |
| `max_sessions` | a connection's sessions at once, 10 by default |
| `max_startups` | the connections in their handshake or authentication at once, of one `serve`; one past it is closed at once, nothing read or computed for it; a place is held until the authentication ends or `login_grace_time` passes (with no grace time, until the connection closes); 64 by default, zero: no limit |
| `max_connections` | the connections at once, of one `serve`, from the accept to their end; one past it is closed at once, nothing read or sent (its client sees the connection end before the server's version line: `connect` fails with `net::errc::ssh_disconnected`, or with the system's reset when the close finds data unread); a place is held until the connection ends; 1000 by default, as a connection may hold `max_sessions` sessions and each up to 16 MiB of an SFTP listing; zero: no limit |
| `max_connections_per_user` | the authenticated connections of one user name at once, of one `serve`; one past it is sent SSH_MSG_DISCONNECT, reason 12 (too many connections) and "too many connections of the user", where its USERAUTH_SUCCESS would go, and its `connect` fails with `net::errc::ssh_disconnected` naming it; not an authentication failure, `on_error` not told; a place is held until the connection ends; 100 by default, a shared account raises it; zero: no limit |
| `max_startups_per_address` | the connections in their handshake or authentication at once from one IP address (the remote one without its port, an IPv4-mapped address counted as its IPv4 one), of one `serve`; one past it is closed at once, as past `max_startups`; a place is held as `max_startups` holds one; clients behind one NAT share it; a connection without an IP address counts in none; 10 by default, zero: no limit |
| `penalties` | the penalty per client address over failed logins, an optional [penalties](../penalties.md), OpenSSH's figures by default; `nullopt`: none; a negative duration, a prefix out of its range or `max_addresses` zero: `serve` throws `std::invalid_argument` at the call |
| `max_packet` | a channel's largest data packet, 32 KB by default |
| `allow_direct_tcpip` | whether a user's connection through the server to a host and port is made (the server dials it); unset: refused |
| `allow_tcpip_forward` | whether a user's listener on the server at a host and port is made; unset: refused |
| `kex`, `host_key_algorithms`, `ciphers`, `macs` | the algorithms offered, in order of preference; empty: the module's |
| `compression` | zlib@openssh.com taken when a client offers it first; `false` by default |
| `rekey_bytes`, `rekey_interval` | a new key exchange after so many bytes either way (1 GB) or so long (an hour); and after 2^31 packets either way whatever they say (RFC 4344: the sequence numbers never repeat under one key) |
| `keepalive_interval` | keepalive@openssh.com sent when a client is silent this long, three unanswered end it; zero by default: none |
| `banner` | a text sent to the client before the authentication (RFC 4252 §5.4); empty by default: none |
| `on_error` | a handler's or a callback's exception, an accept's failure; a line on stderr by default |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](server.md) | a server with no sessions served yet |
| [handle](handle.md) | the handler of the sessions |
| [serve, async_serve](serve.md) | listens and serves |
| [shutdown, async_shutdown](shutdown.md) | the listeners closed, the connections waited for |
| [close](close.md) | everything closed at once |

#### From net::mixin::server

[mixin::server](../../mixin/server/README.md): the forms for a thread, each the `async_` form above waited for; the
pages above say what this server does in them.

| Function | Description |
|---|---|
| [serve](../../mixin/server/serve.md) | serves an address or a listener on the calling thread |
| [shutdown](../../mixin/server/shutdown.md) | ends gracefully, on the calling thread |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/ssh.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::ssh::server srv;
    srv.host_keys = {net::ssh::private_key::generate()};
    srv.check_password = [](const string& user, string_view password) {
        return user == "ann" && password == "secret";
    };
    srv.handle([](net::ssh::server_session s) -> async::task<> {
        co_await s.output().async_write("hello, " + s.user() + ": " + s.command());
        co_await s.async_exit(0);
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    async::go(srv.async_serve(l));

    net::ssh::client::options o;
    o.user = "ann";
    o.password = "secret";
    o.insecure_ignore_host_key = true;  // the server's key was made just now
    net::ssh::client c = net::ssh::client::connect(l.local_endpoint().to_string(), o);
    println("{}", c.run("uptime")->out);
    srv.close();
}
```

Output:

```text
hello, ann: uptime
```

## See also

- [family::server](../../family/server.md): the family it declares
- [server_session](../server_session/README.md): what the handler gets
- [authorized_keys](../authorized_keys/README.md): OpenSSH's file for `check_public_key`
- [authorization](../authorization/README.md): what a key's check answers
- [client](../client/README.md): the other side
- [http::server](../../http/server/README.md): the same shape
- [net::ssh](../README.md)
