[sgcl](../../../README.md) › [net](../../README.md) › [dtls](../README.md) › [connection](README.md)

# sgcl::net::dtls::connection::srtp_profile

```cpp
uint16_t srtp_profile() const;
```

The SRTP protection profile `use_srtp` settled (RFC 5764 §4.1.2): the first of the server's
[options](../options.md)`::srtp_profiles` the client offered, 0 when either side offered none or they had none in
common.

## Parameters

None.

## Return value

The profile's number, or 0.

## Complexity

Constant.

## Exceptions

`std::logic_error` when the handle is empty (default-constructed).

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
    net::dtls::options o = {.srtp_profiles = {1}};
    net::dtls::listener l = net::dtls::listen("127.0.0.1:0", server_cfg, o).value();
    async::go(echo(l));

    net::tls::config cfg;
    cfg.roots = crypto::x509::certificate_pool::from_pem(
        io::read_text("tests/net/tls_testdata/ca.pem"));
    cfg.server_name = "localhost";
    string at = l.local_endpoint().to_string();
    net::dtls::connection c = net::dtls::connect(at, cfg, {.srtp_profiles = {7, 1}}).value();
    net::dtls::connection plain = net::dtls::connect(at, cfg).value();
    println("{} {}", c.srtp_profile(), plain.srtp_profile());
    if (auto done = c.close(); !done) println("{}", done.error().message());
    if (auto done = plain.close(); !done) println("{}", done.error().message());
    if (auto done = l.close(); !done) println("{}", done.error().message());
}
```

Output:

```text
1 0
```

## See also

- [export_keying_material](export_keying_material.md): the SRTP keys
- [options](../options.md): `srtp_profiles`
- [connection](README.md)
