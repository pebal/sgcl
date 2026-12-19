[sgcl](../../README.md) › [crypto](../README.md) › [pkcs11](../pkcs11.md) › [module](README.md)

# sgcl::crypto::pkcs11::module::module

```cpp
explicit module(const string& path);
```

The module of the library at `path`, as [load](load.md) loads it; a failure is thrown.

## Parameters

| Parameter | Description |
|---|---|
| `path` | the library's path |

## Complexity

Constant, and the module's own initialization.

## Exceptions

`std::bad_expected_access<crypto::error>` with [load](load.md)'s error.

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

- [load](load.md)
- [sgcl::crypto::pkcs11::module](README.md)
