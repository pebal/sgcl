[sgcl](../README.md) › [crypto](README.md) › [pkcs11](pkcs11.md)

# sgcl::crypto::pkcs11::slot

```cpp
#include <sgcl/crypto/pkcs11.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::pkcs11 {
    struct slot {
        uint64_t id = 0;
        string description;
        string manufacturer;
        bool token_present = false;
        bool removable = false;
        bool hardware = false;
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

`sgcl::crypto::pkcs11::slot` is a slot of a module (a reader of cards, an HSM's partition) as
[module::slots](pkcs11-module/slots.md) lists it, from its CK_SLOT_INFO, the strings without their padding spaces.

## Member objects

| Member | Description |
|---|---|
| `id` | the slot's id, what [module::open](pkcs11-module/open.md) and [module::token](pkcs11-module/token.md) take |
| `description` | slotDescription |
| `manufacturer` | manufacturerID |
| `token_present` | a token is in the slot (CKF_TOKEN_PRESENT) |
| `removable` | the slot's token may be taken out (CKF_REMOVABLE_DEVICE) |
| `hardware` | a hardware slot (CKF_HW_SLOT), not a software one |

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
        println("{} {} {}", s.id, s.description, s.token_present);
    }
}
```

Output:

```text
0 test reader 1 true
1 test reader 2 false
```

## See also

- [module::slots](pkcs11-module/slots.md)
- [sgcl::crypto::pkcs11](pkcs11.md)
