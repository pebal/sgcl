[sgcl](../../README.md) › [crypto](../README.md) › [pkcs11](../pkcs11.md) › [session](README.md)

# sgcl::crypto::pkcs11::session::random

```cpp
expected<secret_bytes, error> random(size_t n) const;
```

`n` random bytes of the token's generator (C_GenerateRandom), into plain memory.

## Parameters

| Parameter | Description |
|---|---|
| `n` | how many |

## Return value

The bytes, in a [secret_bytes](../secret_bytes/README.md), or a [crypto::error](../error/README.md):
`errc::unavailable` for a token without a generator or gone.

## Complexity

Linear in `n`.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    crypto::pkcs11::module hsm("/usr/local/lib/softhsm/libsofthsm2.so");
    auto session = hsm.open("signing", true);
    println("{}", session->random(32)->size());
}
```

Output:

```text
32
```

## See also

- [random](../random/README.md)
- [sgcl::crypto::pkcs11::session](README.md)
