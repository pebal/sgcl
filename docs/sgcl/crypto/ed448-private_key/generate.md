[sgcl](../../README.md) › [crypto](../README.md) › [ed448](../ed448.md) › [private_key](README.md)

# sgcl::crypto::ed448::private_key::generate

```cpp
static private_key generate() noexcept;
```

Makes a new key of a seed of 57 bytes from [random](../random/README.md), and computes its scalar, its prefix and its
public key. The values the seed gives on the way are zeroed before the call returns. OpenSSL's `genpkey -algorithm
ED448`.

## Parameters

None.

## Return value

The key.

## Complexity

Constant: one SHAKE256 and one fixed-base multiplication.

## Exceptions

None. A system that gives no random bytes ends the program, with a line on stderr.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto key = crypto::ed448::private_key::generate();
    println("{}", encoding::hex::encode(key.public_key().bytes()));
}
```

Sample output:

```text
402b5dc3a443ed70d5da4eaa30686454c1de1489ef066800e4982afb8c301d2cd5610ed03861f3e119c739bfb754012114e242ed1939ef0900
```

## See also

- [from_seed](from_seed.md): the key of a seed
- [random](../random/README.md): where the seed comes from
- [sgcl::crypto::ed448::private_key](README.md)
