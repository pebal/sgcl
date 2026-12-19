[sgcl](../../README.md) › [crypto](../README.md) › [pkcs11](../pkcs11.md) › [session](README.md)

# sgcl::crypto::pkcs11::session::logout

```cpp
expected<void, error> logout() const noexcept;
```

The user logged out of the token (C_Logout): its private objects hidden again from every session. A user not logged
in is not an error.

## Parameters

None.

## Return value

Nothing, or a [crypto::error](../error/README.md): `errc::unavailable` for a token gone.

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
    session->login(crypto::secret_text("1234").as_span());
    session->generate(crypto::x509::key_kind::p256, {.label = "hidden"});
    session->logout();
    println("{}", session->objects(crypto::pkcs11::object_class::private_key)->size());
}
```

Output:

```text
0
```

## See also

- [login](login.md)
- [sgcl::crypto::pkcs11::session](README.md)
