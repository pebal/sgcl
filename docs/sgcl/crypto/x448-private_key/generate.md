[sgcl](../../README.md) › [crypto](../README.md) › [x448](../x448.md) › [private_key](README.md)

# sgcl::crypto::x448::private_key::generate

```cpp
static private_key generate() noexcept;
```

Makes a new key of 56 bytes from [random](../random/README.md), and computes its public key. OpenSSL's `genpkey
-algorithm X448`.

## Parameters

None.

## Return value

The key.

## Complexity

Constant: one fixed-base multiplication and one inversion.

## Exceptions

None. A system that gives no random bytes ends the program, with a line on stderr.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto key = crypto::x448::private_key::generate();
    println("{}", encoding::hex::encode(key.public_key().bytes()));
}
```

Sample output:

```text
151bde905c5c4cf3c6e17e93a63f563258ce7839b38713923cd9111403ddc81b4a3b72c738d7b2c4ba467bfde5248c645169321e500c691b
```

## See also

- [from_bytes](from_bytes.md): the key of 56 bytes
- [random](../random/README.md): where the bytes come from
- [sgcl::crypto::x448::private_key](README.md)
