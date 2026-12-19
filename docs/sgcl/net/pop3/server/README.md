[sgcl](../../../README.md) › [net](../../README.md) › [pop3](../README.md)

# sgcl::net::pop3::server

```cpp
#include <sgcl/net/pop3/server.h>   // or <sgcl/net/pop3.h>

namespace sgcl::net::pop3 {
    class server
    : public net::mixin::server<server> {
    public:
        using families = sgcl::families<net::family::server>;
    };
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::pop3::server` is a POP3 server of the INBOX of each user of an
[imap::backend](../../imap/backend/README.md): [serve](serve.md) listens, each session runs as a task, and what a
session reads, marks and removes is the backend's mail — the mail an [imap::server](../../imap/server/README.md)
of the same backend serves too. RFC 1939's commands with TOP and UIDL, CAPA, RESP-CODES and PIPELINING (every
command of a batch answered, the replies written together), STLS with `tls` set, AUTH PLAIN, APOP with
`apop_secret` set; [serve_tls](serve_tls.md) listens with TLS from the first byte.

## Rules

- The connections are held by one word, which copies share; the fields beside it (720 bytes in all, the `backend`
  three words of them) are each copy's own, read when `serve` is called. With its fields beside the word, a server
  is no one-word handle: it takes no part in the atomics, and has no `==`.
- A session sees the INBOX as it was at its login: its messages numbered 1 to n, their sizes as the backend keeps them,
  their unique ids `<uidvalidity>.<uid>`. DELE marks; QUIT removes what was marked; with a backend whose expunge checks
  the UIDVALIDITY (memory_backend, maildir_backend), an INBOX made again since keeps its messages and QUIT answers `-ERR
  [SYS/PERM]` (a backend without the check removes those UIDs from the INBOX there); a connection that ends otherwise
  removes nothing (RFC 1939 §6).
- A user has one session at a time: a second login is `-ERR [IN-USE]`, until the first ends.
- With `tls` set, USER, PASS, APOP and AUTH are refused before STLS unless `allow_insecure_auth` says so, and
  what a client pipelined after STLS in clear text is thrown away.
- The password reaches `check_password` as `string_view`, the bytes the client sent, read for the call and not kept:
  the PASS line is zeroed once it is answered, by the check or by a refusal before it (before STLS, before USER,
  once logged in), and an AUTH PLAIN answer is decoded into a buffer that zeroes its bytes when the command ends,
  its base64 line zeroed too, refused or not. No copy of such a line is left behind: the connection's read block is
  zeroed where the line was answered and when the session ends, and the session's input grows into a new block, the
  old one zeroed, and moves what is left of it forward with the bytes behind it zeroed. A program that keeps the
  password copies it into a [crypto::secret_text](../../../crypto/secret_text/README.md). A lambda written `(const string&, const string&)`
  does not compile, since a `string` is made of a view only explicitly; it would make a managed copy of the password
  for each call, which nobody zeroes: the hook is written `(const string& user, string_view password)`. SCRAM's
  client-final message, which carries the proof, is decoded into a buffer that zeroes its bytes, read there and
  zeroed when the step returns.
- The limits end a session that abuses them: `max_auth_failures` failed logins, a wait past `idle_timeout`, a command
  line longer than 4096 bytes without its CRLF, answered `-ERR Line too long` however it arrives, whole or in pieces (a
  line of 4096 bytes is a command however it is cut).
