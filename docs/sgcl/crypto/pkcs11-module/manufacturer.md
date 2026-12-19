[sgcl](../../README.md) › [crypto](../README.md) › [pkcs11](../pkcs11.md) › [module](README.md)

# sgcl::crypto::pkcs11::module::manufacturer

```cpp
string manufacturer() const;
```

The library's manufacturer, manufacturerID of its CK_INFO, without the padding spaces.

## Parameters

None.

## Return value

The text; empty for a module closed or a C_GetInfo that fails.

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
    println("{}", hsm.manufacturer());
}
```

Output:

```text
sgcl tests
```

## See also

- [description](description.md)
- [sgcl::crypto::pkcs11::module](README.md)
