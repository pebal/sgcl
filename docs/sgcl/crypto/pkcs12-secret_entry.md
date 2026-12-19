[sgcl](../README.md) › [crypto](README.md) › [pkcs12](pkcs12/README.md)

# sgcl::crypto::pkcs12::secret_entry

```cpp
#include <sgcl/crypto/pkcs12.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto {
    class pkcs12 {
    public:
        struct secret_entry {
            string name;
            string algorithm;
            secret_bytes value;
        };
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

`sgcl::crypto::pkcs12::secret_entry` is a secret key of a store [encode_secrets](pkcs12/encode_secrets.md) writes. Its
bytes are a secret of the entry's own, a [secret_bytes](secret_bytes/README.md) set by name (`.value = key.clone()`,
`crypto::secret_bytes(s)` of a [secret](secret/README.md)`<N>`) and zeroed when the entry goes, never copied into
managed memory; the entry is move-only, as the secret is, and `encode_secrets` reads a span of entries and keeps
nothing of them.

## Member objects

| Member | Description |
|---|---|
| `name` | the alias (friendlyName) Java's `KeyStore` names the entry by; empty: none written |
| `algorithm` | the OID of the key's algorithm: `2.16.840.1.101.3.4.1` AES, `1.2.840.113549.2.9` HMAC-SHA-256 |
| `value` | the key's bytes |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto aes = crypto::random::secret(16);
    auto mac = crypto::random::secret(32);
    crypto::pkcs12::secret_entry entries[] = {
        {.name = "payments", .algorithm = "2.16.840.1.101.3.4.1", .value = aes.clone()},
        {.name = "signing", .algorithm = "1.2.840.113549.2.9", .value = mac.clone()},
    };
    const crypto::secret_text password("changeit");
    auto file = crypto::pkcs12::encode_secrets(entries, password.as_span());
    auto store = crypto::pkcs12::parse(file, password.as_span());
    for (size_t i : range(store->secret_count())) {
        println("{} {} {}", store->secret_name(i), store->secret_algorithm(i), store->secret(i).size());
    }
}
```

Output:

```text
payments 2.16.840.1.101.3.4.1 16
signing 1.2.840.113549.2.9 32
```

## See also

- [encode_secrets](pkcs12/encode_secrets.md)
- [sgcl::crypto::pkcs12](pkcs12/README.md)
