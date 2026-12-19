[sgcl](../../README.md) › [net](../README.md) › [sasl](README.md)

# sgcl::net::sasl::scram_hash

```cpp
#include <sgcl/net/sasl.h>

namespace sgcl::net::sasl {
    enum class scram_hash : uint8_t {
        sha1,
        sha256
    };
}
```

The hash of a SCRAM mechanism.

| Value | Description |
|---|---|
| `sha1` | SCRAM-SHA-1 (RFC 5802): keys and signatures of 20 bytes |
| `sha256` | SCRAM-SHA-256 (RFC 7677): of 32 bytes, the one to prefer |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/sasl.h>

using namespace sgcl;

int main() {
    auto c = net::sasl::scram_credentials::derive("pw", net::sasl::scram_hash::sha1);
    println("{}", c.stored_key.size());
}
```

Output:

```text
20
```

## See also

- [scram_mechanism](scram_mechanism.md)
- [sasl](README.md)
