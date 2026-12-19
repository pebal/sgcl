[sgcl](../README.md) › [crypto](README.md) › [webauthn](webauthn.md)

# sgcl::crypto::webauthn::attestation_type

```cpp
#include <sgcl/crypto/webauthn.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::webauthn {
    enum class attestation_type : uint8_t { none, self, basic };
}
```

How a registration's attestation statement vouches for the authenticator (§6.5.4), what
[credential](webauthn-credential.md)`::attestation` says.

| Value | Description |
|---|---|
| `none` | the format none: nothing is said of the authenticator |
| `self` | packed without a certificate: signed by the credential's own key, which proves only that the key is the authenticator's |
| `basic` | a certificate chain (packed's x5c, fido-u2f, apple) in `credential::certificates`, which the program judges against its roots |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    crypto::webauthn::relying_party rp{"example.com", "Example", {"https://example.com"}};
    println("{}", int(crypto::webauthn::attestation_type::basic));
}
```

Output:

```text
2
```

## See also

- [webauthn::credential](webauthn-credential.md)
- [sgcl::crypto::webauthn](webauthn.md)
