[sgcl](../../README.md) › [crypto](../README.md) › [pkcs11](../pkcs11.md) › [session](README.md)

# sgcl::crypto::pkcs11::session::login

```cpp
expected<void, error> login(span<const byte> pin) const noexcept;                   // (1)
async::task<expected<void, error>> async_login(secret_bytes pin) const noexcept;    // (2)
```

The user logged in to the token (C_Login, CKU_USER), which every session of the token then is:

1. waiting for the token;
2. the same on the blocking pool, for a task: the PIN owned by the call.

A user already logged in is not an error. The PIN is read where it lies: the `bytes()` of a
[secret_text](../secret_text/README.md) of [read_password](../read_password.md) (for (2), its storage handed over by
[into_bytes](../secret_text/into_bytes.md)), a string.

## Parameters

| Parameter | Description |
|---|---|
| `pin` | the user's PIN, its bytes |

## Return value

Nothing, or a [crypto::error](../error/README.md): `errc::authentication` for a wrong PIN (CKR_PIN_INCORRECT),
`errc::unavailable` for a locked one (CKR_PIN_LOCKED), a token gone, a session closed.

## Complexity

Constant, and the token's own check.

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
    println("{}", session->login(crypto::secret_text("0000").as_span()).error().message());
    println("{}", session->login(crypto::secret_text("1234").as_span()).has_value());
}
```

Output:

```text
sgcl::crypto::pkcs11: C_Login: CKR_PIN_INCORRECT
true
```

## See also

- [logout](logout.md), [login_with_reader](login_with_reader.md)
- [sgcl::crypto::pkcs11::session](README.md)
