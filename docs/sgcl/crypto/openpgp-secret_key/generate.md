[sgcl](../../README.md) › [crypto](../README.md) › [openpgp](../openpgp.md) › [secret_key](README.md)

# sgcl::crypto::openpgp::secret_key::generate

```cpp
static secret_key generate(const key_options& o);
```

Makes a new v6 key as [key_options](../openpgp-key_options.md) asks: a primary key that certifies and signs, Ed25519
(or Ed448 for `suite::curve448`), with a direct key signature carrying its flags, its features (SEIPD v2) and its
preferences (AES-256 and AES-128, OCB then GCM, SHA-512 and SHA-256, no compression); each user ID with a positive
certification, the first the primary one; and an X25519 (or X448) subkey for encryption with its binding. The keys and
every signature are made now, the expiry, when one is asked, on the primary key and the subkey alike. What `sq key
generate` and OpenPGP.js 6 make.

## Parameters

| Parameter | Description |
|---|---|
| `o` | the user IDs, the algorithms and the expiry |

## Return value

The key.

## Complexity

Constant per user ID: two key generations and one signature per binding.

## Exceptions

`invalid_argument` when `o.expires_in` is not in the future (zero or negative), and for a user ID longer than
2^32 − 1 bytes, which no OpenPGP length says.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace std::chrono_literals;
using namespace sgcl;

int main() {
    auto key = crypto::openpgp::secret_key::generate({
        .user_ids = {"Ada <ada@example.org>"},
        .algorithms = crypto::openpgp::key_options::suite::curve448,
        .expires_in = 2 * 365 * 24h,
    });
    auto cert = key.public_certificate();
    println("v{} {} {}", cert.version(), cert.user_ids()[0], cert.expires().has_value());
}
```

Output:

```text
v6 Ada <ada@example.org> true
```

## See also

- [key_options](../openpgp-key_options.md): what is asked
- [to_armor](to_armor.md): the key kept
- [sgcl::crypto::openpgp::secret_key](README.md)
