[sgcl](../../README.md) › [crypto](../README.md) › [sealer](README.md)

# sgcl::crypto::sealer::generate

```cpp
static sealer generate();
```

Makes a set of one new key of 32 bytes from [random](../random/README.md), its primary, made now. A program that keeps
its data between runs keeps the set too: [from_keyring](from_keyring.md) makes one and stores it in one call, and
[export_keys](export_keys.md) seals it under a wrapping key.

## Parameters

None.

## Return value

The set.

## Complexity

Constant: three HKDF derivations and one HMAC for the id.

## Exceptions

None. A system that gives no random bytes ends the program, with a line on stderr.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto keys = crypto::sealer::generate();
    println("{} {}", keys.keys().size(), keys.keys()[0].primary);
}
```

Output:

```text
1 true
```

## See also

- [from_key](from_key.md): a set of a key the program has
- [from_keyring](from_keyring.md): a set kept by the system
- [sgcl::crypto::sealer](README.md)
