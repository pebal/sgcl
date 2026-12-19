[sgcl](../README.md) › [crypto](README.md) › [webauthn](webauthn.md)

# sgcl::crypto::webauthn::registration_options

```cpp
#include <sgcl/crypto/webauthn.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::webauthn {
    struct registration_options {
        bool require_user_verification = false;
        vector<cose::algorithm> algorithms = vector<cose::algorithm>{cose::algorithm::es256, cose::algorithm::eddsa,
                                                                     cose::algorithm::rs256};
        bool allow_cross_origin = false;
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

What [verify_registration](webauthn-verify_registration.md) requires.

## Member objects

| Member | Description |
|---|---|
| `require_user_verification` | the UV flag required; `false` by default |
| `algorithms` | the algorithms a credential may have |
| `allow_cross_origin` | a ceremony of a frame of another origin accepted; `false` by default |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    crypto::webauthn::registration_options o{.require_user_verification = true};
    println("{}", o.require_user_verification);
}
```

Output:

```text
true
```

## See also

- [webauthn::verify_registration](webauthn-verify_registration.md)
- [sgcl::crypto::webauthn](webauthn.md)
