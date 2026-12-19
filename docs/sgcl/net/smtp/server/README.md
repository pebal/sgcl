[sgcl](../../../README.md) › [net](../../README.md) › [smtp](../README.md)

# sgcl::net::smtp::server

```cpp
#include <sgcl/net/smtp/server.h>   // or <sgcl/net/smtp.h>

namespace sgcl::net::smtp {
    class server
    : public net::mixin::server<server> {
    public:
        using families = sgcl::families<net::family::server>;
    };
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::smtp::server` is an SMTP server with a handler per message, in the manner of
[http::server](../../http/server/README.md): [serve](serve.md) listens, each session runs as a task, and the
[handler](handle.md) is called with each [message](../message/README.md) — its envelope and its bytes — once the
message is whole; what it answers is the reply to the message's end. What is done with a message is the
handler's: there is no relaying and no queue. `on_sender` and `on_recipient` decide MAIL and RCPT as they come;
`auth` checks AUTH PLAIN and LOGIN; `starttls` offers STARTTLS, [serve_tls](serve_tls.md) listens with TLS from the
first byte. With `sender_checks` set, the checks of the message's origin — [SPF](../../spf/README.md),
[DKIM](../../dkim/README.md), [DMARC](../../dmarc/README.md) — are made before the handler runs, and their results
are the message's.

A session offers PIPELINING (every command of a batch answered in its turn, the replies written together), SIZE,
8BITMIME, SMTPUTF8, CHUNKING with BINARYMIME, DSN (RET, ENVID, NOTIFY, ORCPT given to the handler in the envelope)
and ENHANCEDSTATUSCODES; every command of RFC 5321 with its error replies, VRFY answered 252 and EXPN refused.

## Rules

- Copies share the handler and the connections, held by one word of state; the fields beside it are each copy's
  own (856 bytes in all), read when `serve` is called, so a copy whose fields are changed afterwards serves with its
  own. With its fields beside the word, a server is no one-word handle: it takes no part in the atomics, and has no
  `==`.
- A message is read whole before the handler runs, at most `max_message_bytes` (announced in SIZE); one past it is
  read to its end and refused with 552. The handler runs in the session's task: a handler that waits is a task.
- DATA ends at CRLF "." CRLF only (RFC 5321 §4.1.1.4): a line that ends in a bare LF, and the line after it, are
  data, so a relay that passes bare LFs on cannot make one message two (SMTP smuggling). A message holding a bare LF
  is read to its end and refused with 550 5.6.11, and the session goes on; a bare CR stays in the data as it came.
- What a client pipelined after STARTTLS in clear text is thrown away, and the session starts again over TLS:
  EHLO first, nothing of before kept (CVE-2011-0411).
- **Who is served.** With `on_sender` and `on_recipient` empty the server takes mail from every client for every
  recipient, as a mail exchanger takes it from every sender; one of them set refuses a MAIL or a RCPT by a reply of
  400 or more, sent to the client as it is, the session going on. `auth` offers AUTH and checks it, and requires it of
  no one: a server for its own users alone refuses in `on_sender` a MAIL whose [envelope](../envelope.md) has no
  `user` (`530 5.7.0 Authentication required`, RFC 4954 §6). The server relays nothing itself; a handler that sends
  on, behind empty hooks, the mail of every client for any domain makes an open relay.
- AUTH is offered over TLS only unless `allow_insecure_auth` says so; asked for without it, 538.
- The password reaches `auth` as `string_view`, the bytes the client sent, read for the call and not kept: an AUTH
  answer sent on a line of its own, and an AUTH line that carries an initial response (`AUTH PLAIN <base64>`), are
  taken out of the input into a buffer that zeroes its bytes, their bytes in the input zeroed (and zeroed there
  when such a line is refused as too long), and a PLAIN or LOGIN answer is decoded into another such buffer, gone
  when the step ends. No copy of such a line is left behind: the connection's read block is zeroed where the line
  was taken and when the session ends, and the session's input grows into a new block, the old one zeroed, and moves
  what is left of it forward with the bytes behind it zeroed. A program that keeps the password copies it into a
  [crypto::secret_text](../../../crypto/secret_text/README.md). A lambda written
  `(const string&, const string&)` does not compile, since a `string` is made of a view only explicitly; it would
  make a managed copy of the password for each call, which nobody zeroes: the hook is written
  `(const string& user, string_view password)`. SCRAM's client-final message, which carries the proof, is decoded
  into a buffer that zeroes its bytes, read there and zeroed when the step returns.
