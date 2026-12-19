[sgcl](../../README.md) › [net](../README.md) › [sasl](README.md)

# sgcl::net::sasl::channel_binding

```cpp
#include <sgcl/net/sasl.h>

namespace sgcl::net::sasl {
    enum class channel_binding : uint8_t {
        none,
        tls_exporter,
        tls_server_end_point
    };
}
```

What a SCRAM exchange is bound to: the -PLUS mechanisms put the TLS connection's data in the proof, so that an
exchange relayed by a man in the middle that terminates TLS fails.

| Value | Description |
|---|---|
| `none` | no binding: the mechanism without -PLUS |
| `tls_exporter` | RFC 9266: 32 bytes of the TLS exporter for `"EXPORTER-Channel-Binding"`, TLS 1.3 (and 1.2 with the extended master secret) |
| `tls_server_end_point` | RFC 5929: the hash of the server's certificate, any version of TLS |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/sasl.h>

using namespace sgcl;

int main() {
    net::sasl::scram_client::options o;
    o.binding = net::sasl::channel_binding::tls_exporter;
    o.nonce = "x";
    println("{}", net::sasl::scram_client(net::sasl::scram_hash::sha256, "u", "p", o).first());
}
```

Output:

```text
p=tls-exporter,,n=u,r=x
```

## See also

- [channel_binding_data](channel_binding_data.md)
- [sasl](README.md)
