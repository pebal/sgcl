[sgcl](../../README.md) › [crypto](../README.md) › [sealer](README.md)

# sgcl::crypto::operator== (sgcl::crypto::sealer)

```cpp
friend bool operator==(const sealer& a, const sealer& b) noexcept;
```

Whether `a` and `b` are handles of the same set, a copy of one another: the keys are not compared. Two sets of the
same keys made apart, by [from_key](from_key.md) of one key twice, are not equal by `==`, though each opens what the
other seals. `!=` is made from it by the compiler.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the sets compared |

## Return value

Whether they are the same set.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto keys = crypto::sealer::generate();
    crypto::sealer copy = keys;
    println("{} {}", copy == keys, keys.rotate() == keys);
}
```

Output:

```text
true false
```

## See also

- [(constructor)](sealer.md): the copy
- [sgcl::crypto::sealer](README.md)
