[sgcl](../../../README.md) › [net](../../README.md) › [ntp](../README.md)

# sgcl::net::ntp::server

```cpp
#include <sgcl/net/ntp.h>

namespace sgcl::net::ntp {
    class server
    : public net::mixin::server<server> {
    public:
        using families = sgcl::families<net::family::server>;
    };
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::ntp::server` is an SNTP server (RFC 4330 §5, the server's part of RFC 5905): each client's request
answered from this machine's clock — the version echoed, the receive and transmit timestamps of the moment, the
client's own transmit timestamp as the originate — with the stratum and reference the program says. A time server
for a network without the internet, a lab, devices, tests; it keeps no state of its clients and sets no clock.
[query](../query.md), `sntp` and `ntpdate` take its answers. It serves Network Time Security (RFC 8915) too: the key
exchange over TLS 1.3 ([serve_key_exchange](serve_key_exchange.md)) and the authenticated answers, which chrony's
NTS client and [client](../client/README.md) take.

## Rules

- Only a client's request (mode 3, version 1 to 4, 48 bytes or more) is answered; anything else is dropped.
- The stratum is clamped to 1..15; `unsynchronized` answers with leap 3 and stratum 16, which clients refuse.
- The reference time is the current second; the precision said is 2⁻²⁰ s.
- A handle of one word: copies share the sockets and the counters; the fields are read when `serve` or
  `serve_key_exchange` is called.
- A request with NTS's fields is answered authenticated when its cookie opens under `cookie_keys` and its
  authenticator under the client's key, with NTS NAK (a Kiss-o'-Death `NTSN`) when either does not, never in the
  clear; a request without them is answered in the clear unless `require_nts`.
- A `clock` of the program's that throws drops that request alone: it goes unanswered, as a lost datagram does (a key
  exchange is answered the Error record Internal Server Error and closed, [serve_key_exchange](serve_key_exchange.md)),
  `on_error` is told once, with the client's address and the exception's `what()` (a constant text for an exception
  that is no `std::exception`), and the serve goes on; nothing reaches `async::on_unhandled`.
- The key exchanges in progress at once are at most `max_connections` (1000 by default), over every
  [serve_key_exchange](serve_key_exchange.md) of the server and its copies, and one peer address's at most
  `max_connections_per_address` (100 by default); [connections](connections.md) counts them. A connection past
  either is closed at once as it is accepted, before a session is made for it: the key exchange has no record for
  it, so the client sees the end of the connection and tries again as it does for a server that is down. The TLS
  handshake comes first (a connection is accepted once its handshake is done), so a refused client has had its
  handshake, which the TLS config's own `max_handshakes` and `max_handshakes_per_address` bound. A session gives its
  places back at its end, whatever ends it: its answer written, its client gone, its 10 s passed. The address is the
  connection's remote address without its port, an IPv4-mapped IPv6 address taken as its IPv4 address; a client of a
  unix socket counts in no address; `max_connections` is checked first, so a client it refuses takes no place of its
  address; zero is none for either.
- What the share does not catch: an IPv6 client holds a /64 or more, a share an address; clients behind one NAT
  share one address's places, so a server for many of them raises the share or sets `0`.

## How it works

Each `serve` is a task that reads its socket and answers each datagram on the worker that read it, between two buffers of its own (2 KB each):
no allocation for a plain request. An NTS request costs the cookie opened (AES-SIV of 66 bytes), the request's
authenticator checked (an AEAD pass over the packet) and the answer sealed with one new cookie for the cookie used and
one for each placeholder of the cookie's length, at most eight in all and never making the answer longer than the
request (RFC 8915 §5.7); its keys are wiped when it is answered, and nothing of the client is kept. The key exchange
([serve_key_exchange](serve_key_exchange.md)) is a task per client over TLS 1.3, which lasts at most 10 s, holding
its frame, its TLS state and a read buffer of 1 to 16 KiB; the places of `max_connections_per_address` are counted
in a table of the server's, a tree ordered by the address under the server's lock (never hashed: the addresses come
from the clients), a row of 64 bytes per address holding a session, dropped with its last, so the table holds at
most `max_connections` rows and nothing of a client that left; with `max_connections` zero and a share set, the
table has no bound but the sessions alive, a row each at most. A session's start and end each cost O(log rows)
comparisons and make or free at most one row. The cookie keys change every period
([cookie_keys](../cookie_keys/README.md)); the server's own TLS config and keys cost a constant of under a megabyte,
not a cost per client.

