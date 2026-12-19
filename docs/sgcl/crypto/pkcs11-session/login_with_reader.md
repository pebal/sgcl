[sgcl](../../README.md) › [crypto](../README.md) › [pkcs11](../pkcs11.md) › [session](README.md)

# sgcl::crypto::pkcs11::session::login_with_reader

```cpp
expected<void, error> login_with_reader() const noexcept;
```

The user logged in by the PIN entered on the reader's own pad (C_Login with no PIN), for a token whose
[token_info](../pkcs11-token_info.md)`::protected_authentication_path` is set. The call waits for the user.

## Parameters

None.

## Return value

Nothing, or a [crypto::error](../error/README.md) as [login](login.md)'s: `errc::unavailable` for a token without a
pad (CKR_ARGUMENTS_BAD).

## Complexity

Constant, and the user's entry.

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
    println("{}", hsm.token(0)->protected_authentication_path);
    println("{}", session->login_with_reader().has_value());
}
```

Output:

```text
false
false
```

## See also

- [login](login.md)
- [sgcl::crypto::pkcs11::session](README.md)
