[sgcl](../../README.md) › [crypto](../README.md) › [pkcs11](../pkcs11.md) › [session](README.md)

# sgcl::crypto::pkcs11::session::destroy

```cpp
expected<void, error> destroy(const object& o) const;
```

The objects of `o`'s class, label and id destroyed (C_DestroyObject).

## Parameters

| Parameter | Description |
|---|---|
| `o` | the object, as [objects](objects.md) lists it |

## Return value

Nothing, or a [crypto::error](../error/README.md): `errc::not_found` for no such object, `errc::unavailable` for a
token that refuses.

## Complexity

Linear in the number of the token's objects.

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
    session->generate(crypto::x509::key_kind::p256, {.label = "old"});
    auto all = session->objects();
    for (const auto& o : *all) {
        session->destroy(o);
    }
    println("{}", session->objects()->size());
}
```

Output:

```text
0
```

## See also

- [objects](objects.md)
- [sgcl::crypto::pkcs11::session](README.md)
