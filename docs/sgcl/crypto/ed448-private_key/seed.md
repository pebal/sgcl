[sgcl](../../README.md) › [crypto](../README.md) › [ed448](../ed448.md) › [private_key](README.md)

# sgcl::crypto::ed448::private_key::seed

```cpp
secret<57> seed() const;
```

Returns the seed, RFC 8032's private key and what [from_seed](from_seed.md) takes back. It comes as a
[secret\<57\>](../secret/README.md), move-only and zeroed when it goes.

## Parameters

None.

## Return value

The seed, 57 bytes.

## Complexity

Constant.

## Exceptions

`logic_error` when the key was moved from.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto key = crypto::ed448::private_key::generate();
    crypto::secret<57> seed = key.seed();

    auto restored = crypto::ed448::private_key::from_seed(seed);
    println("{} {}", seed.size, restored == key);
}
```

Output:

```text
57 true
```

## See also

- [from_seed](from_seed.md): the reverse
- [to_pkcs8_der](to_pkcs8_der.md): the seed in a PKCS #8
- [sgcl::crypto::ed448::private_key](README.md)
