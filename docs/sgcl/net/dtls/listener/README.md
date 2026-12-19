[sgcl](../../../README.md) › [net](../../README.md) › [dtls](../README.md)

# sgcl::net::dtls::listener

```cpp
#include <sgcl/net/dtls.h>

namespace sgcl::net::dtls {
    class listener {
    public:
        using families = sgcl::families<net::family::listener>;
    };
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::dtls::listener` is the server's side of DTLS, made by [listen](../listen.md): one UDP socket, each peer's
datagrams going to an association of its own, and [accept](accept.md) giving the associations whose handshake is
done, as a [net::listener](../../listener/README.md) gives connections. A peer is an address and a port: that is all a
datagram says of it.

## Rules

- A handle of one word: copies are the same listener. A listener made by the default constructor holds none (`!l`),
  nor does a copy of one: `operator bool` and `==` work on it, the assignment gives it a listener, and every other
  operation throws `std::logic_error` at the call, an async form before its task is made.
- A ClientHello is first answered with a cookie, and nothing is kept for a peer until its second hello returns that
  cookie from the same address: a flood of hellos from forged addresses costs the server an answer each, no state.
- A peer that sends a hello with a valid cookie while its association lives gets a new handshake beside it; the old
  association ends only when the new one is established (RFC 6347 §4.2.8), so a replayed hello cannot end it.
- A client that starts again at an address whose handshake is not done (from the same port, or behind the same NAT
  mapping) is told from that handshake's client by its hello's random, and its hello with a valid cookie replaces the
  unfinished handshake at once: nothing more of the old one is sent, and it is never accepted.
- [close](close.md) closes the socket and with it every association of the listener.
- An association the program accepts and drops without [close](../connection/close.md) stays with its listener: its
  task and its entry in the listener's table run on until the peer ends it (`close_notify`), a new handshake from
  its address replaces it or the listener closes. The listener keeps no cap on established associations, which only a
  peer that answered a cookie from its address reaches, and only through `accept`: the program holds as many as it
  accepts and does not close, so a server closes each when its work ends.
- A listener takes part in the atomics by its word ([atomic](../../../core/atomic-handle/README.md)),
  `atomic<net::dtls::listener>`, compared by identity.

## How it works

Every operation reaches the listener through the handle's one word, and its test for an empty handle is one comparison
of that word with null, on the word the call loads anyway. The throw is a call out of line, which an operation on a
handle that holds one never makes.

