[sgcl](../../README.md) › [net](../README.md) › [socks5](../socks5/README.md)

# sgcl::net::socks5::server

```cpp
#include <sgcl/net/socks5.h>   // or <sgcl/net.h>

namespace sgcl::net {
    struct socks5 {
        class server
        : public mixin::server<server> {
        public:
            using families = sgcl::families<net::family::server>;
        };
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::socks5::server` is a SOCKS5 proxy (RFC 1928): its clients' connections made from here and relayed both
ways — CONNECT to a target, BIND for a connection that comes to it, UDP ASSOCIATE for datagrams — with no
authentication or a username and password (RFC 1929) the program checks. A function of the program's may make the
connections out instead (`dial`): through an SSH connection, as `ssh -D` does
([ssh::client::serve_socks5](../ssh/client/serve_socks5.md)). Go's standard library has no SOCKS5 server.

## Rules

- A handle of one word: copies share the connections; the fields are read when `serve` is called.
- **Who is served.** `authenticate` (a client's credentials) or `clients` (its address) decides. A server with
  neither serves no one by default: every client's greeting is answered `05 FF`, no acceptable method (RFC 1928 §3),
  and its connection closed, so that nothing of a request is read and no CONNECT, BIND or UDP association starts.
  `allow_anonymous` names the server open to every client that reaches it (a program's own on the loopback); with
  either set it changes nothing. `allow` and `allow_address` decide where a client may go, never who it is: a server
  with only those set refuses every client too.
- [shutdown](shutdown.md) and [close](close.md) are final: the server stays closed, a later `serve` ends at once.
- A name in a request is resolved here (or by `dial`'s other end); an IPv4 or IPv6 address is taken as it is. A
  number the C library reads but [ip_address](../ip_address/README.md) refuses (`127.1`, `0x7f.1`, `010.0.0.1`) is
  no name: the target cannot be reached.
- Two rules. `allow` sees each request's target as the client wrote it, and each UDP datagram's: a name is not
  resolved for it. `allow_address` sees each address the proxy itself reaches: CONNECT's (a name's after its lookup,
  each address before a connection is made to it), each UDP datagram's, and the peer that comes to a BIND. A rule on
  addresses (no loopback, no private networks) belongs in `allow_address`: a name that leads to a refused address
  (DNS rebinding, `localtest.me`) passes any rule on the text. With `allow_address` set, the unspecified address
  (`0.0.0.0`, `::`), which reaches this machine, is refused before the rule is asked. `allow` is asked of the
  connections of `dial` too; `allow_address` is not.
- A target that cannot be reached is the reply's REP: refused (5), host unreachable (4), network unreachable (3),
  timed out (6); the refusal of `allow`, or of `allow_address` for every address of the target, is "not allowed by
  the ruleset" (2); a command it does not take is 7; an address type it does not know is 8; a request of another
  version, or a name that is no host, is a general failure (1). An empty username (RFC 1929: one byte at least)
  closes the connection before `authenticate` is asked.
- The password reaches `authenticate` as `string_view`, the bytes the client sent, read for the call and not kept:
  RFC 1929's PASSWD (an empty one when PLEN is 0) is held in a buffer that zeroes its bytes, its bytes in the read
  buffer zeroed before the handshake goes on, with the copy that dropping the greeting leaves in the buffer's spare
  room, and that buffer is cleared once the hook has answered, before the reply is sent. Until a request has been read
  the whole read buffer and its spare room are zeroed whenever the handshake ends, since a client may send a PASSWD
  behind its greeting whatever the server answers: a refused greeting (05 FF) or sub-negotiation, a failed
  authentication, no authentication chosen and the PASSWD then read as a request that does not read, the connection
  gone. The 512-byte block each read of the handshake fills is zeroed once its bytes are appended to the read buffer,
  and the read buffer grows into a new block with the old one's bytes zeroed, so a PASSWD that comes in pieces
  leaves no copy in a block given up; the transports' own buffers are not zeroed. A program that keeps the password
  copies it into a [crypto::secret_text](../../crypto/secret_text/README.md). A lambda written `(const string&, const string&)` does
  not compile, since a `string` is made of a view only explicitly; it would make a managed copy of the password for
  each call, which nobody zeroes: the hook is written `(const string& user, string_view password)`.
- BIND listens on the address the client reached the proxy by, its first reply the listener's address, its second
  the peer that came. Only the peer the request names is taken (RFC 1928 §4: a name looked up, the unspecified
  address any): a connection from another address, or one `allow_address` refuses, is closed and the wait goes on.
  The wait ends with the client's connection too; what the client sends with the request and during the wait (up to
  64 KB) goes to the peer first, its write limited by `idle_timeout` as a relay's is, and is given back when the BIND
  ends, however it ends, not left to the collector's sweep. UDP ASSOCIATE relays datagrams
  of RFC 1928 §7 (a fragment dropped, a datagram the rules refuse dropped) for as long as the TCP connection lasts;
  a name is sent to an address of the relay socket's family, and an association keeps the addresses of up to 16
  names for 30 s each (a lookup that failed is not kept), its lookups at most 16 a second (a datagram past them
  dropped). With `dial` set both are refused.
- A relay ends with either side's end, the other side told by a half close, awaited in the relay's task: over TLS
  its `close_notify` waits at most `idle_timeout` when one is set, else 5 s
  ([close_write](../connection/close_write.md)). It also ends, both connections closed,
  when nothing has moved either way for `idle_timeout`, or when a write of up to 32 KB to a side that does not take
  it has waited that long, so that a side reading less than 32 KB in `idle_timeout` is cut as one that does not
  read; a UDP association without a datagram for `idle_timeout` ends with its TCP connection.
- A client past `max_connections`, the clients served at once, is closed at once, before any byte of a reply and
  before anything is made for it: SOCKS5 has no message for it, so the client sees the end of the connection; `0`
  serves any number. So is a client past `max_connections_per_address`, the clients one address holds at once; `0`
  holds no address to a share. The address is the connection's remote address without its port, an IPv4-mapped IPv6
  address taken as its IPv4 address; a client of a unix socket counts in no address. Each client is checked once, as
  it is accepted: against `clients` first, then against `max_connections`, then against its address's share, so one
  the server's limit refuses takes no place of its address. The places are counted once for the server, its copies
  and every `serve` of them, as the clients of `max_connections` are, and a client's place is given back when its
  work ends, after its connection is closed, whatever ends it (a greeting or request that breaks RFC 1928 or RFC 1929,
  the `timeout`, the relay's or the association's end, the `idle_timeout`, [close](close.md), a function of the
  program's that throws).
- A function of the program's that throws ends that client alone, answered as the protocol answers a failure:
  `authenticate` with RFC 1929's failure status, `allow`, `dial` or `allow_address` on a request with REP 1, a
  general failure (REP 2 stays the refusal of a rule), each then closed; one that throws on a UDP association's
  datagram ends that association. Its places are given back as at any end, and `on_error` is told once, with the
  client's address, the function's name and the exception's `what()` (a constant text for an exception that is no
  `std::exception`); without `on_error`, a line on stderr. Nothing of the exception reaches the client, nothing
  reaches `async::on_unhandled`, and the server goes on serving, that address's next client included.
- What the share does not catch: an IPv6 client holds a /64 or more, so many addresses, each with a share of its own,
  and it is bounded per address only; clients behind one NAT or proxy share one address's places, so a server for
  many of them raises the share or sets `0`.

## How it works

An accepted client is checked against `clients`, `max_connections` and its address's `max_connections_per_address`
before anything of it is made: one past any of them is closed there, never counted. Its slot of `max_connections`
is taken before the check and given back on a refusal, so the server's listeners together never serve more than
`max_connections`. The places of each address are
counted in a table of the server's, a tree ordered by the address under the server's lock, never hashed (the
addresses come from the clients): a row per address with a client served, 64 bytes a row, dropped with the address's
last client, so the table keeps nothing of a client that left and holds at most `max_connections` rows (64 KB at the
default 1000 clients from as many addresses). With `max_connections` zero and a share set, the table has no bound but
the clients alive; with the share zero nothing is counted. A client's entry and its end each cost O(log rows)
comparisons and make or free at most one row there, and constant work in the list of the connections the server holds
open for [close](close.md): an end moves the list's last entry into its place.

## Member objects

| Member | Description |
|---|---|
| `authenticate` | a `function<bool(const string& username, string_view password)>`: set, a username and password required (RFC 1929); empty by default: no authentication, and with `clients` empty too no client served unless `allow_anonymous` |
| `allow` | a `function<bool(const endpoint& client, const string& target)>`: each request's target ("host:port") as the client wrote it, and each UDP datagram's, checked; refused: REP 2, the datagram dropped; empty by default: every one |
| `allow_address` | a `function<bool(const endpoint& target)>`: each address the proxy reaches (CONNECT's, a name's after its lookup; each UDP datagram's; the peer that comes to a BIND) checked before anything goes to it, the unspecified address refused first; every address refused: REP 2, the datagram dropped, the peer closed; empty by default: every one |
| `clients` | the clients served, by their address ([ip_set](../ip_set/README.md)); any other connection closed at once; empty by default: every one `authenticate` lets in, none without it unless `allow_anonymous` |
| `dial` | a `function<async::task<expected<net::connection, io::error>>(string target, async::stop_token stop)>`: the connections out, `stop` requested at `timeout` and by [close](close.md); empty by default: TCP from here |
| `bind` | BIND taken (without `dial`); true by default |
| `udp` | UDP ASSOCIATE taken (without `dial`); true by default |
| `timeout` | the handshake, the connection out, a BIND's wait; 30 s by default; zero: none (a BIND's wait then ends with its client) |
| `idle_timeout` | a relay silent both ways that long, or whose write (up to 32 KB) to a side that does not take it waited that long, ended (a side reading less than 32 KB in that time with it), as is a UDP association without a datagram that long; 10 minutes by default; zero: none |
| `max_connections` | the clients served at once; past it a client is closed at once; 1000 by default; zero: none |
| `on_error` | a function's exception, an accept's failure; none by default (a function's exception then a line on stderr) |
| `max_connections_per_address` | the clients one address holds at once (its remote address without the port, an IPv4-mapped address as its IPv4 address; a unix socket's client counted in none); past it a client is closed at once; 100 by default; zero: none |
| `allow_anonymous` | whether a server with neither `authenticate` nor `clients` set serves anyone: false by default, every client's greeting then answered `05 FF` and its connection closed, nothing relayed; true serves every client that reaches the server, an open proxy (a program's own on the loopback). With either set it changes nothing |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](server.md) | a server, or a copy that shares one |
| `(destructor)` | drops the handle |
| `operator=` | the handle of another server |
| [serve, async_serve](serve.md) | listens and serves |
| [shutdown, async_shutdown](shutdown.md) | the listeners closed, the relays left to end |
| [close](close.md) | everything closed at once |
| [connections](connections.md) | the clients being served |

#### From net::mixin::server

[mixin::server](../mixin/server/README.md): the forms for a thread, each the `async_` form above waited for; the pages
above say what this server does in them.

| Function | Description |
|---|---|
| [serve](../mixin/server/serve.md) | serves an address or a listener on the calling thread |
| [shutdown](../mixin/server/shutdown.md) | ends gracefully, on the calling thread |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    // a target: an echo of one line
    net::listener target = net::tcp::listen("127.0.0.1:0");
    auto echoing = async::spawn([](net::listener l) -> async::task<> {
        auto c = co_await l.async_accept();
        if (c) {
            co_await c->async_copy_to(*c);
            if (auto done = co_await c->async_close(); !done) println("{}", done.error().message());
        }
    }(target));
    net::socks5::server proxy;
    proxy.authenticate = [](const string& user, string_view password) {
        return user == "alice" && password == "secret";
    };
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(proxy.async_serve(l));
    net::socks5::options o;
    o.username = "alice";
    o.password = "secret";
    net::connection c = net::socks5::connect(l.local_endpoint().to_string(),
                                             target.local_endpoint().to_string(), o).value();
    c.write("through the proxy");
    c.close_write();
    println("{}", c.read_all_text().value());
    proxy.close();
    serving.wait();
}
```

Output:

```text
through the proxy
```

## See also

- [family::server](../family/server.md): the family it declares
- [socks5](../socks5/README.md)
- [ssh::client::serve_socks5](../ssh/client/serve_socks5.md)
