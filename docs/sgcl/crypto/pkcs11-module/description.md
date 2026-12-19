[sgcl](../../README.md) › [crypto](../README.md) › [pkcs11](../pkcs11.md) › [module](README.md)

# sgcl::crypto::pkcs11::module::description

```cpp
string description() const;
```

The library's description, libraryDescription of its CK_INFO, without the padding spaces.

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
    println("{}", hsm.description());
}
```

Output:

```text
sgcl test token
```

## See also

- [manufacturer](manufacturer.md), [version](version.md)
- [sgcl::crypto::pkcs11::module](README.md)
