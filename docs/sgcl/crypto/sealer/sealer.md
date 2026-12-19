[sgcl](../../README.md) › [crypto](../README.md) › [sealer](README.md)

# sgcl::crypto::sealer::sealer

```cpp
sealer() = delete;                       // (1)
sealer(const sealer& other) noexcept;    // (2), implicitly declared
```

1. There is no empty set: a set is made with its keys, by [generate](generate.md), [from_key](from_key.md),
   [from_keys](from_keys.md), [import_keys](import_keys.md) or [from_keyring](from_keyring.md).
2. A copy of the handle: the two share the set's keys, which are not copied. The set is immutable, so a copy is never
   changed by what is done with the other; [rotate](rotate.md) and [retire](retire.md) give new sets.

## Parameters

| Parameter | Description |
|---|---|
| `other` | the set shared |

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
    crypto::sealer shared = keys;
    println("{}", shared == keys);
    println("{}",
            string(
                shared.open(keys.seal(string("hello").as_span(), "greeting"), "greeting").value()));
}
```

Output:

```text
true
hello
```

## See also

- [generate](generate.md): a new set
- [operator==](operator_cmp.md): the same set
- [sgcl::crypto::sealer](README.md)
