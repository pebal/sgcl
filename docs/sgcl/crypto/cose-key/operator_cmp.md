[sgcl](../../README.md) › [crypto](../README.md) › [cose](../cose.md) › [key](README.md)

# sgcl::crypto::cose::operator==, operator!= (sgcl::crypto::cose::key)

```cpp
friend bool operator==(const key& a, const key& b);
```

Whether `a` and `b` are the same key with the same algorithm: their COSE_Keys' bytes compared.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the keys |

## Return value

`true` when they are the same.

## Complexity

Linear in the keys' sizes.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto signer = crypto::p256::private_key::generate();
    crypto::cose::key key(signer.public_key());
    crypto::cose::key other(crypto::p256::private_key::generate().public_key());
    println("{} {}", key == crypto::cose::key(signer.public_key()), key == other);
}
```

Output:

```text
true false
```

## See also

- [sgcl::crypto::cose::key](README.md)