One task reads the socket and hands each datagram to the association of its address (a table of addresses under a keyed
hash), or, for an address without one, to the hello's check. A hello without a cookie is answered with one — a
HelloVerifyRequest in DTLS 1.2, a HelloRetryRequest carrying it in DTLS 1.3 — and forgotten: the cookie is the key's id,
the time and what the second hello needs, under an HMAC-SHA-256 of the peer's address and the rest, cut to 16 bytes,
with a key that changes every hour; a cookie is taken for 60 s, and in DTLS 1.3 the second hello's transcript is rebuilt
from it. A hello whose cookie does not check is answered statelessly too and forgotten: in DTLS 1.2 with a fresh cookie,
in DTLS 1.3 with a fatal `illegal_parameter` alert in the clear ([listen](../listen.md#how-it-works)). Either answer
costs an engine alone, let go at once, and no association. A first hello that comes in fragments (OpenSSL cuts its
second hello to a guess of the MTU) is gathered: at most 128 such hellos of at most 8 KB each, for 10 s, the oldest
dropped for a new one.

A hello with a valid cookie starts an association: an engine and its task, within `options::handshake_timeout`, at most
the config's `max_handshakes` handshakes in progress and `max_handshakes_per_address` of one address
([listen](../listen.md#how-it-works)). The caps are tested when the cookie checks, under the listener's lock and before
the server's flight is made, and again where the handshake is kept and its place taken, under the same lock: past
either, or when the address changed meanwhile, the hello is dropped unanswered and the client sends it again. From the
address of a live association, the new handshake runs beside it — the address's datagrams go to both, each engine taking
only the records it can open or expects — and the old one ends when the new one is established; a hello whose cookie is
older than the live association's or than its unfinished handshake's, or is the very cookie of either, is dropped
unanswered when its cookie is checked, before the server's flight is made: a copy replayed proves nothing of the client.
Up to 64 associations wait for [accept](accept.md); one finished while 64 wait is dropped. Each association then costs
its engine, an inbox of 64 datagrams and a queue of 256 messages ([connection](../connection/README.md#how-it-works)).

The places of each address are counted in a table of the listener, a tree in plain memory ordered by the address, never
hashed (the addresses come from the peers): a row per address holding places, dropped with its last, at most
`max_handshakes` rows (with it zero, as many as the handshakes alive), none with the share zero; an entry and a leave
cost O(log rows) comparisons under the listener's lock. A place goes back once, on every end of its handshake, before an
established association is offered to `accept`'s queue. [close](close.md) ends every association's task, and each gives
its place back as its task ends, so the counts are empty once those tasks have ended, not as `close` returns. A held
handshake costs about 60 to 68 KB of the process, about 36 KB of it managed memory: the default 1000 places hold about
60 to 70 MB.

At an address whose handshake is not done — the live association's new one, or the association itself still in its
handshake — a hello is told apart by its random (DTLS gives nothing else that binds a server's answer to a hello).
The random of the hello that started the handshake is its client's copy and goes to that handshake, which answers it
with its flight again, in both versions (RFC 9147 §5.8.1), at most once per quarter of `options::retransmit`. Another
random is a client that started again there: it is answered statelessly, as a first hello is, and the unfinished
handshake's flight is no longer sent again on its timer, so nothing of the old handshake reaches the new client after
the new client's first answer; copies that left before it come ahead of that answer, and the client's second hello
drops them. The new client's hello with a valid cookie then replaces the unfinished handshake at once (RFC 6347
§4.2.8, RFC 9147 §5): its place passed to the new one, its task ended, nothing more of it sent. A forged hello at the
address costs the real client nothing: its copies of its hello are still answered with the flight, its handshake
still ends at `handshake_timeout`, and the stateless answer the forged hello draws reaches it as an old message, at
most a flight sent again. A server handshake that times out sends `close_notify` only under its keys, never in the
clear, where it would reach whoever holds the address now. Routing a datagram takes one look-up under the listener's
lock and no lock of the association.

The listener takes the config's identities: `identity_for` is refused ([listen](../listen.md)).

## Member functions

| Function | Description |
|---|---|
| [(constructor)](listener.md) | none, or a copy that is the same listener |
| `operator=` | the handle of another listener |
| [accept, async_accept](accept.md) | the next association whose handshake is done |
| [close](close.md) | the socket closed, the associations with it |
| [is_closed](is_closed.md) | whether it was closed |
| [local_endpoint](local_endpoint.md) | the address and port it listens on |
| [operator bool](operator_bool.md) | whether it is a listener |
| [operator==](operator_cmp.md) | whether two handles are the same listener |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/net/dtls.h>
#include <sgcl/net/tls.h>
#include <sgcl/net.h>

using namespace sgcl;

async::task<> echo(net::dtls::listener l) {
    for (;;) {
        auto c = co_await l.async_accept();
        if (!c) {
            co_return;
        }
        vector<byte> room(2048);
        while (auto n = co_await c->async_receive(room)) {
            co_await c->async_send(room.as_slice(0, *n));
        }
    }
}

int main() {
    net::tls::config server_cfg;
    server_cfg.identities = {
        net::tls::identity(io::read_text("tests/net/tls_testdata/ecdsa.pem"),
                           crypto::read_secret("tests/net/tls_testdata/ecdsa.key"))};
    net::dtls::listener l = net::dtls::listen("127.0.0.1:0", server_cfg).value();
    async::go(echo(l));

    net::tls::config cfg;
    cfg.roots = crypto::x509::certificate_pool::from_pem(
        io::read_text("tests/net/tls_testdata/ca.pem"));
    cfg.server_name = "localhost";
    string at = l.local_endpoint().to_string();
    for (int i : range(2)) {
        net::dtls::connection c = net::dtls::connect(at, cfg).value();
        c.send(to_string(i).as_span());
        vector<byte> room(64);
        size_t n = c.receive(room).value();
        println("{}", string(room.as_slice(0, n)));
        if (auto done = c.close(); !done) println("{}", done.error().message());
    }
    if (auto done = l.close(); !done) println("{}", done.error().message());
}
```

Output:

```text
0
1
```

## See also

- [family::listener](../../family/listener.md): the family it declares
- [listen, async_listen](../listen.md): what makes it
- [connection](../connection/README.md): what it gives
- [net::listener](../../listener/README.md): the same for streams
- [sgcl::net::dtls](../README.md)
