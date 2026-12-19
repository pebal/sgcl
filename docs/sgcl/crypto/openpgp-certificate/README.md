[sgcl](../../README.md) › [crypto](../README.md) › [openpgp](../openpgp.md)

# sgcl::crypto::openpgp::certificate

```cpp
#include <sgcl/crypto/openpgp.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::openpgp {
    class certificate;
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::crypto::openpgp::certificate` is an OpenPGP certificate, a transferable public key (RFC 9580 §10.1): the
primary key, its subkeys, its user IDs and the signatures binding them, checked when it is read. It is what a
correspondent publishes and others [encrypt](../openpgp-encrypt.md) to and [verify](../openpgp-verify.md) with; a
[secret_key](../openpgp-secret_key/README.md)'s own is its
[public_certificate](../openpgp-secret_key/public_certificate.md). A v6 certificate takes messages and verifies; a v4
one is read to verify signatures and to decrypt what was made to it.

## Rules

- **Checked when read.** Every self-signature is verified as the certificate is read; a binding that does not verify
  drops what it binds and [problems](problems.md) says so, so what the certificate shows is what its key vouches for.
- **Immutable, a handle of one word.** Copies share it; `==` compares handles.
- **When it can be used** is asked of it at a time: [usable_for_encryption](usable_for_encryption.md),
  [usable_for_signing](usable_for_signing.md), from its expiry, its revocations and its subkeys' bindings.

## How it works

[parse](parse.md) reads the packets once, each declared length trusted only as far as the data holds it, and checks
each binding signature once: one public-key operation per binding, and one more for the back-signature of a signing
subkey, the hashing of all of them within 16 times the input and 1 MiB. What it keeps, it keeps once: the keys'
bodies (a key's fingerprint held in place, its material read from its body), the signature packets, the user IDs
and the subkeys, so [to_bytes](to_bytes.md) and [to_armor](to_armor.md) write them back without signing anything,
the key and user ID packets' headers made as they are written. All of it is managed memory, so a certificate let go
of is counted by the collector's trigger until its sweep: about 3.6 KB a v6 certificate of 1.5 KB (2.3 KB armored)
with three subkeys, 9.5 KB an RSA 3072 certificate of 5.8 KB (8 KB armored).

## Member functions

| Function | Description |
|---|---|
| [(constructor)](openpgp-certificate.md) | a copy, sharing the certificate; one is made by the static functions |
| [parse](parse.md) | one certificate, armored or binary (static) |
| [parse_all](parse_all.md) | every certificate of a keyring (static) |

#### Observers

| Function | Description |
|---|---|
| [version](version.md) | 6 or 4 |
| [fingerprint](fingerprint.md) | the primary key's fingerprint, upper-case hex |
| [user_ids](user_ids.md) | the user IDs, the primary one first |
| [created](created.md) | when the primary key was made |
| [expires](expires.md) | when the primary key expires, or never |
| [revoked](revoked.md) | whether the primary key is revoked |
| [usable_for_encryption](usable_for_encryption.md) | whether a message can be encrypted to it at a time |
| [usable_for_signing](usable_for_signing.md) | whether its signatures of a time can be valid |
| [problems](problems.md) | what was dropped while reading and why |

#### Conversions

| Function | Description |
|---|---|
| [to_armor](to_armor.md) | the certificate armored, `PUBLIC KEY BLOCK` |
| [to_bytes](to_bytes.md) | the certificate's packets, binary |

## Non-member functions

| Function | Description |
|---|---|
| [operator==](operator_cmp.md) | whether two handles are the same certificate |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/time.h>

using namespace sgcl;

int main() {
    auto key = crypto::openpgp::secret_key::generate({.user_ids = {"Ada <ada@example.org>"}});
    string published = key.public_certificate().to_armor();

    // what a correspondent does with the text
    auto cert = crypto::openpgp::certificate::parse(published.as_span());
    println("v{} {} digits", cert->version(), cert->fingerprint().size());
    println("{}", cert->user_ids()[0]);
    println("{}", cert->usable_for_encryption(time::now()));
}
```

Output:

```text
v6 64 digits
Ada <ada@example.org>
true
```

## See also

- [secret_key](../openpgp-secret_key/README.md): the key behind it
- [encrypt](../openpgp-encrypt.md), [verify](../openpgp-verify.md): what it is for
- [sgcl::crypto::openpgp](../openpgp.md)
