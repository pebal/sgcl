[sgcl](../../README.md) › [net](../README.md) › [dtls](README.md)

# sgcl::net::dtls::options

```cpp
#include <sgcl/net/dtls.h>

namespace sgcl::net::dtls {
    struct options {
        size_t mtu = 1200;
        duration retransmit = duration::zero();
        duration handshake_timeout = 30 * second;
        vector<uint16_t> srtp_profiles;
        bool connection_id = false;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::dtls::options` is what a DTLS client or listener takes beside the [tls::config](../tls/config.md): what
is about datagrams. A designated initializer names what differs: `net::dtls::connect(a, cfg, {.mtu = 1400})`.

## Member objects

| Member | Description |
|---|---|
| `mtu` | the largest datagram sent, the IP and UDP headers left out: the handshake's messages are fragmented to it, and [max_message_size](connection/max_message_size.md) is made from it; under 2000 a client's first hello leaves out the X25519MLKEM768 share (unless it is the only group); 1200 by default |
| `retransmit` | the first wait before a flight not answered is sent again, doubled each time up to 60 s, ten times at most; zero by default: 1 s (RFC 6347 §4.2.4.1, RFC 9147 §5.8.2). A first wait above 30 s is followed by waits of 60 s. `duration::max()` never sends a flight again: the wait's end, the flight's time plus the wait, saturates at the end of the clock's count of nanoseconds, and `handshake_timeout` still ends a handshake that gets no answer |
| `handshake_timeout` | the whole handshake, its retransmissions included; past it the client's call fails, or the listener drops the association, with `ETIMEDOUT`; `duration::max()` is no deadline, on the client and in the listener; 30 s by default |
| `srtp_profiles` | `use_srtp` (RFC 5764): the SRTP protection profiles a client offers or a server accepts, in preference order (1 `SRTP_AES128_CM_HMAC_SHA1_80`, 2 `SRTP_AES128_CM_HMAC_SHA1_32`, 7 `SRTP_AEAD_AES_128_GCM`, 8 `SRTP_AEAD_AES_256_GCM`); empty by default: none |
| `connection_id` | reserved: the connection ids of RFC 9146 and RFC 9147 §9 are not negotiated in this version, whatever it says; false by default |

## Example

```cpp
#include <sgcl/async.h>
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
    net::dtls::options server_o = {.srtp_profiles = {7, 1}};
    net::dtls::listener l = net::dtls::listen("127.0.0.1:0", server_cfg, server_o).value();
    async::go(echo(l));

    net::tls::config cfg;
    cfg.roots = crypto::x509::certificate_pool::from_pem(
        io::read_text("tests/net/tls_testdata/ca.pem"));
    cfg.server_name = "localhost";
    net::dtls::options o = {.mtu = 600, .srtp_profiles = {1, 7}};
    net::dtls::connection c = net::dtls::connect(l.local_endpoint().to_string(), cfg, o).value();
    println("{} {}", c.max_message_size(), c.srtp_profile());
    if (auto done = c.close(); !done) println("{}", done.error().message());
    if (auto done = l.close(); !done) println("{}", done.error().message());
}
```

Output:

```text
578 7
```

## See also

- [connect, async_connect](connect.md), [listen, async_listen](listen.md): what takes it
- [tls::config](../tls/config.md): the rest
- [sgcl::net::dtls](README.md)
