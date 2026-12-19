[sgcl](../../README.md) › [crypto](../README.md) › [kmac128](README.md)

# sgcl::crypto::kmac128::verify

```cpp
[[nodiscard]] bool verify(span<const byte> tag) const noexcept;
```

Checks whether `tag` is the tag of the message so far, compared in constant time: what a received tag is checked
with, never `==`. A tag of another length than [tag_size](tag_size.md) is false: KMAC binds the length into the tag.
The MAC goes on.

## Parameters

| Parameter | Description |
|---|---|
| `tag` | the tag received |

## Return value

`true` when `tag` is the tag of the message, `false` otherwise.

## Complexity

Linear in the tag's length, in a time that depends on it alone.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    crypto::kmac128 mac(crypto::secret_text("key").as_span(), 32);
    mac.update("message");
    auto tag = mac.value();
    println("{}", mac.verify(tag));
    // another length
    println("{}", mac.verify(crypto::kmac128::of(string("message").as_span(),
                                                 crypto::secret_text("key").as_span(), 16)));
    tag[0] ^= byte(1);
    println("{}", mac.verify(tag));
}
```

Output:

```text
true
false
false
```

## See also

- [value](value.md): the tag itself
- [constant_time](../constant_time/README.md): the comparison
- [sgcl::crypto::kmac128](README.md)
