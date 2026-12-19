[sgcl](../../README.md) › [crypto](../README.md) › [age](../age.md)

# sgcl::crypto::age::recipient

```cpp
#include <sgcl/crypto/age.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::age {
    class recipient;
}
```

`sgcl::crypto::age::recipient` is whom an [age](../age.md) file is encrypted to: an X25519 public key, written
`age1…` in Bech32, or an SSH public key, ssh-ed25519 or ssh-rsa, written as OpenSSH writes it in `authorized_keys`
and `id_ed25519.pub`. A value: copied, compared, kept in a vector, holding the key's bytes and nothing for the
collector.

**The implementation has not been through an independent cryptographic audit.**

## Rules

- **Text or a key**: [parse](parse.md) and the constructor read `age1…` and the OpenSSH line (the comment after the
  key ignored); the constructors of the module's keys make one of an `x25519::public_key`, an
  `ed25519::public_key` (as ssh-ed25519) or an `rsa::public_key` (as ssh-rsa).
- **ssh-rsa keys of 2048 bits and more**, as age; a smaller one is refused.
- **What a file reveals**: an X25519 stanza holds an ephemeral key alone; an SSH stanza names the key by the first four
  bytes of its SHA-256, so a file encrypted to an SSH key says to whom, to anyone who knows the key.

## Member types

| Type | Definition |
|---|---|
| [kind](../age-recipient-kind.md) | `enum class kind : uint8_t { x25519, ssh_ed25519, ssh_rsa }` |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](age-recipient.md) | a recipient of text or of a key |
| [parse](parse.md) | a recipient of text, into an `expected` (static) |
| [type](type.md) | the kind of key |
| [to_string](to_string.md) | `age1…`, or the OpenSSH line |

## Non-member functions

| Function | Description |
|---|---|
| [operator==](operator_cmp.md) | whether two recipients are the same key |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto id = crypto::age::identity::generate();
    crypto::age::recipient r(id.to_recipient().to_string());  // as a config file holds it
    println("{}", r == id.to_recipient());
    println("{}",
            string(
                crypto::age::decrypt(crypto::age::encrypt(string("hi").as_span(), r), id).value()));
}
```

Output:

```text
true
hi
```

## See also

- [age::identity](../age-identity/README.md): the other half
- [sgcl::crypto::age](../age.md)
