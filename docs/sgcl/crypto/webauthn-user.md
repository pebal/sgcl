[sgcl](../README.md) › [crypto](README.md) › [webauthn](webauthn.md)

# sgcl::crypto::webauthn::user

```cpp
#include <sgcl/crypto/webauthn.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::webauthn {
    struct user {
        vector<byte> id;
        string name;
        string display_name;
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

The account a credential is made for.

## Member objects

| Member | Description |
|---|---|
| `id` | the user handle: random bytes of the site's, at most 64, no personal data (it is returned by the authenticator at each login) |
| `name` | the account's name, as the user would type it |
| `display_name` | the name shown |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    crypto::webauthn::user u{crypto::random::bytes(16), "alice@example.com", "Alice"};
    println("{} {}", u.id.size(), u.display_name);
}
```

Output:

```text
16 Alice
```

## See also

- [webauthn::creation_options](webauthn-creation_options.md)
- [sgcl::crypto::webauthn](webauthn.md)
