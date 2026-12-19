[sgcl](../../README.md) › [net](../README.md) › [tls](README.md)

# sgcl::net::tls::listen, async_listen

```cpp
#include <sgcl/net/tls.h>

namespace sgcl::net::tls {
    expected<net::listener, io::error> listen(string_view address, const config& c);           // (1)
    async::task<expected<net::listener, io::error>> async_listen(string address,               // (2)
                                                                 config c) noexcept;
    expected<net::listener, io::error> listen(const net::listener& inner, const config& c);    // (3)
}
```

Binds `address` as [tcp::listen](../tcp/listen.md) does (`":8443"`, `"127.0.0.1:0"`) and gives a TCP listener whose
`accept` gives connections whose handshake is done: a plain [net::listener](../listener/README.md), with `accept`,
`async_accept`, `close` and `local_endpoint`, so that [net::http::server](../http/server/README.md) serves it unchanged
(https). Go's `tls.Listen` and `tls.NewListener`, but Go's `Accept` gives a connection before its handshake, which
runs at the first read; here `accept` gives it after.

1. On the calling thread.
2. The same for a task.
3. Over a listener the program made instead of an address: a unix one, or one that reads the PROXY protocol's
   header first ([proxy_protocol::listen](../proxy_protocol/listen.md)), the handshakes run over its connections.
   Nothing waits; closing the listener returned closes `inner`.

`c` needs at least one identity; its `groups`, `ciphers` and `alpn` are the server's preferences, in order, and
`roots`, `server_name` and `insecure_skip_verify` are the client's and are not read ([config](config.md)). The
handshakes are TLS 1.3, and 1.2 from a client without 1.3 unless the config's `min_version` is `tls13`
([version](version.md)). The listener lives until it is closed.

## How it works

