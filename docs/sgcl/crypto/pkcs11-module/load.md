[sgcl](../../README.md) › [crypto](../README.md) › [pkcs11](../pkcs11.md) › [module](README.md)

# sgcl::crypto::pkcs11::module::load

```cpp
static expected<module, error> load(const string& path) noexcept;
```

The module of the library at `path`, loaded (the dynamic loader) and initialized: its C_GetFunctionList called, then
C_Initialize with the operating system's locking (CKF_OS_LOCKING_OK). A second load of a path already initialized
in the process shares that initialization while a module or a session of the path holds it and it is not closed;
otherwise the load waits until the old initialization's finalization (C_Finalize) has ended, then initializes again.

## Parameters

| Parameter | Description |
|---|---|
| `path` | the library's path: `/usr/local/lib/softhsm/libsofthsm2.so`, `/usr/lib/x86_64-linux-gnu/opensc-pkcs11.so` |

## Return value

The module, or a [crypto::error](../error/README.md): `errc::unavailable` with the loader's text for a path that is
not a library, for a library without C_GetFunctionList, and for a C_Initialize that fails (the CKR named).

## Complexity

Logarithmic in the number of paths loaded in the process, and the module's own initialization.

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
    auto m = crypto::pkcs11::module::load("/no/such/module.so");
    println("{}", m.has_value());
    println("{}", hsm.description());
}
```

Output:

```text
false
sgcl test token
```

## See also

- [module](pkcs11-module.md)
- [sgcl::crypto::pkcs11::module](README.md)
