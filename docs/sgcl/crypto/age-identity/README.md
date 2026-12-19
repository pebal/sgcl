[sgcl](../../README.md) › [crypto](../README.md) › [age](../age.md)

# sgcl::crypto::age::identity

```cpp
#include <sgcl/crypto/age.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::age {
    class identity;
}
```

`sgcl::crypto::age::identity` is who decrypts an [age](../age.md) file: an X25519 identity, written
`AGE-SECRET-KEY-1…` in upper-case Bech32 as age-keygen writes it, or an SSH private key, Ed25519 or RSA. A secret:
move-only, its key in the object's own memory, zeroed when it goes; a copy is [clone](clone.md).

**The implementation has not been through an independent cryptographic audit.**

## Rules

- **Its recipient** is [to_recipient](to_recipient.md): what to give whoever encrypts for it.
- **An identity's text is a secret**: [to_secret_text](to_secret_text.md) gives it as a
  [secret_text](../secret_text/README.md), [parse](parse.md) reads it from a key file's bytes (best read with
  [read_secret](../read_secret.md)), never through managed memory. The identity has no text form of its own, so `{}`
  does not print it and a log does not take it as a value.
- **SSH keys come as the module's keys**: an `ed25519::private_key` or an `rsa::private_key` moved in, read from the
  OpenSSH key file by [net::ssh](../../net/ssh/README.md) or from PKCS #8 PEM.
- **Keep it on the stack or in a `unique_ptr`**: in a managed object its key would stay in memory until the collector
  found the object dead.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](age-identity.md) | an identity of a key; the move constructor |
| `(destructor)` | zeroes the key |
| [operator=](operator_assign.md) | the move assignment |
| [generate](generate.md) | a new X25519 identity (static) |
| [parse](parse.md) | an X25519 identity of a key file's text (static) |
| [clone](clone.md) | a copy of the key, made on purpose |
| [type](type.md) | the kind of key |
| [to_recipient](to_recipient.md) | its recipient |
| [to_secret_text](to_secret_text.md) | `AGE-SECRET-KEY-1…`, in a `secret_text` |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto id = crypto::age::identity::generate();
    auto text = id.to_secret_text();  // what age-keygen writes into a key file
    auto again = crypto::age::identity::parse(text.as_span());
    println("{}", again->to_recipient() == id.to_recipient());
}
```

Output:

```text
true
```

## See also

- [age::recipient](../age-recipient/README.md): the other half
- [sgcl::crypto::age](../age.md)