The listener runs an accept loop of its own: each connection's handshake ([server](server.md)) runs in a task of its
own, bounded by `c.handshake_timeout` (the wait for `c.identity_for`'s answer apart, bounded by
`c.identity_for_timeout`), so that a client that is slow, or never speaks, holds no other up. Before that
task is made, the loop takes the connection's places under the listener's lock: one of `c.max_handshakes` first, then,
with `c.max_handshakes_per_address` set and a peer with an IP address, one of its address's share (a connection the
total refuses takes no place of its address). With the share zero, or a peer without an IP address (a unix socket's), a
connection takes one place, the total's. A connection past either is closed at once, nothing read from it or sent to it
(there is nothing to answer yet), and the loop takes the next. A handshake that fails or times out is dropped: its
connection is closed, the alert sent, and nothing reaches `accept` (no log in v1). The connections whose handshake is
done wait for `accept` in a queue of 16.

A connection holds its places until it is in that queue or is dropped; a handshake dropped because its
`identity_for` passed `c.identity_for_timeout` leaves them to the function's task, which holds them until it ends, so
that the choices running at once stay within `max_handshakes` and the shares. So, with `max_handshakes` set, the listener holds
at most `max_handshakes` + 16 connections it has not handed out, and a listener whose program does not accept fills its
places and refuses new connections until the program accepts again, as a full listen backlog does. The share of an
address counts its handshakes in progress, not its open connections: a client whose handshakes end quickly rarely meets
it, but one that opens more than `max_handshakes_per_address` connections to the listener at once (100 by default; an
http client's pool among them, whose burst of requests opens a connection each) has every connection past the share
closed before its handshake while that many of its own are in progress. Such a client (a load generator, a proxy, a test
on one address) needs the share raised, or zero. `close()` stops the accept loop, ends the accepts in progress with
`io::errc::closed`, closes the connections that were ready and not taken, ends the handshakes in progress by closing
their connections, so that none of them waits on its client after the close, and gives every place back.

The address a place is counted under is the remote address of the connection the listener inside gives, without its
port, an IPv4-mapped IPv6 address taken as its IPv4 one: for (3) over
[proxy_protocol::listen](../proxy_protocol/listen.md) the header's source; over a unix listener there is none, and only
`max_handshakes` counts. A handshake whose client says nothing holds about 25 KB of the process (24.8 to 25.1 KB a
handshake, measured by the server's resident memory with 1000, 2000 and 4000 such clients held from another process), so
the default 1000 places hold about 25 MB. About 7 KB of it is managed memory, the handshake's task, its connection's
state and its deadline (7.0 to 7.3 KB, counted by the collector against the same connections refused at accept); the
rest is the read's plain memory. One whose ClientHello came holds the handshake's state besides (rule 19 of
[the TLS page](README.md#the-rules)).

What the places do not catch: they bound an address, not a client. An IPv6 client holds a /64, so many addresses,
each with a share of its own (lifting that takes a share per prefix beside the one per address); clients behind one
NAT, or behind a balancer without the PROXY protocol, share one address's places, so such a server raises
`max_handshakes_per_address` or sets it to zero; and a peer of many addresses can still take every place of the total
for `handshake_timeout` each (with a slow `identity_for`, for as long as its task runs), which only a shorter timeout
narrows. With `max_handshakes` zero and a share set, the
table of addresses has no bound but the connections alive.

## Parameters

| Parameter | Description |
|---|---|
| `address` | `"host:port"` or `":port"`, as [tcp::listen](../tcp/listen.md) takes it; port 0 is a free one |
| `inner` | the listener whose connections get the handshake |
| `c` | the settings of every connection: the identities, the groups, the cipher suites, the ALPN protocols, the timeout, the bounds of the handshakes in progress |

## Return value

The listener, bound and accepting. Or the [io::error](../../io/error/README.md): `EINVAL` for a config a handshake cannot
start with (no identity, no group or no cipher suite, an ALPN protocol of 0 or more than 255 bytes), checked before
the address is bound; what [tcp::listen](../tcp/listen.md) returns for an address it cannot bind (`EADDRINUSE`). (3)
fails only for the config.

## Complexity

The bind of [tcp::listen](../tcp/listen.md); each connection then costs a task and its handshake and, with
`c.max_handshakes_per_address` set, an entry and a leave of the listener's table of addresses, O(log addresses) each
under the listener's lock.

## Exceptions

- (1), (3) `std::system_error` when the accept loop starts the scheduler and a worker's thread cannot be started.
- (3) `std::logic_error` when `inner` is empty (default-constructed), at the call, before the config is checked.
- (2) None.

## Example

A client whose protocol the server does not speak is dropped, and one that never speaks holds no other up: `accept`
gives only the connection whose handshake is done.

```cpp
#include <sgcl/async.h>
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/net.h>
#include <sgcl/net/tls.h>

using namespace sgcl;

async::task<> serve(net::listener incoming) {
    for (;;) {
        auto c = co_await incoming.async_accept();
        if (!c) {
            println("accept: {}", c.error().is_closed());
            co_return;
        }
        co_await c->async_write(net::tls::state_of(*c)->alpn + "\n");
        if (auto done = co_await c->async_close(); !done) println("{}", done.error().message());
    }
}

int main() {
    net::tls::config server_cfg;
    server_cfg.identities = {
        net::tls::identity(io::read_text("tests/net/tls_testdata/ecdsa.pem"),
                           crypto::read_secret("tests/net/tls_testdata/ecdsa.key"))};
    server_cfg.alpn = {"echo/1"};
    net::listener incoming = net::tls::listen("127.0.0.1:0", server_cfg);
    auto serving = async::spawn(serve(incoming));
    string address = incoming.local_endpoint().to_string();

    net::tls::config cfg;
    cfg.roots = crypto::x509::certificate_pool::from_pem(
        io::read_text("tests/net/tls_testdata/ca.pem"));
    cfg.alpn = {"h2"};
    println("{}", net::tls::connect(address, cfg).has_value());

    net::connection silent = net::tcp::connect(address);  // never says a word
    cfg.alpn = {"echo/1"};
    auto c = net::tls::connect(address, cfg);
    println("{}", **c->read_line());

    if (auto done = incoming.close(); !done) println("{}", done.error().message());
    serving.wait();
    if (auto done = silent.close(); !done) println("{}", done.error().message());
}
```

Output:

```text
false
echo/1
accept: true
```

A task binds a listener, or learns why it cannot:

```cpp
#include <sgcl/async.h>
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/net.h>
#include <sgcl/net/tls.h>

using namespace sgcl;

async::task<> start(net::tls::config cfg) {
    auto l = co_await net::tls::async_listen("127.0.0.1:0", cfg);
    if (!l) {
        println("{}", l.error().message());
        co_return;
    }
    println("listening");
    if (auto done = l->close(); !done) println("{}", done.error().message());
}

int main() {
    async::run(start({}));

    net::tls::config cfg;
    cfg.identities = {
        net::tls::identity(io::read_text("tests/net/tls_testdata/ed25519.pem"),
                           crypto::read_secret("tests/net/tls_testdata/ed25519.key"))};
    async::run(start(cfg));
}
```

Output:

```text
tls a server's config without an identity or an identity_for: Invalid argument
listening
```

TLS over a listener that reads the PROXY protocol's header: the client's address is the header's.

```cpp
#include <sgcl/async.h>
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/net.h>
#include <sgcl/net/proxy_protocol.h>
#include <sgcl/net/tls.h>

using namespace sgcl;

int main() {
    net::tls::config server_cfg;
    server_cfg.identities = {
        net::tls::identity(io::read_text("tests/net/tls_testdata/ecdsa.pem"),
                           crypto::read_secret("tests/net/tls_testdata/ecdsa.key"))};
    net::listener proxied = net::proxy_protocol::listen("127.0.0.1:0");
    net::listener incoming = net::tls::listen(proxied, server_cfg);

    net::proxy_protocol::header h;
    h.source = net::endpoint("203.0.113.7:51000");
    h.destination = net::endpoint("192.0.2.1:443");
    net::connection raw = net::proxy_protocol::connect(incoming.local_endpoint().to_string(), h);
    net::tls::config cfg;
    cfg.roots = crypto::x509::certificate_pool::from_pem(
        io::read_text("tests/net/tls_testdata/ca.pem"));
    cfg.server_name = "localhost";
    auto client = async::spawn(net::tls::async_client(raw, cfg));
    net::connection c = incoming.accept();
    println("{}", c.remote_endpoint());
    client.wait();
    if (auto done = incoming.close(); !done) println("{}", done.error().message());
}
```

Output:

```text
203.0.113.7:51000
```

## See also

- [server, async_server](server.md): the handshake each connection gets
- [net::listener](../listener/README.md): what it returns; [tcp::listen](../tcp/listen.md): the listener inside
- [config](config.md), [identity](identity/README.md): the settings and the certificate
- [net::http::server](../http/server/README.md): https over such a listener
- [net::tls](README.md)
