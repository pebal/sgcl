[sgcl](../../README.md) › [crypto](../README.md) › [pkcs11](../pkcs11.md) › [session](README.md)

# sgcl::crypto::pkcs11::session::objects

```cpp
expected<vector<object>, error> objects() const;                     // (1)
expected<vector<object>, error> objects(object_class kind) const;    // (2)
```

The objects the session sees ([object](../pkcs11-object.md): class, label, id, a key's kind): private ones only once
logged in.

1. every object;
2. those of the class.

## Parameters

| Parameter | Description |
|---|---|
| `kind` | (2) the class ([object_class](../pkcs11-object_class.md)) |

## Return value

The objects, or a [crypto::error](../error/README.md): `errc::unavailable` for a token gone.

## Complexity

Linear in the number of objects (at most 65 536), a few calls into the module each.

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
    session->generate(crypto::x509::key_kind::rsa, {.label = "r", .bits = 2048});
    println("{}", session->objects()->size());
    println("{}", session->objects(crypto::pkcs11::object_class::public_key)->size());
}
```

Output:

```text
2
1
```

## See also

- [key](key.md), [destroy](destroy.md)
- [sgcl::crypto::pkcs11::session](README.md)
