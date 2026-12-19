[sgcl](../../README.md) › [crypto](../README.md) › [kmac128](README.md)

# sgcl::crypto::kmac128::tag_size

```cpp
size_t tag_size() const noexcept;
```

The tag's length in bytes, given to the [constructor](kmac128.md); 0 for an object moved from.

## Parameters

None.

## Return value

The length, or 0.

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
    crypto::kmac256 mac(crypto::secret_text("key").as_span());
    println("{}", mac.tag_size());
    crypto::kmac256 taken = std::move(mac);
    println("{} {}", mac.tag_size(), taken.tag_size());
}
```

Output:

```text
64
0 64
```

## See also

- [value](value.md): a tag of this length
- [sgcl::crypto::kmac128](README.md)
