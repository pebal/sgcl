[sgcl](../../README.md) › [crypto](../README.md) › [jose](../jose.md) › [jwk_set](README.md)

# sgcl::crypto::jose::jwk_set::keys

```cpp
slice<const jwk> keys() const noexcept;
```

A copy of the keys, in the order of the set: the set is a value that may grow or go while the copy is kept.

## Parameters

None.

## Return value

The keys, a [slice](../../core/slice/README.md) of a buffer of their own, made at the call: they live as long as any slice
of them, after the set is changed or gone. Each key is a handle, so a key of the copy is the set's own key:
[close](close.md) closes it too.

## Complexity

Linear in the size: one buffer and a copy of each key's handle a call.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    crypto::jose::jwk_set set{crypto::jose::jwk::generate(crypto::jose::algorithm::eddsa, {.kid = "a"}),
                              crypto::jose::jwk::generate(crypto::jose::algorithm::es256, {.kid = "b"})};
    for (const auto& k : set.keys()) {
        println("{} {}", k.kid(), k.crv());
    }
}
```

Output:

```text
a Ed25519
b P-256
```

## See also

- [operator[]](operator_at.md)
- [sgcl::crypto::jose::jwk_set](README.md)
