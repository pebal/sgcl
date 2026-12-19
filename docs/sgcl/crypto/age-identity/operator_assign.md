[sgcl](../../README.md) › [crypto](../README.md) › [age](../age.md) › [identity](README.md)

# sgcl::crypto::age::identity::operator=

```cpp
identity& operator=(identity&& other) noexcept;    // (1)
identity& operator=(const identity&) = delete;     // (2)
```

1. Takes the key of `other` over, the key this identity held zeroed.
2. A copy is [clone](clone.md).

## Parameters

| Parameter | Description |
|---|---|
| `other` | the identity whose key is taken over |

## Return value

`*this`.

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
    auto id = crypto::age::identity::generate();
    auto other = crypto::age::identity::generate();
    auto r = other.to_recipient();
    id = std::move(other);
    println("{}", id.to_recipient() == r);
}
```

Output:

```text
true
```

## See also

- [clone](clone.md): a copy, made on purpose
- [sgcl::crypto::age::identity](README.md)
