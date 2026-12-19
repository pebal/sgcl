[sgcl](../README.md) › [crypto](README.md) › [webauthn](webauthn.md)

# sgcl::crypto::webauthn::relying_party

```cpp
#include <sgcl/crypto/webauthn.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::webauthn {
    struct relying_party {
        string id;
        string name;
        vector<string> origins;
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

The site of the ceremonies.

## Member objects

| Member | Description |
|---|---|
| `id` | the RP ID, a registrable domain or a host (`example.com`): the authenticator data carries its SHA-256 |
| `name` | the name the browser shows |
| `origins` | the origins whose ceremonies are accepted, as clientDataJSON has them: `https://example.com`, `https://login.example.com` |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    crypto::webauthn::relying_party rp{"example.com", "Example", {"https://example.com"}};
    println("{} {}", rp.id, rp.origins.size());
}
```

Output:

```text
example.com 1
```

## See also

- [webauthn::creation_options](webauthn-creation_options.md)
- [sgcl::crypto::webauthn](webauthn.md)
