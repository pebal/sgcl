[sgcl](../../README.md) › [crypto](../README.md) › [kmac128](README.md)

# sgcl::crypto::kmac128::operator=

```cpp
kmac128& operator=(kmac128&& other) noexcept;    // (1)
kmac128& operator=(const kmac128&) = delete;     // (2)
```

1. Takes the states and the tag's length of `other` over, written over what this object held; `other` is zeroed. An
   assignment of an object to itself does nothing.
2. A copy is [clone](clone.md).

## Parameters

| Parameter | Description |
|---|---|
| `other` | the MAC whose states are taken over |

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
    crypto::kmac128 mac(crypto::secret_text("first key").as_span());
    crypto::kmac128 next(crypto::secret_text("second key").as_span(), 16);
    mac = std::move(next);
    println("{} {}", mac.tag_size(), next.tag_size());
}
```

Output:

```text
16 0
```

## See also

- [(constructor)](kmac128.md): a MAC under a key
- [sgcl::crypto::kmac128](README.md)
