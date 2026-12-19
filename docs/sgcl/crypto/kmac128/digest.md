[sgcl](../../README.md) › [crypto](../README.md) › [kmac128](README.md)

# sgcl::crypto::kmac128::digest

```cpp
vector<byte> digest() const;
```

The tag of the message so far, the same bytes as [value](value.md), under the name every hasher has.

## Parameters

None.

## Return value

The tag.

## Complexity

Linear in the tag's length.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    crypto::kmac128 mac(crypto::secret_text("key").as_span());
    mac.update("abc");
    println("{} {}", mac.digest() == mac.value(), mac.digest().size());
}
```

Output:

```text
true 32
```

## See also

- [value](value.md): the same bytes
- [sgcl::crypto::kmac128](README.md)
