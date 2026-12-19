[sgcl](../README.md) › [crypto](README.md) › [openpgp](openpgp.md)

# sgcl::crypto::openpgp::limits

```cpp
#include <sgcl/crypto/openpgp.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::openpgp {
    struct limits {
        uint64_t max_argon2_memory = uint64_t(256) << 20;
        uint32_t max_argon2_passes = 10;
        uint64_t max_argon2_total = uint64_t(1) << 30;
        uint64_t max_s2k_hashing = uint64_t(1) << 30;
    };
}
```

The costs a message or a key from outside may ask of a call, checked before they are spent: the S2Ks of a protected
[secret key](openpgp-secret_key/parse.md) and of a [password message](openpgp-decrypt_with_password.md) name their own
Argon2 memory and passes or their own count of iterated hashing, and a crafted one would otherwise ask for gigabytes and
minutes. Each S2K is held to the first two; all of a call's S2Ks together — every SKESK tried, every protected key
packet — to the last two. An S2K past a limit is [errc::unsupported](errc.md), the message naming the limit
(`limits::max_argon2_memory`, `max_argon2_passes`, `max_argon2_total` or `max_s2k_hashing`), and nothing of it is
derived. The Argon2 defaults are the module's cap on a derivation that comes with data: 256 MiB an S2K, and 1 GiB of
bytes × passes a call. They take RFC 9580's second recommended set (64 MiB, three passes), which this module writes
([encrypt_with_password](openpgp-encrypt_with_password.md), [secret_key::to_armor](openpgp-secret_key/to_armor.md) with
a passphrase): what it writes reads under them, a key whatever its count of subkeys, since `to_armor` protects all its
key packets under one specifier, derived once. A key the module protected before it did so has a specifier a key packet
and reads under them up to five key packets; more need `max_argon2_total` raised. The RFC's first recommended set, 2 GiB
in one pass, needs `max_argon2_memory` and `max_argon2_total` raised, by a program for the messages and keys it trusts.

## Member objects

| Member | Description |
|---|---|
| `max_argon2_memory` | the most memory, in bytes, one Argon2 S2K may ask; 256 MiB by default |
| `max_argon2_passes` | the most passes one Argon2 S2K may ask; 10 by default |
| `max_argon2_total` | the most bytes × passes all of a call's Argon2 S2Ks may ask together; 1 GiB by default |
| `max_s2k_hashing` | the most bytes all of a call's iterated and salted S2Ks may hash together; 1 GiB by default |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto message =
        crypto::openpgp::encrypt_with_password(string("a note").as_span(),
                                               crypto::secret_text("password").as_span());

    // a reader that allows no more than 16 MiB of Argon2: the message asks 64 MiB
    crypto::openpgp::limits small{.max_argon2_memory = uint64_t(16) << 20};
    auto refused =
        crypto::openpgp::decrypt_with_password(*message, crypto::secret_text("password").as_span(),
                                               {}, small);
    println("{}", refused.error().message());
    println("{}", crypto::openpgp::decrypt_with_password(*message,
                                                         crypto::secret_text("password").as_span())
                      .has_value());
}
```

Output:

```text
OpenPGP: an Argon2 S2K of more memory than limits::max_argon2_memory
true
```

## See also

- [secret_key::parse](openpgp-secret_key/parse.md), [decrypt_with_password](openpgp-decrypt_with_password.md): what
  takes them
- [argon2](argon2/README.md): the derivation they bound
- [sgcl::crypto::openpgp](openpgp.md)
