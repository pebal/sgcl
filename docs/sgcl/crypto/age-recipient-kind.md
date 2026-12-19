[sgcl](../README.md) › [crypto](README.md) › [age](age.md) › [recipient](age-recipient/README.md)

# sgcl::crypto::age::recipient::kind

```cpp
#include <sgcl/crypto/age.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::age {
    class recipient {
    public:
        enum class kind : uint8_t { x25519, ssh_ed25519, ssh_rsa };
    };
}
```

The kind of key of a [recipient](age-recipient/README.md) or an [identity](age-identity/README.md), what
[type](age-recipient/type.md) gives: the kind of stanza a file has for it.

| Value | Description |
|---|---|
| `x25519` | an X25519 key, `age1…` and `AGE-SECRET-KEY-1…`: the stanza `X25519` |
| `ssh_ed25519` | an SSH Ed25519 key: the stanza `ssh-ed25519`, to the key's X25519 form, tweaked |
| `ssh_rsa` | an SSH RSA key of 2048 bits or more: the stanza `ssh-rsa`, RSA-OAEP with SHA-256 |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto id = crypto::age::identity(crypto::ed25519::private_key::generate());
    println("{}", id.to_recipient().type() == crypto::age::recipient::kind::ssh_ed25519);
}
```

Output:

```text
true
```

## See also

- [age::recipient](age-recipient/README.md), [age::identity](age-identity/README.md)
