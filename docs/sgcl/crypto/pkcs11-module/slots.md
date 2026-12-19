[sgcl](../../README.md) › [crypto](../README.md) › [pkcs11](../pkcs11.md) › [module](README.md)

# sgcl::crypto::pkcs11::module::slots

```cpp
expected<vector<pkcs11::slot>, error> slots(bool with_token = true) const;
```

The module's [slots](../pkcs11-slot.md): those with a token in them, or all (`with_token` false), each described by
its CK_SLOT_INFO.

## Parameters

| Parameter | Description |
|---|---|
| `with_token` | only the slots that hold a token (CKF_TOKEN_PRESENT) |

## Return value

The slots, or a [crypto::error](../error/README.md): `errc::unavailable` for a module closed or a call that fails.

## Complexity

Linear in the number of slots (at most 65 536).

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
    auto all = hsm.slots(false);
    for (const auto& s : *all) {
        println("{} {}", s.description, s.token_present);
    }
}
```

Output:

```text
test reader 1 true
test reader 2 false
```

## See also

- [token](token.md), [open](open.md)
- [sgcl::crypto::pkcs11::module](README.md)
