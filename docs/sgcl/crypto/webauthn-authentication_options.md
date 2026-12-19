[sgcl](../README.md) › [crypto](README.md) › [webauthn](webauthn.md)

# sgcl::crypto::webauthn::authentication_options

```cpp
#include <sgcl/crypto/webauthn.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::webauthn {
    struct authentication_options {
        bool require_user_verification = false;
        bool allow_counter_regression = false;
        bool allow_cross_origin = false;
    };
}
```

What [verify_authentication](webauthn-verify_authentication.md) requires.

## Member objects

| Member | Description |
|---|---|
| `require_user_verification` | the UV flag required; `false` by default |
| `allow_counter_regression` | a counter not above the stored one accepted (a cloned authenticator); `false` by default |
| `allow_cross_origin` | a ceremony of a frame of another origin accepted; `false` by default |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    crypto::webauthn::authentication_options o{.allow_counter_regression = true};
    println("{}", o.allow_counter_regression);
}
```

Output:

```text
true
```

## See also

- [webauthn::verify_authentication](webauthn-verify_authentication.md)
- [sgcl::crypto::webauthn](webauthn.md)
