[sgcl](../../README.md) › [crypto](../README.md) › [cose](../cose.md) › [key](README.md)

# sgcl::crypto::cose::key::from_cbor

```cpp
static expected<key, error> from_cbor(const encoding::cbor& c);
```

The key of a COSE_Key already read as a CBOR item: a key inside a larger structure (a COSE header, a CWT's cnf claim).

## Parameters

| Parameter | Description |
|---|---|
| `c` | the COSE_Key's map |

## Return value

The key, or an [error](../error/README.md) as [parse](parse.md) gives one.

## Complexity

Linear in the item.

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
    auto again = crypto::cose::key::from_cbor(key.to_cbor());
    println("{}", again.value() == key);
}
```

Output:

```text
true
```

## See also

- [parse](parse.md): of the bytes
- [sgcl::crypto::cose::key](README.md)
