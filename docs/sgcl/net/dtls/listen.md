[sgcl](../../README.md) › [net](../README.md) › [dtls](README.md)

# sgcl::net::dtls::listen, async_listen

```cpp
expected<listener, io::error> listen(const string& address, const tls::config& c,         // (1)
                                     const options& o = {});
async::task<expected<listener, io::error>> async_listen(string address, tls::config c,    // (2)
                                                        options o = {}) noexcept;
expected<listener, io::error> listen(const udp::socket& s, const tls::config& c,          // (3)
                                     const options& o = {});
```

The server's side: one UDP socket whose peers each get an association of their own, handed out by
[accept](listener/accept.md) once the handshake is done. The config's identities are the server's (the first whose
leaf is for the name the client sent, else the first); its versions say whether DTLS 1.3, DTLS 1.2 or both are
taken; `client_auth`, `client_roots`, ALPN, the tickets and the key log apply as in [tls::listen](../tls/listen.md).
The task that reads the socket starts here ([listener](listener/README.md#how-it-works)). The config's
`max_handshakes` and `max_handshakes_per_address` bound the handshakes in progress, in all and from one address, as
they bound tls::listen's.

1. Binds `address` ([udp::bind](../udp/bind.md)), on the calling thread.
2. The same for a task.
3. Over a UDP socket the program bound; it is the listener's from then on.

## How it works

The config's `max_handshakes` (1000 by default) bounds the listener's handshakes in progress in all, and
`max_handshakes_per_address` (100) those of one address: the peer's address without its port, an IPv4-mapped one
counted as its IPv4 one. Zero is no limit. They are [tls::listen](../tls/listen.md)'s fields and defaults
([tls::config](../tls/config.md)).

A peer takes a place only once its cookie has proved its address. A hello without a cookie is answered statelessly
whatever the caps, and nothing of it is kept, so a forged source takes no place. A hello whose cookie does not check
(not made by this listener for that peer, in DTLS 1.2 for that hello, or older than 60 s) is answered statelessly too, nothing
kept: in DTLS 1.2 with a fresh HelloVerifyRequest, as a hello without a cookie is (RFC 6347 §4.2.1), so that its
client goes on with the new cookie; in DTLS 1.3 with a fatal `illegal_parameter` alert in the clear (RFC 9147 §5.1),
15 bytes, fewer than the hello it answers, so nothing is amplified, and its client's call fails at once with that
alert. A hello whose cookie checks past either cap (the total first, then the address's share) is dropped unanswered
before the server's flight is made: no key share computed, nothing signed, nothing of the peer kept. Its client sends
the hello again on its retransmission timer and is let in once a place is free within its cookie's 60 s, as a TCP
client waits on a full listen backlog; past them the cookie no longer checks, so a DTLS 1.2 client gets a fresh one and
waits on, and a DTLS 1.3 client's call fails with `illegal_parameter`. A replayed hello is refused in the same place,
before the server's flight: a copy of the hello whose cookie made the address's association, or a hello with an older
cookie of that address, sent once that handshake has ended, is dropped unanswered and leaves the association untouched
(RFC 6347 §4.2.8); a copy sent while its handshake still runs goes to that handshake, which answers it with its flight
again. Those are drops, not alerts: RFC 6347 §4.1.2.7 and RFC 9147 §4.5.2 recommend dropping over alerting on UDP,
where any source can be forged, and neither has an alert for a server that will not serve.

A hello answered statelessly or dropped costs the listener an engine alone, let go at once: no association is made
and nothing of the peer is kept. Such a hello takes about 28 allocations on the listener's path in DTLS 1.2 and 30 in
DTLS 1.3 (counted over hellos without a cookie after a warm-up), and a flood of hellos without a cookie, each answer
read before the next hello, costs about 29 µs a hello over the loopback.

A place is held from the hello whose cookie checked to the end of its handshake: established (the association then
goes to [accept](listener/accept.md)'s queue, or is dropped when that queue is full), failed, timed out
(`options::handshake_timeout`), replaced by its client starting again at the same address and port (the place passes
to the new handshake), or ended by [close](listener/close.md). Unlike tls::listen's, a place is not held while the
association waits for `accept`. A held handshake costs about 60 to 68 KB of the process, measured by holding 300
peers stalled after the server's flight against refusing all but one of them (DTLS 1.2 at the lower end, 1.3 at the
upper), so the default 1000 places hold about 60 to 70 MB. About 36 KB of it is managed memory (35.8 to 35.9 KB in
DTLS 1.2, 36.3 to 36.4 KB in 1.3, counted by the collector against the same peers refused before the server's
flight); the rest is the engine's plain memory.

What the caps do not catch: they bound an address, not a client. An IPv6 client holds a /64, so many addresses, each
with a share of its own (lifting that takes a share per prefix beside the one per address); clients behind one NAT
share one address's places, so such a server raises `max_handshakes_per_address` or sets it to zero; and a peer of
many real addresses can still take every place of the total for `handshake_timeout` each, which only a shorter
timeout narrows. With `max_handshakes` zero and a share set, the listener's table of addresses has no bound but the
handshakes alive; with both zero, nothing but the peers that complete a cookie exchange, each from a real address
and port, bounds the handshakes in progress.

## Parameters

| Parameter | Description |
|---|---|
| `address` | `"host:port"` or `":port"` to bind |
| `s` | a bound UDP socket |
| `c` | the identities, the versions, the suites, the client certificates, ALPN, the tickets, the bounds of the handshakes in progress ([tls::config](../tls/config.md)) |
| `o` | the MTU, the retransmission's wait, each handshake's time, SRTP ([options](options.md)) |

## Return value

The [listener](listener/README.md), or the [io::error](../../io/error/README.md): the bind's error; `EINVAL` of a
config without an identity, of one with `identity_for` (a DTLS listener's identities are the config's), and of one
with no version it can take (DTLS 1.3 alone without a 1.3 suite).

## Complexity

Constant: the socket bound, the task started. Each handshake then costs, with `c.max_handshakes_per_address` set, an
entry and a leave of the listener's table of addresses, O(log addresses) each under the listener's lock.

## Exceptions

- (1) `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.
- (2) None.
- (3) `std::logic_error` when `s` is empty (default-constructed), before the configuration's checks.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/net/dtls.h>
#include <sgcl/net/tls.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::tls::config cfg;
    println("{}", net::dtls::listen("127.0.0.1:0", cfg).error().message());
    cfg.identities = {
        net::tls::identity(io::read_text("tests/net/tls_testdata/ed25519.pem"),
                           crypto::read_secret("tests/net/tls_testdata/ed25519.key"))};
    net::dtls::listener l = net::dtls::listen("127.0.0.1:0", cfg).value();
    println("{}", l.local_endpoint().address());
    if (auto done = l.close(); !done) println("{}", done.error().message());
}
```

Output:

```text
tls a DTLS server without an identity: Invalid argument
127.0.0.1
```

With one place an address, a client's second handshake is let in once the first has ended: `accept` gives an
association whose handshake is done, its place already given back.

```cpp
#include <sgcl/core.h>
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/net/dtls.h>
#include <sgcl/net/tls.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::tls::config server_cfg{
        .identities = {net::tls::identity(io::read_text("tests/net/tls_testdata/ecdsa.pem"),
                                          crypto::read_secret("tests/net/tls_testdata/ecdsa.key"))},
        .max_handshakes = 200,
        .max_handshakes_per_address = 1};
    net::dtls::listener l = net::dtls::listen("127.0.0.1:0", server_cfg).value();

    net::tls::config cfg;
    cfg.roots = crypto::x509::certificate_pool::from_pem(
        io::read_text("tests/net/tls_testdata/ca.pem"));
    cfg.server_name = "localhost";
    string at = l.local_endpoint().to_string();
    for (int i : range(2)) {
        net::dtls::connection c = net::dtls::connect(at, cfg).value();
        net::dtls::connection peer = l.accept().value();
        println("{} {}", i, peer.remote_endpoint().address());
        if (auto done = c.close(); !done) println("{}", done.error().message());
        if (auto done = peer.close(); !done) println("{}", done.error().message());
    }
    if (auto done = l.close(); !done) println("{}", done.error().message());
}
```

Output:

```text
0 127.0.0.1
1 127.0.0.1
```

## See also

- [listener](listener/README.md): what it returns
- [connect, async_connect](connect.md): the other side
- [tls::listen](../tls/listen.md): the same over streams
- [sgcl::net::dtls](README.md)
