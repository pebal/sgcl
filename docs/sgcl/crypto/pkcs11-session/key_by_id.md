[sgcl](../../README.md) › [crypto](../README.md) › [pkcs11](../pkcs11.md) › [session](README.md)

# sgcl::crypto::pkcs11::session::key_by_id

```cpp
expected<pkcs11::private_key, error> key_by_id(span<const byte> id) const;
```

The private key of the CKA_ID, as [key](key.md) finds one by its label. A function of its own rather than an
overload: a literal would be ambiguous between a label and an id.

## Parameters

| Parameter | Description |
|---|---|
| `id` | CKA_ID |

## Return value

The key, or a [crypto::error](../error/README.md) as [key](key.md)'s.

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
    auto made = session->generate(crypto::x509::key_kind::p256, {.label = "k", .id = {byte{0x01}, byte{0x02}}});
    auto key = session->key_by_id(made->id());
    println("{}", key->label());
}
```

Output:

```text
k
```

## See also

- [key](key.md)
- [sgcl::crypto::pkcs11::session](README.md)
