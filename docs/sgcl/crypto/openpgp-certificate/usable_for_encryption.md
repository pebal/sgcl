[sgcl](../../README.md) › [crypto](../README.md) › [openpgp](../openpgp.md) › [certificate](README.md)

# sgcl::crypto::openpgp::certificate::usable_for_encryption

```cpp
bool usable_for_encryption(const time::datetime& at) const;
```

Returns whether a message can be encrypted to the certificate at `at`: a v6 certificate, its primary key neither
revoked nor expired, with an X25519 or X448 subkey bound for encryption that is neither revoked nor expired.
[encrypt](../openpgp-encrypt.md) refuses a certificate that is not, with `errc::invalid_key`; a v4 certificate is read
to verify, and its messages are decrypted, but nothing is encrypted to it.

## Parameters

| Parameter | Description |
|---|---|
| `at` | the time asked about, usually [time::now](../../time/now.md) |

## Return value

Whether the certificate takes a message at that time.

## Complexity

Linear in the subkeys.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/time.h>

using namespace sgcl;

int main() {
    auto key = crypto::openpgp::secret_key::generate({.user_ids = {"Ada <ada@example.org>"}});
    auto cert = key.public_certificate();
    println("{}", cert.usable_for_encryption(time::now()));
    println("{}", cert.usable_for_encryption(cert.created() - std::chrono::hours(1)));
}
```

Output:

```text
true
false
```

## See also

- [usable_for_signing](usable_for_signing.md): the same for signatures
- [encrypt](../openpgp-encrypt.md): what asks it
- [sgcl::crypto::openpgp::certificate](README.md)
