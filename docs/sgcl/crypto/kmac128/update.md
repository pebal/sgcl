[sgcl](../../README.md) › [crypto](../README.md) › [kmac128](README.md)

# sgcl::crypto::kmac128::update

```cpp
void update(span<const byte> data) noexcept;
```

Takes the bytes of `data` into the message, after everything taken before: a message fed in pieces of any length has
the tag of the whole. The text forms are the mixin's ([hash::mixin::hasher](../../hash/mixin/hasher/README.md)).

## Parameters

| Parameter | Description |
|---|---|
| `data` | the bytes of the message |

## Return value

None.

## Complexity

Linear in `data.size()`.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    crypto::kmac128 mac(crypto::secret_text("key").as_span());
    mac.update("The quick brown fox ");
    mac.update("jumps over the lazy dog");
    println("{}",
            mac.value() ==
                crypto::kmac128::of(string("The quick brown fox jumps over the lazy dog").as_span(),
                                    crypto::secret_text("key").as_span()));
}
```

Output:

```text
true
```

## See also

- [value](value.md): the tag
- [sgcl::crypto::kmac128](README.md)
