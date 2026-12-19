[sgcl](../README.md) › [crypto](README.md) › [openpgp](openpgp.md)

# sgcl::crypto::openpgp::key_options

```cpp
#include <sgcl/crypto/openpgp.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::openpgp {
    struct key_options {
        vector<string> user_ids;
        enum class suite : uint8_t { curve25519, curve448 } algorithms = suite::curve25519;
        optional<duration> expires_in;
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

What [secret_key::generate](openpgp-secret_key/generate.md) makes a key with: its user IDs, its algorithms and its
expiry, given as designated initializers, `generate({.user_ids = {"Ada <ada@example.org>"}})`.

## Member types

| Type | Definition |
|---|---|
| [suite](openpgp-key_options-suite.md) | the algorithms of the key: Ed25519 and X25519, or Ed448 and X448 |

## Member objects

| Member | Description |
|---|---|
| `user_ids` | the user IDs, `"Name <address>"`, each certified by the key, the first the primary one; none by default |
| `algorithms` | the [suite](openpgp-key_options-suite.md); `suite::curve25519` by default |
| `expires_in` | how long the key is valid from now, set on the primary key and the subkey; none by default: never expires |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace std::chrono_literals;
using namespace sgcl;

int main() {
    crypto::openpgp::key_options o{
        .user_ids = {"Ada <ada@example.org>"},
        .expires_in = 365 * 24h,
    };
    auto cert = crypto::openpgp::secret_key::generate(o).public_certificate();
    println("{} {}", cert.user_ids()[0], cert.expires().has_value());
}
```

Output:

```text
Ada <ada@example.org> true
```

## See also

- [secret_key::generate](openpgp-secret_key/generate.md): what takes it
- [sgcl::crypto::openpgp](openpgp.md)
