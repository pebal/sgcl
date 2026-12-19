[sgcl](../../README.md) › [crypto](../README.md) › [kmac128](README.md)

# sgcl::crypto::kmac128::clone

```cpp
kmac128 clone() const noexcept;
```

A second MAC under the same key, of the same tag's length, at the same point of its message: a branch, asked for by
name. The two go on, and are zeroed, each on its own.

## Parameters

None.

## Return value

A MAC with the states of this one.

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
    crypto::kmac128 mac(crypto::secret_text("key").as_span());
    mac.update("common prefix, ");
    crypto::kmac128 other = mac.clone();
    other.update("another ending");
    println("{}",
            other.value() == crypto::kmac128::of(string("common prefix, another ending").as_span(),
                                                 crypto::secret_text("key").as_span()));
}
```

Output:

```text
true
```

## See also

- [(constructor)](kmac128.md): a MAC under a key
- [sgcl::crypto::kmac128](README.md)
