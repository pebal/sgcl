[sgcl](../../../README.md) › [net](../../README.md) › [ntp](../README.md)

# sgcl::net::ntp::client

```cpp
#include <sgcl/net/ntp.h>

namespace sgcl::net::ntp {
    class client;
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::ntp::client` is a client of one time server for many queries: a program that keeps its clock in step
asks the same server again and again. Without NTS each [query](query.md) is the free [query](../query.md)'s. With
[options](../options.md)`::nts` it keeps what Network Time Security (RFC 8915) makes once and uses many times: the
keys of one key exchange and the server's cookies, each cookie sent once and replaced by the one the answer brings,
so that after the first query a query is one authenticated round trip of UDP, as chrony's NTS client does. Go has
no NTP client in its standard library.

## Rules

- A handle of one word: copies share the server, the keys and the cookies. Its state is made in the constructor; the
  constructor does no I/O, the first query makes the key exchange.
- Queries of one client in flight at once each take a cookie of their own.
- With NTS an answer that does not authenticate is dropped and waited past, never taken; a
  [response](../response.md) says `authenticated`.
- Key exchanges are spaced as RFC 8915 §4.2 asks: a client does not hammer a server whose exchange fails.

## How it works

The key exchange is a TLS 1.3 connection to `"host[:4460]"` with ALPN `ntske/1` (the roots, the client certificate
and the name of `options::tls`, the system's roots by default): the client offers AES-SIV-CMAC-256 and then
AES-128-GCM-SIV, the server answers with its choice, the NTPv4 server and port to use (the exchange's host and 123
when it names none) and eight cookies, and both export the two keys of the session from TLS (RFC 8915 §4.3); the
connection is then closed. The stream's End of Message is found walking on from the last whole record of the
previous read, each record walked once, and an answer past 64 KB is refused.

A query sends an NTPv4 packet with a random Unique Identifier, one cookie, a placeholder for each cookie it is
missing, and an authenticator, AES-SIV (or AES-GCM-SIV) under the client-to-server key over the packet; the answer is
opened with the server-to-client key, and its encrypted fields bring as many new cookies. With no cookie left, or
when the server answers NTS NAK (its cookies refused: a key rotated, a server restarted), the cookies are dropped and
one new key exchange is made; a second NAK is `errc::nts_refused`. A key exchange retried after one that failed, or
after one whose keys got no authenticated answer, waits `min(10 · 1.5^(n−1), 432000)` seconds after the one before,
`n` the retries since keys last worked; a query before then is `errc::nts_key_exchange` ("a retry before its
interval", the seconds left in its path) without contacting the server, and an authenticated answer starts the count
again. The free [query](../query.md) with `nts` keeps nothing between calls: each call makes a key exchange, and its
caller spaces them.

Costs: a key exchange is a TCP connection and a TLS 1.3 handshake (about 0.6 ms on the loopback); a query with a
cookie is one datagram each way on one socket, two AEAD operations over about 230 bytes and a cookie's worth of
memory (about 0.1 ms on the loopback, less than a plain query, which opens a socket each time).

## Member functions

| Function | Description |
|---|---|
| [(constructor)](client.md) | a client of a server, or a copy that shares one |
| `operator=` | the handle of another client |
| [query, async_query](query.md) | the server's answer and this clock's offset |
| [cookies](cookies.md) | the NTS cookies held now |
| [operator bool](operator_bool.md) | whether it is a client |
| [operator==](operator_cmp.md) | whether two handles are the same client |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/net/ntp.h>
#include <sgcl/net/tls.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::ntp::server srv;
    srv.nts_tls.identities = {
        net::tls::identity(io::read_text("tests/net/tls_testdata/ecdsa.pem"),
                           crypto::read_secret("tests/net/tls_testdata/ecdsa.key"))};
    net::udp::socket u = net::udp::bind("127.0.0.1:0");
    srv.nts_server = "127.0.0.1";  // where the key exchange sends its clients
    srv.nts_port = u.local_endpoint().port();
    net::listener ke = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(u));
    auto exchanging = async::spawn(srv.async_serve_key_exchange(ke));

    net::tls::config cfg;
    cfg.roots = crypto::x509::certificate_pool::from_pem(
        io::read_text("tests/net/tls_testdata/ca.pem"));
    cfg.server_name = "localhost";
    net::ntp::client clock(ke.local_endpoint().to_string(), {.nts = true, .tls = cfg});
    for (int i : range(3)) {
        auto r = clock.query();
        println("{} {}", r->authenticated, clock.cookies());
    }
    srv.close();
    serving.wait();
    exchanging.wait();
    // counted after its answer's write: read once the serves end
    println("{}", srv.key_exchanges());
}
```

Output:

```text
true 8
true 8
true 8
1
```

## See also

- [query, async_query](../query.md): one query, without a client
- [server](../server/README.md): the other side, its key exchange
- [cookie_keys](../cookie_keys/README.md): what a server's cookies are sealed under
- [ntp](../README.md)
