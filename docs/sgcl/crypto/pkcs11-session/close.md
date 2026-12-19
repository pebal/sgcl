[sgcl](../../README.md) › [crypto](../README.md) › [pkcs11](../pkcs11.md) › [session](README.md)

# sgcl::crypto::pkcs11::session::close

```cpp
expected<void, error> close() const noexcept;
```

The session closed (C_CloseSession); every call of it and of its keys then answers `errc::unavailable`. A second
call does nothing. Without it the session is closed when its state is collected.

## Parameters

None.

## Return value

Nothing, or a [crypto::error](../error/README.md) of the module.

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
    if (auto done = session->close(); !done) println("{}", done.error().message());
    println("{}", session->random(1).error().code() == crypto::errc::unavailable);
}
```

Output:

```text
true
```

## See also

- [module::close](../pkcs11-module/close.md)
- [sgcl::crypto::pkcs11::session](README.md)
