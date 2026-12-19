[sgcl](../README.md) › [crypto](README.md) › [pkcs11](pkcs11.md)

# sgcl::crypto::pkcs11::token_info

```cpp
#include <sgcl/crypto/pkcs11.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::pkcs11 {
    struct token_info {
        string label;
        string manufacturer;
        string model;
        string serial_number;
        bool login_required = false;
        bool user_pin_initialized = false;
        bool protected_authentication_path = false;
        bool write_protected = false;
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

`sgcl::crypto::pkcs11::token_info` is what a token says of itself, its CK_TOKEN_INFO as
[module::token](pkcs11-module/token.md) reads it, the strings without their padding spaces.

## Member objects

| Member | Description |
|---|---|
| `label` | the token's label, what [module::open](pkcs11-module/open.md) takes by name |
| `manufacturer` | manufacturerID |
| `model` | the model |
| `serial_number` | serialNumber |
| `login_required` | its private objects need a login (CKF_LOGIN_REQUIRED) |
| `user_pin_initialized` | a user PIN is set (CKF_USER_PIN_INITIALIZED) |
| `protected_authentication_path` | the PIN is entered on the reader's own pad: [session::login_with_reader](pkcs11-session/login_with_reader.md) |
| `write_protected` | the token takes no new object (CKF_WRITE_PROTECTED) |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    crypto::pkcs11::module hsm("/usr/local/lib/softhsm/libsofthsm2.so");
    auto session = hsm.open("signing", true);
    auto t = hsm.token(0);
    println("{} {} {}", t->label, t->model, t->login_required);
}
```

Output:

```text
signing test token true
```

## See also

- [module::token](pkcs11-module/token.md)
- [sgcl::crypto::pkcs11](pkcs11.md)
