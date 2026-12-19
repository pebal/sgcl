[sgcl](../../README.md) › [net](../README.md) › [sasl](README.md)

# sgcl::net::sasl::channel_binding_data

```cpp
expected<vector<byte>, io::error> channel_binding_data(const net::connection& c,
                                                       channel_binding kind);
```

The data that binds a SCRAM exchange to the TLS connection under it, the same at both ends: tls-exporter (RFC 9266),
32 bytes of [tls::export_keying_material](../tls/export_keying_material.md) for `"EXPORTER-Channel-Binding"` and an
empty context; tls-server-end-point (RFC 5929), the hash of the server's certificate by the hash of its signature
(SHA-256 for MD5, SHA-1 and Ed25519). A man in the middle that terminates TLS has other data, and the proof fails.

## Parameters

| Parameter | Description |
|---|---|
| `c` | a TLS connection |
| `kind` | the binding; none gives no data |

## Return value

The data. Or `EINVAL` for a connection without TLS (an empty handle included), a handshake not done, no server
certificate; for tls-exporter, `io::errc::closed` once the connection's work has ended (`close()`, a failure), when
its exporter's secret is zeroed ([tls::export_keying_material](../tls/export_keying_material.md)).

## Complexity

One HKDF or one hash of the certificate.

## Exceptions

None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/net.h>
#include <sgcl/net/sasl.h>
#include <sgcl/net/tls.h>

using namespace sgcl;

int main() {
    net::tls::config server_cfg;
    server_cfg.identities = {
        net::tls::identity(io::read_text("tests/net/tls_testdata/ecdsa.pem"),
                           crypto::read_secret("tests/net/tls_testdata/ecdsa.key"))};
    net::listener l = net::tls::listen("127.0.0.1:0", server_cfg);
    net::tls::config cfg;
    cfg.roots = crypto::x509::certificate_pool::from_pem(
        io::read_text("tests/net/tls_testdata/ca.pem"));
    cfg.server_name = "localhost";
    auto client = async::spawn(net::tls::async_connect(l.local_endpoint().to_string(), cfg));
    net::connection s = l.accept();
    net::connection c = client.wait().value();
    for (auto kind : {net::sasl::channel_binding::tls_exporter, net::sasl::channel_binding::tls_server_end_point}) {
        auto a = net::sasl::channel_binding_data(c, kind);
        auto b = net::sasl::channel_binding_data(s, kind);
        println("{} {}", a->size(), *a == *b);
    }
    if (auto done = l.close(); !done) println("{}", done.error().message());
}
```

Output:

```text
32 true
32 true
```

## See also

- [channel_binding](channel_binding.md)
- [scram_client::options](scram_client-options.md)
- [sasl](README.md)
