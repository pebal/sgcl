[sgcl](../../README.md) › [crypto](../README.md) › [kmac128](README.md)

# sgcl::crypto::kmac128::reset

```cpp
void reset() noexcept;
```

Drops the message and keeps the key, the tag's length and the customization: the MAC as the constructor made it, for
the next message without absorbing the key again.

## Parameters

None.

## Return value

None.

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
    mac.update("a message of yesterday");
    mac.reset();
    mac.update("abc");
    println("{}", mac.value() == crypto::kmac128::of(string("abc").as_span(),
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
