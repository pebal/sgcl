[sgcl](../README.md) › [crypto](README.md) › [webauthn](webauthn.md)

# sgcl::crypto::webauthn::creation_settings

```cpp
#include <sgcl/crypto/webauthn.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::webauthn {
    struct creation_settings {
        vector<cose::algorithm> algorithms = vector<cose::algorithm>{cose::algorithm::es256, cose::algorithm::eddsa,
                                                                     cose::algorithm::rs256};
        string user_verification = "preferred";
        string resident_key = "required";
        string attestation = "none";
        vector<vector<byte>> exclude;
        uint32_t timeout_ms = 300000;
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

What [creation_options](webauthn-creation_options.md) asks of the browser.

## Member objects

| Member | Description |
|---|---|
| `algorithms` | the algorithms accepted, the preferred first; ES256, EdDSA and RS256 by default |
| `user_verification` | "required", "preferred" (the default) or "discouraged" |
| `resident_key` | "required" (the default: a passkey, discoverable), "preferred" or "discouraged" |
| `attestation` | "none" (the default), "indirect", "direct" or "enterprise" |
| `exclude` | the ids of the user's credentials, not to be registered again |
| `timeout_ms` | how long the browser waits, 5 minutes by default |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    crypto::webauthn::creation_settings s{.user_verification = "required"};
    println("{} {}", s.algorithms.size(), s.user_verification);
}
```

Output:

```text
3 required
```

## See also

- [webauthn::creation_options](webauthn-creation_options.md)
- [sgcl::crypto::webauthn](webauthn.md)
