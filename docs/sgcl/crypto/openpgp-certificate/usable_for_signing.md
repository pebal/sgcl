[sgcl](../../README.md) › [crypto](../README.md) › [openpgp](../openpgp.md) › [certificate](README.md)

# sgcl::crypto::openpgp::certificate::usable_for_signing

```cpp
bool usable_for_signing(const time::datetime& at) const;
```

Returns whether signatures made at `at` by the certificate's keys can be valid: the primary key alive then, and the
primary or a subkey bound for signing, of an algorithm that signs, alive then.

## Parameters

| Parameter | Description |
|---|---|
| `at` | the time of the signatures asked about |

## Return value

Whether a signature of that time can verify.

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
    println("{}", key.public_certificate().usable_for_signing(time::now()));
}
```

Output:

```text
true
```

## See also

- [usable_for_encryption](usable_for_encryption.md): the same for messages
- [verify](../openpgp-verify.md): what a signature is checked against
- [sgcl::crypto::openpgp::certificate](README.md)
