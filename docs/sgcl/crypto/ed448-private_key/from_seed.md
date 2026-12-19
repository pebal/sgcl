[sgcl](../../README.md) › [crypto](../README.md) › [ed448](../ed448.md) › [private_key](README.md)

# sgcl::crypto::ed448::private_key::from_seed

```cpp
static expected<private_key, error> from_seed(span<const byte> seed) noexcept;
```

Makes the key of a seed of 57 bytes, RFC 8032's private key (§5.2.5): SHAKE256(seed, 114) gives the secret scalar,
its first 57 bytes with the two low bits cleared, the top bit of byte 55 set and byte 56 zero, and the prefix, the
other 57; the public key is the point the scalar gives. Any 57 bytes are a seed.

## Parameters

| Parameter | Description |
|---|---|
| `seed` | the 57 bytes of the seed |

## Return value

The key, or an [error](../error/README.md) `errc::invalid_key` when `seed` is not 57 bytes long.

## Complexity

Constant: one SHAKE256 and one fixed-base multiplication.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    // RFC 8032 §7.4's "Blank" seed and the public key it gives
    auto key = crypto::ed448::private_key::from_seed(encoding::hex::decode(
        "6c82a562cb808d10d632be89c8513ebf6c929f34ddfa8c9f63c9960ef6"
        "e348a3528c8a3fcc2f044e39a3fc5b94492f8f032e7549a20098f95b"));
    println("{}", encoding::hex::encode(key->public_key().bytes()));

    auto short_seed = crypto::ed448::private_key::from_seed(encoding::hex::decode("6c82a562"));
    println("{}", short_seed.error().message());
}
```

Output:

```text
5fd7449b59b461fd2ce787ec616ad46a1da1342485a70e1f8a0ea75d80e96778edf124769b46c7061bd6783df1e50f6cd1fa1abeafe8256180
an Ed448 seed is 57 bytes
```

## See also

- [seed](seed.md): the reverse
- [generate](generate.md): a new key
- [sgcl::crypto::ed448::private_key](README.md)
