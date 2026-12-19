[sgcl](../../README.md) › [crypto](../README.md) › [pkcs11](../pkcs11.md) › [module](README.md)

# sgcl::crypto::pkcs11::module::close

```cpp
expected<void, error> close() const noexcept;
```

The module finalized (C_Finalize), once for its path in the process: after it, every session and key of it, and
every other handle of the same path, answers `errc::unavailable`. A second call does nothing. Without it the module
is finalized when the last module and session of its path are collected. A module that another part of the process
had initialized is not finalized here: its calls end, and C_Finalize is left to that part.

## Parameters

None.

## Return value

Nothing.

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
    if (auto done = hsm.close(); !done) println("{}", done.error().message());
    println("{}", session->login(crypto::secret_text("1234").as_span()).error().code() ==
                      crypto::errc::unavailable);
}
```

Output:

```text
true
```

## See also

- [load](load.md)
- [sgcl::crypto::pkcs11::module](README.md)
