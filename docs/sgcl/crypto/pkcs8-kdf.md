[sgcl](../README.md) › [crypto](README.md) › [pkcs8](pkcs8.md)

# sgcl::crypto::pkcs8::kdf

```cpp
#include <sgcl/crypto/pkcs8.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::pkcs8 {
    enum class kdf : uint8_t {
        pbkdf2,
        scrypt
    };
}
```

`sgcl::crypto::pkcs8::kdf` is the key derivation a key is sealed with ([options](pkcs8-options.md)), inside PBES2
(RFC 8018 §6.2). A reader takes either, whichever the key names.

| Value | Description |
|---|---|
| `pbkdf2` | PBKDF2 with HMAC-SHA-256 (RFC 8018 §5.2) of `options::iterations`: what every reader takes; the default |
| `scrypt` | scrypt (RFC 7914 §7) of `options::scrypt`: memory-hard; OpenSSL and Python read it, Java and .NET do not |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto key = crypto::ed25519::private_key::generate();
    const crypto::secret_text password = "pw";
    auto der = key.to_pkcs8_der(password.as_span(),
                                {.kdf = crypto::pkcs8::kdf::scrypt,
                                 .scrypt = {.cost = 1024, .block_size = 8, .parallelism = 1}});
    println("{}",
            crypto::ed25519::private_key::from_pkcs8_der(der, password.as_span()).has_value());
}
```

Output:

```text
true
```

## See also

- [options](pkcs8-options.md)
- [sgcl::crypto::pkcs8](pkcs8.md)
