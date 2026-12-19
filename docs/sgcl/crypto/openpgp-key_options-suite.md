[sgcl](../README.md) › [crypto](README.md) › [openpgp](openpgp.md) › [key_options](openpgp-key_options.md)

# sgcl::crypto::openpgp::key_options::suite

```cpp
#include <sgcl/crypto/openpgp.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::openpgp {
    struct key_options {
        enum class suite : uint8_t { curve25519, curve448 };
    };
}
```

The algorithms of a key [secret_key::generate](openpgp-secret_key/generate.md) makes: the primary key that certifies
and signs, and the subkey that decrypts.

| Value | Description |
|---|---|
| `curve25519` | an [Ed25519](ed25519.md) primary key and an [X25519](x25519.md) subkey, what RFC 9580 requires of every implementation; the default |
| `curve448` | an [Ed448](ed448.md) primary key and an [X448](x448.md) subkey, about 224 bits of security, read by fewer implementations |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    using suite = crypto::openpgp::key_options::suite;
    for (suite s : {suite::curve25519, suite::curve448}) {
        auto key = crypto::openpgp::secret_key::generate({.user_ids = {"Ada <ada@example.org>"},
                                                          .algorithms = s});
        println("{} bytes", key.public_certificate().to_bytes().size());
    }
}
```

Output:

```text
604 bytes
806 bytes
```

## See also

- [key_options](openpgp-key_options.md)
- [sgcl::crypto::openpgp](openpgp.md)
