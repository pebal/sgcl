[sgcl](../../README.md) › [crypto](../README.md) › [cose](../cose.md) › [key](README.md)

# sgcl::crypto::cose::key::alg

```cpp
algorithm alg() const noexcept;
```

The algorithm the key signs with: its curve's ESxxx for EC2, EdDSA for Ed25519 and Ed448, RS256 or PS256 for RSA.

## Parameters

None.

## Return value

The algorithm.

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
    auto signer = crypto::p256::private_key::generate();
    crypto::cose::key key(signer.public_key());
    println("{}", int32_t(key.alg()));
}
```

Output:

```text
-7
```

## See also

- [cose::algorithm](../cose-algorithm.md): the algorithms
- [sgcl::crypto::cose::key](README.md)
