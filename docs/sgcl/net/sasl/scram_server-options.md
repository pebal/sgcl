[sgcl](../../README.md) › [net](../README.md) › [sasl](README.md) › [scram_server](scram_server/README.md) › options

# sgcl::net::sasl::scram_server::options

```cpp
#include <sgcl/net/sasl.h>

namespace sgcl::net::sasl {
    class scram_server {
    public:
        struct options {
            vector<byte> tls_exporter;
            vector<byte> tls_server_end_point;
            bool plus_offered = false;
            string nonce;
        };
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::sasl::scram_server::options` is what a [scram_server](scram_server/README.md) knows of the channel.

## Member objects

| Member | Description |
|---|---|
| `tls_exporter` | the channel's data for tls-exporter ([channel_binding_data](channel_binding_data.md)); empty by default: a client asking for it refused |
| `tls_server_end_point` | the same for tls-server-end-point |
| `plus_offered` | the server offered -PLUS mechanisms: a client's `y` is then a downgrade, refused; false by default |
| `nonce` | the server's part of the nonce, for a test's vector; empty by default: 24 random bytes |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/sasl.h>

using namespace sgcl;

int main() {
    net::sasl::scram_server::options o;
    o.plus_offered = true;
    net::sasl::scram_server srv(net::sasl::scram_hash::sha256, {}, o);
    println("{}", srv.first("y,,n=ann,r=abc").error().message());
}
```

Output:

```text
SCRAM a client that saw no -PLUS where one was offered: a downgrade: SASL authentication failed
```

## See also

- [scram_server](scram_server/README.md)
- [channel_binding_data](channel_binding_data.md)
