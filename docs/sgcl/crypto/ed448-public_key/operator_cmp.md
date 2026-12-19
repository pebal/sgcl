[sgcl](../../README.md) › [crypto](../README.md) › [ed448](../ed448.md) › [public_key](README.md)

# sgcl::crypto::ed448::operator== (sgcl::crypto::ed448::public_key)

```cpp
friend bool operator==(const public_key& a, const public_key& b) noexcept;
```

Compares the bytes of two keys. A public key is not a secret, so the comparison is an ordinary one, which may stop at
the first byte that differs; and since a key is only ever a canonical encoding, equal points are equal bytes. `!=` is
made from it by the compiler.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the keys compared |

## Return value

Whether the keys are the same 57 bytes.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    // RFC 8032 §7.4's "Blank" key: computed from the seed, and read from the SubjectPublicKeyInfo
    auto key = crypto::ed448::private_key::from_seed(encoding::hex::decode(
        "6c82a562cb808d10d632be89c8513ebf6c929f34ddfa8c9f63c9960ef6"
        "e348a3528c8a3fcc2f044e39a3fc5b94492f8f032e7549a20098f95b"));
    auto read = crypto::ed448::public_key::from_pkix_der(key->public_key().to_pkix_der());
    println("{}", read.value() == key->public_key());
}
```

Output:

```text
true
```

## See also

- [bytes](bytes.md): the bytes compared
- [sgcl::crypto::ed448::public_key](README.md)
