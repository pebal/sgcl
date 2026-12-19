[sgcl](../../README.md) › [crypto](../README.md) › [cose](../cose.md) › [key](README.md)

# sgcl::crypto::cose::key::parse

```cpp
static expected<key, error> parse(span<const byte> bytes);
```

The key of a COSE_Key's CBOR: a map of kty (1), alg (3) and the key's parameters — EC2 (kty 2): crv (-1) 1, 2 or 3, x
(-2), y (-3); OKP (kty 1): crv 6 (Ed25519) or 7 (Ed448), x; RSA (kty 3): n (-1), e (-2). An alg, when there is one, must be the key's.

## Parameters

| Parameter | Description |
|---|---|
| `bytes` | the COSE_Key's CBOR |

## Return value

The key, or an [error](../error/README.md): [errc::malformed](../errc.md) for CBOR that is no COSE_Key,
[errc::unsupported](../errc.md) for a key type, a curve or an algorithm the module does not have,
[errc::invalid_key](../errc.md) for a point off its curve or an RSA key the module refuses.

## Complexity

Linear in the bytes.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    // RFC 9052 C.7.1's P-256 key, its kid left out
    auto bytes = encoding::hex::decode(
        "a5010203262001215820bac5b11cad8f99f9c72b05cf4b9e26d244dc189f745228255a219a86d6a09eff"
        "22582020138bf82dc1b6d562be0fa54ab7804a3a64b6d72ccfed6b6fb6ed28bbfc117e").value();
    auto key = crypto::cose::key::parse(bytes);
    println("{}", key->alg() == crypto::cose::algorithm::es256);
    auto broken = crypto::cose::key::parse(encoding::hex::decode("a10104").value());
    println("{}", broken.error().message());
}
```

Output:

```text
true
cose: a key type the module does not have
```

## See also

- [to_bytes](to_bytes.md): the other way
- [from_cbor](from_cbor.md): of a CBOR item
- [sgcl::crypto::cose::key](README.md)
