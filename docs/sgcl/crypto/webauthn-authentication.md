[sgcl](../README.md) › [crypto](README.md) › [webauthn](webauthn.md)

# sgcl::crypto::webauthn::authentication

```cpp
#include <sgcl/crypto/webauthn.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::webauthn {
    struct authentication {
        vector<byte> credential_id;
        uint32_t sign_count = 0;
        bool user_verified = false;
        bool backup_eligible = false;
        bool backed_up = false;
        vector<byte> user_handle;
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

What a login establishes ([verify_authentication](webauthn-verify_authentication.md)).

## Member objects

| Member | Description |
|---|---|
| `credential_id` | the credential that signed |
| `sign_count` | its new counter, to store |
| `user_verified` | whether the user was verified (UV) |
| `backup_eligible` | whether the credential may be synced (BE) |
| `backed_up` | whether it is synced (BS) |
| `user_handle` | the user handle the authenticator gave (a discoverable credential's), empty when none |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    crypto::webauthn::authentication a;
    println("{} {}", a.sign_count, a.user_handle.empty());
}
```

Output:

```text
0 true
```

## See also

- [webauthn::verify_authentication](webauthn-verify_authentication.md)
- [sgcl::crypto::webauthn](webauthn.md)
