[sgcl](../README.md) › [crypto](README.md) › [cose](cose.md)

# sgcl::crypto::cose::algorithm

```cpp
#include <sgcl/crypto/cose.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::cose {
    enum class algorithm : int32_t {
        es256 = -7,
        eddsa = -8,
        es384 = -35,
        es512 = -36,
        ps256 = -37,
        rs256 = -257
    };
}
```

The signature algorithms of COSE the module has, by their numbers in the IANA registry: what a COSE_Key's `alg` and a
COSE_Sign1's protected header name, and what WebAuthn's `pubKeyCredParams` list.

| Value | Description |
|---|---|
| `es256` | ECDSA on P-256 with SHA-256 (-7) |
| `eddsa` | EdDSA, Ed25519 or Ed448 by the key (-8) |
| `es384` | ECDSA on P-384 with SHA-384 (-35) |
| `es512` | ECDSA on P-521 with SHA-512 (-36) |
| `ps256` | RSASSA-PSS with SHA-256, MGF1 SHA-256, a salt of 32 bytes (-37) |
| `rs256` | RSASSA-PKCS1-v1_5 with SHA-256 (-257, RFC 8812) |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    crypto::cose::key key(crypto::ed25519::private_key::generate().public_key());
    println("{}", int32_t(key.alg()));
}
```

Output:

```text
-8
```

## See also

- [cose::key](cose-key/README.md): its alg
- [sgcl::crypto::cose](cose.md)
