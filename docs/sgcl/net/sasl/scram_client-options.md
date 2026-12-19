[sgcl](../../README.md) › [net](../README.md) › [sasl](README.md) › [scram_client](scram_client/README.md) › options

# sgcl::net::sasl::scram_client::options

```cpp
#include <sgcl/net/sasl.h>

namespace sgcl::net::sasl {
    class scram_client {
    public:
        struct options {
            string authzid;
            channel_binding binding = channel_binding::none;
            vector<byte> binding_data;
            bool supports_binding = false;
            string nonce;
            uint32_t max_iterations = 1000000;
        };
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::sasl::scram_client::options` is how a [scram_client](scram_client/README.md)'s exchange starts.

## Member objects

| Member | Description |
|---|---|
| `authzid` | the identity to act as; empty by default: the user's own |
| `binding` | the channel's binding, the -PLUS mechanism; none by default |
| `binding_data` | the channel's data for it ([channel_binding_data](channel_binding_data.md)) |
| `supports_binding` | with no binding: the client could bind (it is over TLS), its GS2 flag `y`, so that a server that offered -PLUS sees a downgrade; false by default: `n` |
| `nonce` | the client's nonce, for a test's vector; empty by default: 24 random bytes |
| `max_iterations` | the most PBKDF2 iterations a server may ask for; a server-first past it fails the exchange before any hashing (a hostile server's `i=4294967295` would hold the client for minutes); 1 000 000 by default |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/sasl.h>

using namespace sgcl;

int main() {
    net::sasl::scram_client::options o;
    o.binding = net::sasl::channel_binding::tls_server_end_point;
    o.binding_data = vector<byte>(32);
    o.nonce = "n0nce";
    println("{}", net::sasl::scram_client(net::sasl::scram_hash::sha256, "ann", "pw", o).first());
    o.binding = net::sasl::channel_binding::none;
    o.supports_binding = true;
    println("{}", net::sasl::scram_client(net::sasl::scram_hash::sha256, "ann", "pw", o).first());
    o.max_iterations = 10000;
    net::sasl::scram_client c(net::sasl::scram_hash::sha256, "ann", "pw", o);
    c.first();
    println("{}", c.final("r=n0nceXYZ,s=QUJD,i=600000").error().message());
}
```

Output:

```text
p=tls-server-end-point,,n=ann,r=n0nce
y,,n=ann,r=n0nce
SCRAM the server asks for 600000 iterations, past the limit of 10000: SASL authentication failed
```

## See also

- [scram_client](scram_client/README.md)
- [channel_binding_data](channel_binding_data.md)