- The limits end a session that abuses them: `max_errors` refused commands, `max_junk_commands` commands that
  carry no message (NOOP, RSET, VRFY, HELP, EHLO), a wait past `timeout` — each with a 421 and the end.
- A connection past `max_connections` is answered `421 4.3.2 Too many connections` (RFC 5321 §3.8) and closed, before
  anything else is made for it; `0` serves any number. So is a connection past `max_connections_per_address`, the
  connections one peer address holds at once; `0` holds no address to a share. The address is the connection's remote
  address without its port, an IPv4-mapped IPv6 address taken as its IPv4 address (a client counts once whether it
  reaches a dual-stack listener or an IPv4 one); a connection without an IP address (a Unix socket's) counts in no
  address. Each connection is checked once, as it is accepted: against `max_connections` first, then against its
  address's share, so one the server's limit refuses takes no place of its address. The places are counted once for
  the server, its copies and every `serve` of them, as the connections of `max_connections` are, and a connection's
  place is given back when its session ends, after the connection is closed, whatever ends it (QUIT, an error, a
  timeout, a hook's exception, [shutdown](shutdown.md), [close](close.md)).
- What the share does not catch: an IPv6 client holds a /64 or more, so many addresses, each with a share of its own,
  and it can still take every slot (lifting that takes a share per prefix, a /64 or a /24, beside the one per
  address); clients behind one NAT or proxy share one address's places, so a server for many of them raises the share
  or sets `0`. On [serve_tls](serve_tls.md) the TLS handshake comes first: a connection past either limit is refused
  after its handshake, and the handshakes in progress count in neither: the [TLS config](../../tls/config.md)'s
  `max_handshakes` and `max_handshakes_per_address` bound them ([tls::listen](../../tls/listen.md)).
- A handler that throws answers 451 for its message, `on_error` hears of it, and the session goes on.
- A hook of the program's that throws in a session (`auth`, `scram_credentials`, `on_sender`, `on_recipient`) ends
  that session alone: the replies made before it are sent, then `421 4.3.0 Internal error, closing the connection`,
  the connection is closed and its places given back as at any end; `on_error` is told once, with the client's
  address and the exception's `what()` (a constant text for an exception that is no `std::exception`), and nothing of
  the exception reaches the client; the server goes on serving, the next connection of that address included.
  Nothing reaches [on_unhandled](../../../async/on_unhandled.md). What `on_error` itself throws is dropped: it never
  ends a session or skips its end.
- [shutdown](shutdown.md) ends the sessions gracefully, [close](close.md) at once; `serve` returns
  `net::errc::server_closed` after either.

## How it works

A session reads the client's bytes in blocks of 8 KiB and writes a message's data (DATA's lines without their
leading dots, BDAT's chunks) straight into the message's own string as it comes: its room at most 64 KiB past what has
come, doubling, never past `max_message_bytes`. The message the handler gets is that string, handed over without a
copy, and nothing of it stays with the session: a connection that sent one large message and stays (NOOP, RSET, small
messages) holds none of its room. With the sender checks, the checks read the same string, and the
`Authentication-Results` field is put first in one new string of the field and the message, the one copy of the path.
Past `max_message_bytes`, the data is no longer kept (its room given back at that byte), the rest is read and dropped,
and the message is refused with 552.

The replies to the commands that came in one read are gathered in a buffer of the session's and written together;
the buffer keeps its room across the next read, so a session holds the room of the largest burst of replies it wrote
(about 210 KB after a thousand pipelined EHLOs). That buffer and AUTH LOGIN's user name, kept while the password comes (within
`max_line_bytes`), are unmanaged memory the collector counts
([collector::statistics](../../../core/collector-statistics.md)' `plain_bytes`): many sessions holding them start its
cycles as managed memory would, and a session's end gives them back.

An accepted connection is checked against `max_connections` and its address's `max_connections_per_address` before
its read block or anything else of its session is made: one past either is answered and closed there. The places of
each address are counted in a table of the server's, a tree ordered by the address under the server's lock, never
hashed (the addresses come from the peers): a row per address with a session at work, 64 bytes a row, dropped with the
address's last session, so the table keeps nothing of a client that left and holds at most `max_connections` rows
(64 KB at the default 1000 connections from as many addresses). With `max_connections` zero and a share set, the table
has no bound but the connections alive; with the share zero nothing is counted. A connection's entry and its end each
cost O(log rows) comparisons and make or free at most one row.

## Member objects

| Member | Description |
|---|---|
| `hostname` | the name of the greeting and of EHLO; empty by default: this host's name |
| `starttls` | an `optional<tls::config>`: STARTTLS offered with it; none by default |
| `auth` | a `function<bool(const string& user, string_view password)>`: AUTH PLAIN and LOGIN offered and checked by it, required of no one (`on_sender` refuses a MAIL without a user); none by default |
| `scram_credentials` | a `function<optional<sasl::scram_credentials>(const string& user, sasl::scram_hash)>`: the stored keys of a user for AUTH SCRAM-SHA-256 and SCRAM-SHA-1 ([sasl](../../sasl/README.md); their -PLUS over TLS, bound to the channel), nullopt for a user without them; SCRAM offered while it is set; none by default |
| `allow_insecure_auth` | AUTH offered without TLS too; `false` by default |
| `on_sender` | a `function<reply(const envelope&)>`: MAIL decided, the envelope holding its address and parameters; a reply of 0 takes it, one of 400 or more refuses it; none by default: every sender taken |
| `on_recipient` | a `function<reply(const envelope&, const string&)>`: RCPT decided the same way; none by default: every recipient taken |
| `sender_checks` | an `optional<`[sender_checks](../sender_checks.md)`>`: SPF, DKIM and DMARC checked for every message after DATA ([check_sender](../check_sender.md)), the results the handler's ([message::authentication](../message/sender_verdict.md)), an Authentication-Results field put first in the message, a DMARC reject refused when the options say so; none by default |
| `max_message_bytes` | the most bytes of a message, announced in SIZE; 32 MB by default |
| `max_recipients` | the most recipients of a message, RCPT past it 452; 100 by default (RFC 5321 §4.5.3.1.8) |
| `max_line_bytes` | the longest command, past it 500; 2048 by default |
| `max_errors` | refused commands before 421 and the end; 10 by default |
| `max_junk_commands` | commands without a message between two messages before 421; 100 by default |
| `timeout` | the wait for each command and each piece of data; 5 minutes by default (RFC 5321 §4.5.3.2.7) |
| `on_error` | a `function<void(const string&)>`: a handler's or a hook's exception, an accept's failure; a line on stderr by default |
| `max_connections` | the connections served at once, past it 421 and the end; 1000 by default, zero no limit |
| `max_connections_per_address` | the connections of one peer address at once (its remote address without the port, an IPv4-mapped address as its IPv4 address; a Unix socket's connection counted in none), past it 421 and the end; 100 by default, zero no limit |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](server.md) | a server with no handler, or a copy that shares one |
| `(destructor)` | drops the handle |
| `operator=` | the handle of another server, the fields copied |
| [handle](handle.md) | the handler of each message |
| [serve, async_serve](serve.md) | listens on an address, or serves a listener |
| [serve_tls, async_serve_tls](serve_tls.md) | listens with TLS from the first byte |
| [shutdown, async_shutdown](shutdown.md) | gracefully: the sessions end after their command |
| [close](close.md) | at once: every listener and connection closed |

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
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <sgcl/net/smtp.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::smtp::server srv;
    srv.hostname = "mx.example";
    srv.on_recipient = [](const net::smtp::envelope&, const string& to) {
        if (to.as_string_view().ends_with("@example.org")) {
            return net::smtp::reply();
        }
        return net::smtp::reply{550, "5.7.1", "Relaying denied"};
    };
    srv.handle([](net::smtp::message m) {
        auto mail = m.email();
        println("{} for {}: {}", m.envelope().from, m.envelope().to[0], mail->text().trim());
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    string url = string::concat("smtp://", l.local_endpoint().to_string());

    net::smtp::send(url, encoding::email("a@example.com", {"bob@example.org"}, "Hi",
                                         "Hello, Bob."));
    encoding::email elsewhere("a@example.com", {"x@elsewhere.example"}, "Hi", "x");
    auto refused = net::smtp::send(url, elsewhere);
    println("{}", net::smtp::reply_of(refused.error())->to_string());
    srv.close();
    serving.wait();
}
```

Output:

```text
a@example.com for bob@example.org: Hello, Bob.
550 5.7.1 Relaying denied
```

## See also

- [family::server](../../family/server.md): the family it declares
- [message](../message/README.md): what a handler gets
- [http::server](../../http/server/README.md): the same shape for HTTP
- [smtp](../README.md)
