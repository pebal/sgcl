[sgcl](../../README.md) › [crypto](../README.md) › [pkcs11](../pkcs11.md) › [module](README.md)

# sgcl::crypto::pkcs11::module::version

```cpp
pair<int, int> version() const noexcept;
```

The version of Cryptoki the module implements, cryptokiVersion of its CK_INFO: `{2, 40}`, `{3, 0}`.

## Parameters

None.

## Return value

The major and minor version; `{0, 0}` for a module closed.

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
    auto [major, minor] = hsm.version();
    println("{}.{}", major, minor);
}
```

Output:

```text
2.40
```

## See also

- [description](description.md)
- [sgcl::crypto::pkcs11::module](README.md)
