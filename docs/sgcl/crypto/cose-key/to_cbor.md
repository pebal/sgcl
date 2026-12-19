[sgcl](../../README.md) › [crypto](../README.md) › [cose](../cose.md) › [key](README.md)

# sgcl::crypto::cose::key::to_cbor

```cpp
encoding::cbor to_cbor() const;
```

The COSE_Key as a CBOR item: to put in a larger structure.

## Parameters

None.

## Return value

The map.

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
    auto signer = crypto::p256::private_key::generate();
    crypto::cose::key key(signer.public_key());
    println("{}", key.to_cbor()[encoding::cbor(1)].as_int());
}
```

Output:

```text
2
```

## See also

- [to_bytes](to_bytes.md): its bytes
- [sgcl::crypto::cose::key](README.md)