## Member objects

| Member | Description |
|---|---|
| `stratum` | 1: a reference clock of its own; 2 to 15 that many servers away from one; 10 by default, chrony's `local` |
| `reference_id` | at stratum 1, the clock's code of up to 4 characters (`"GPS"`, `"PPS"`); above, the upstream's IPv4 address (a code when it is none); `"LOCL"` by default |
| `root_delay` | the round trip to the reference it says; zero by default |
| `root_dispersion` | the error to the reference it says; zero by default |
| `unsynchronized` | answered as a clock not set; false by default |
| `clock` | a `function<int64_t()>` of nanoseconds since 1970 UTC the answers are of; empty by default: the system's clock |
| `nts_tls` | the key exchange's identities ([tls::config](../../tls/config.md)); TLS 1.3 alone and ALPN `ntske/1` are set by NTS whatever it says; empty by default: no key exchange |
| `cookie_keys` | the keys the cookies are sealed under ([cookie_keys](../cookie_keys/README.md)), random ones of an hour's period made with the server; shared by servers that take each other's cookies |
| `nts_server` | the NTPv4 server the key exchange names to its clients (record 6); empty by default: none, the clients ask the exchange's host |
| `nts_port` | the NTPv4 port it names (record 7); 0 by default: none, the clients ask 123 |
| `require_nts` | a request without NTS goes unanswered; false by default |
| `on_error` | a `function<void(const string&)>`: the clock's exception, its request then unanswered (a key exchange answered Internal Server Error); empty by default: a line on stderr |
| `max_connections` | the key exchanges in progress at once, over every `serve_key_exchange` of the server and its copies; past it a connection is closed at once as it is accepted, its handshake done; 1000 by default; zero: none |
| `max_connections_per_address` | the key exchanges one peer address holds at once (its remote address without the port, an IPv4-mapped address as its IPv4 address; a unix socket's client counted in none); past it closed at once, after `max_connections`; 100 by default; zero: none |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](server.md) | a server, or a copy that shares one |
| `operator=` | the handle of another server |
| [serve, async_serve](serve.md) | binds an address and answers |
| [serve_key_exchange, async_serve_key_exchange](serve_key_exchange.md) | NTS's key exchange over TLS 1.3 |
| [close](close.md) | every socket closed |
| [answered](answered.md) | the requests answered |
| [key_exchanges](key_exchanges.md) | the NTS key exchanges completed |
| [connections](connections.md) | the NTS key exchanges in progress |

#### From net::mixin::server

[mixin::server](../../mixin/server/README.md) gives this server no member: its own [serve](serve.md), `":123"` by
default, hides the provider's forms, and a server of datagrams has no `shutdown`: [close](close.md) ends it. The
server declares [family::server](../../family/server.md) in its own line.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net.h>
#include <sgcl/net/ntp.h>

using namespace sgcl;

int main() {
    net::ntp::server srv;
    srv.stratum = 1;
    srv.reference_id = "GPS";
    net::udp::socket u = net::udp::bind("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(u));
    auto r = net::ntp::query(u.local_endpoint().to_string());
    println("stratum {} {}, off by under a second: {}", r->stratum, r->reference_id,
            r->offset.milliseconds() > -1000 && r->offset.milliseconds() < 1000);
    srv.close();
    serving.wait();
}
```

Output:

```text
stratum 1 GPS, off by under a second: true
```

## See also

- [query, async_query](../query.md)
- [response](../response.md)
- [client](../client/README.md), [cookie_keys](../cookie_keys/README.md): NTS
- [ntp](../README.md)