- A connection past `max_connections` is answered `-ERR [SYS/TEMP] Too many connections` and closed, before its
  session or its read block is made; zero serves any number. So is a connection past `max_connections_per_address`,
  the connections one peer address holds at once; zero holds no address to a share. The address is the connection's
  remote address without its port, an IPv4-mapped IPv6 address taken as its IPv4 address (a client counts once whether
  it reaches a dual-stack listener or an IPv4 one); a connection without an IP address (a Unix socket's) counts in no
  address. Each connection is checked once, as it is accepted: against `max_connections` first, then against its
  address's share, so one the server's limit refuses takes no place of its address. The places are counted once for
  the server, its copies and every `serve` of them, as the connections of `max_connections` are, and a connection's
  place is given back when its session ends, after the connection is closed, whatever ends it (QUIT, an error, a
  timeout, a backend's exception, [shutdown](shutdown.md), [close](close.md)).
- What the share does not catch: an IPv6 client holds a /64 or more, so many addresses, each with a share of its own,
  and it can still take every slot (lifting that takes a share per prefix, a /64 or a /24, beside the one per
  address); clients behind one NAT or proxy share one address's places, so a server for many of them raises the share
  or sets zero. On [serve_tls](serve_tls.md) the TLS handshake comes first: a connection past either limit is refused
  after its handshake, and the handshakes in progress count in neither: the [TLS config](../../tls/config.md)'s
  `max_handshakes` and `max_handshakes_per_address` bound them ([tls::listen](../../tls/listen.md)).
- A backend that throws ends that session alone: its connection is closed without an answer, and the exception is
  reported to `on_error`; the server goes on serving the other connections. What `on_error` itself throws is
  dropped: it never ends a session or skips its end.
- [shutdown](shutdown.md) ends the sessions gracefully, [close](close.md) at once; `serve` returns
  `net::errc::server_closed` after either.

## How it works

Replies are built in a buffer of the session's and written when the commands that came together are answered. RETR
and TOP write the message as the backend gives it, in parts of 64 KiB: each part (its lines with a leading dot
doubled and CRLF line breaks) is sent before the next is made, so a session holds one part of the reply, never the
whole message besides the backend's copy, and a command that came behind it is answered after its last line. The
reply buffer's room past 64 KiB is given back after a reply: an idle session holds 64 KiB, whatever the largest
message it sent.

A session's listing of the maildrop, taken as it logs in, holds 24 bytes a message of the INBOX, in plain memory the
collector's trigger counts. The listing and the reply buffer are given back when the session ends, whatever ends it
(QUIT, the client gone, an error, a timeout, [shutdown](shutdown.md), [close](close.md)), not left to the sweep.

An accepted connection is checked against `max_connections` and its address's `max_connections_per_address` before
its session or its read block is made: one past either is answered and closed there. The places of each address are
counted in a table of the server's, a tree ordered by the address under the server's lock, never hashed (the addresses
come from the peers): a row per address with a session at work, 64 bytes a row, dropped with the address's last
session, so the table keeps nothing of a client that left and holds at most `max_connections` rows (64 KB at the
default 1000 connections from as many addresses). With `max_connections` zero and a share set, the table has no bound
but the connections alive; with the share zero nothing is counted. A connection's entry and its end each cost
O(log rows) comparisons and make or free at most one row.

## Member objects

| Member | Description |
|---|---|
| `backend` | the [imap::backend](../../imap/backend/README.md) whose users' INBOX is served: the library's store or a store of the program's, held as the value; a memory_backend of the server's own by default; an empty one (made of a null pointer) is refused by [serve](serve.md) and [serve_tls](serve_tls.md) with `std::invalid_argument` |
| `check_password` | a `function<bool(const string& user, string_view password)>`: USER/PASS and AUTH PLAIN checked by it; none by default: the backend's `authenticate` (a memory_backend's `add_user`) |
| `apop_secret` | a `function<optional<string>(const string& user)>`: the user's shared secret, APOP offered (the greeting's timestamp) while it is set; none by default |
| `scram_credentials` | a `function<optional<sasl::scram_credentials>(const string& user, sasl::scram_hash)>`: the stored keys of a user for AUTH SCRAM-SHA-256 and SCRAM-SHA-1 ([sasl](../../sasl/README.md); their -PLUS over TLS), nullopt for a user without them; SCRAM offered while it is set; none by default |
| `tls` | an `optional<tls::config>`: STLS offered with it; none by default |
| `allow_insecure_auth` | credentials before STLS all the same; `false` by default |
| `idle_timeout` | a silent connection closed, removing nothing; 10 minutes by default (RFC 1939 §3) |
| `max_connections` | the connections served at once; 1000 by default, zero no limit |
| `max_auth_failures` | failed logins before the connection is closed; 3 by default; zero: none |
| `greeting` | the greeting's text; `"POP3 server ready"` by default |
| `hostname` | the host of APOP's timestamp; empty by default: this host's name |
| `on_error` | a `function<void(const string&)>`: a backend's failure, a session ended by an exception, an accept's failure; a line on stderr by default |
| `max_connections_per_address` | the connections of one peer address at once (its remote address without the port, an IPv4-mapped address as its IPv4 address; a Unix socket's connection counted in none), past it `-ERR [SYS/TEMP]` and the end; 100 by default, zero no limit |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](server.md) | a server, or a copy that shares one |
| `(destructor)` | drops the handle |
| `operator=` | the handle of another server |
| [serve, async_serve](serve.md) | listens on an address, or serves a listener |
| [serve_tls, async_serve_tls](serve_tls.md) | listens with TLS from the first byte |
| [shutdown, async_shutdown](shutdown.md) | gracefully: the sessions end after their command |
| [close](close.md) | at once: every listener and connection closed |
| [connections](connections.md) | the connections being served |

#### From net::mixin::server

[mixin::server](../../mixin/server/README.md): the forms for a thread, each the `async_` form above waited for; the
pages above say what this server does in them.

| Function | Description |
|---|---|
| [serve](../../mixin/server/serve.md) | serves an address or a listener on the calling thread |
| [serve_tls](../../mixin/server/serve_tls.md) | serves over TLS on the calling thread |
| [shutdown](../../mixin/server/shutdown.md) | ends gracefully, on the calling thread |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/imap.h>
#include <sgcl/net/pop3.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::imap::memory_backend mail;
    mail.add_user("alice", "secret");
    mail.append("alice", "INBOX", "From: bob@example.com\r\nSubject: Lunch\r\n\r\nNoon?\r\n");
    net::pop3::server srv;
    srv.backend = mail;
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    net::pop3::client::options o;
    o.user = "alice";
    o.password = "secret";
    o.security = net::pop3::security::none;  // the loopback, no TLS
    net::pop3::client c = net::pop3::client::connect(l.local_endpoint().to_string(), o).value();
    c.remove(1);
    c.quit();
    println("{}", mail.open("alice", "INBOX")->messages.size());
    srv.close();
    serving.wait();
}
```

Output:

```text
0
```

## See also

- [family::server](../../family/server.md): the family it declares
- [client](../client/README.md)
- [imap::server](../../imap/server/README.md): the same mail over IMAP
- [pop3](../README.md)
