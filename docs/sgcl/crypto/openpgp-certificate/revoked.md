[sgcl](../../README.md) › [crypto](../README.md) › [openpgp](../openpgp.md) › [certificate](README.md)

# sgcl::crypto::openpgp::certificate::revoked

```cpp
bool revoked() const noexcept;
```

Returns whether the primary key carries a key revocation signature that verified: a hard revocation (compromised, or
no reason) makes every signature of the key invalid, a soft one (superseded, retired) those made after it.

## Parameters

None.

## Return value

`true` when the key is revoked.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto key = crypto::openpgp::secret_key::generate({.user_ids = {"Ada <ada@example.org>"}});
    println("{}", key.public_certificate().revoked());
}
```

Output:

```text
false
```

## See also

- [usable_for_encryption](usable_for_encryption.md): what a revoked key cannot take
- [sgcl::crypto::openpgp::certificate](README.md)
