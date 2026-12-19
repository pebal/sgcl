[sgcl](../../../README.md) › [net](../../README.md) › [ntp](../README.md) › [server](README.md)

# sgcl::net::ntp::server::serve_key_exchange, async_serve_key_exchange

```cpp
expected<void, io::error> serve_key_exchange(const string& address = ":4460") const;                                // (1)
expected<void, io::error> serve_key_exchange(const net::listener& l) const;                                         // (2)
async::task<expected<void, io::error>> async_serve_key_exchange(const string& address = ":4460") const noexcept;    // (3)
async::task<expected<void, io::error>> async_serve_key_exchange(const net::listener& l) const;                      // (4)
```

Serves NTS's key exchange (RFC 8915 §4) until [close](close.md): TLS 1.3 with ALPN `ntske/1` and the identities of
`nts_tls`, each client given the AEAD it prefers of AES-SIV-CMAC-256 and AES-128-GCM-SIV, the NTPv4 server and
port to ask (`nts_server`, `nts_port`, when set), and eight cookies sealed under `cookie_keys` with the keys exported
from its TLS session. [serve](serve.md) then answers the client's NTP requests authenticated, with new cookies.

1. Listens on the TCP address, on the calling thread.
2. Over a TCP listener of the program's.
- (3–4) The same for a task.

## How it works

A client whose TLS handshake is done is taken only within the server's `max_connections` sessions (1000 by
default) and its address's `max_connections_per_address` (100): one past either is closed at its accept, before a
session is made for it, and every session gives its places back as it ends, whatever ends it; a client of a Unix
socket counts in no address ([connections](connections.md) reads the sessions in progress).

Each client is a task of its own: its TLS handshake, then its request read until its End of Message, within 10 s and 16
KiB at most (past either, the Error record "bad request"), then the answer written in one write and the connection
closed. Nothing of the client is kept: its keys travel in its cookies. A `clock` of the program's that throws ends that
client alone: it is answered the Error record Internal Server Error (RFC 8915 §4.1.3, code 2) and End, its connection
is closed, the exchange is not counted, and the server's `on_error` is told; the serve goes on with the other clients
and nothing reaches [on_unhandled](../../../async/on_unhandled.md). A request that asks for no NTPv4 or offers neither AEAD is answered with the
empty record of the protocol or of the AEAD (RFC 8915 §4.1.2, §4.1.5).

## Parameters

| Parameter | Description |
|---|---|
| `address` | `"host:port"` or `":port"`; `":4460"`, NTS-KE's port, by default |
| `l` | a TCP listener; TLS is put over it here |

## Return value

`net::errc::server_closed` after [close](close.md); `EINVAL` when `nts_tls` has no identity; the listen's error.

## Complexity

Per client a TLS 1.3 handshake, a request of at most 16 KiB read, eight cookies sealed.

## Exceptions

- (1–2) `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.
- (2), (4) `std::logic_error` when `l` is empty (default-constructed), at the call, before a task is made: the server
  keeps nothing of it.
- (3) None.

## Example

```cpp
#include <sgcl/async.h>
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
    println("{}", clock.query()->authenticated);
    srv.close();
    serving.wait();
    exchanging.wait();
    // after the serves: both counts are taken after their sends
    println("{} {}", srv.key_exchanges(), srv.answered());
}
```

Output:

```text
true
1 1
```

## See also

- [serve, async_serve](serve.md): the NTP side
- [cookie_keys](../cookie_keys/README.md)
- [server](README.md)
