[sgcl](../../README.md) › [crypto](../README.md) › [openpgp](../openpgp.md) › [certificate](README.md)

# sgcl::crypto::openpgp::operator== (sgcl::crypto::openpgp::certificate)

```cpp
friend bool operator==(const certificate& a, const certificate& b) noexcept;
```

Whether `a` and `b` are handles of the same certificate object, a copy of one another. Two certificates of the same
key read apart are not equal by `==`: their [fingerprints](fingerprint.md) are. `!=` is made from it by the compiler.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the certificates compared |

## Return value

Whether they are the same object.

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
    auto key = crypto::openpgp::secret_key::generate({.user_ids = {"Ada <ada@example.org>"}});
    auto cert = key.public_certificate();
    auto copy = cert;
    auto again = key.public_certificate();
    println("{} {} {}", copy == cert, again == cert, again.fingerprint() == cert.fingerprint());
}
```

Output:

```text
true false true
```

## See also

- [fingerprint](fingerprint.md): the key's name
- [sgcl::crypto::openpgp::certificate](README.md)
