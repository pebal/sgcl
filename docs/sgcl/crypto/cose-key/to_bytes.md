[sgcl](../../README.md) › [crypto](../README.md) › [cose](../cose.md) › [key](README.md)

# sgcl::crypto::cose::key::to_bytes

```cpp
vector<byte> to_bytes() const;
```

The COSE_Key's CBOR, deterministic (RFC 8949 §4.2.1: the keys in their order, the shortest forms): kty, alg and the key's
parameters. What [parse](parse.md) reads back, and what a relying party stores of a credential.

## Parameters

None.

## Return value

The bytes.

## Complexity

Linear in the key's size.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto key = crypto::cose::key::parse(encoding::hex::decode(
        "a5010203262001215820bac5b11cad8f99f9c72b05cf4b9e26d244dc189f745228255a219a86d6a09eff"
        "22582020138bf82dc1b6d562be0fa54ab7804a3a64b6d72ccfed6b6fb6ed28bbfc117e").value());
    println(encoding::hex::encode(key->to_bytes()));
}
```

Output:

```text
a5010203262001215820bac5b11cad8f99f9c72b05cf4b9e26d244dc189f745228255a219a86d6a09eff22582020138bf82dc1b6d562be0fa54ab7804a3a64b6d72ccfed6b6fb6ed28bbfc117e
```

## See also

- [parse](parse.md): the other way
- [sgcl::crypto::cose::key](README.md)
