[sgcl](../../README.md) › [crypto](../README.md) › [pkcs11](../pkcs11.md) › [module](README.md)

# sgcl::crypto::pkcs11::module::token

```cpp
expected<token_info, error> token(uint64_t slot) const;
```

The token of a slot as it describes itself ([token_info](../pkcs11-token_info.md)): its label, model, serial number
and flags.

## Parameters

| Parameter | Description |
|---|---|
| `slot` | the slot's id ([slot](../pkcs11-slot.md)`::id`) |

## Return value

The token's description, or a [crypto::error](../error/README.md): `errc::unavailable` for a slot without a token
(CKR_TOKEN_NOT_PRESENT), a slot that is not one, a module closed.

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
    crypto::pkcs11::module hsm("/usr/local/lib/softhsm/libsofthsm2.so");
    auto session = hsm.open("signing", true);
    auto t = hsm.token(0);
    println("{} {}", t->label, t->serial_number);
    println("{}", hsm.token(1).has_value());
}
```

Output:

```text
signing 0001
false
```

## See also

- [slots](slots.md)
- [sgcl::crypto::pkcs11::module](README.md)
