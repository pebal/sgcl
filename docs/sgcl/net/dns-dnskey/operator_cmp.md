[sgcl](../../README.md) › [net](../README.md) › [dns](../dns/README.md) › [dnskey](README.md)

# sgcl::net::dns::dnskey::operator==, operator!=

```cpp
friend bool operator==(const dnskey&, const dnskey&) noexcept = default;
```

Whether two keys are the same: every field equal. `!=` is its negation.

## Parameters

| Parameter | Description |
|---|---|
| (the two keys) | the keys compared |

## Return value

`true` when every field is equal.

## Complexity

Linear in the size of the keys.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::dns::dnskey key = {.flags = 257, .algorithm = 15,
                            .public_key = encoding::base64::standard.decode(
                                "L7zfwbU4KsKHIQBjFMkRuyUuRx38esRnfVbwAttnJfk=").value()};
    net::dns::dnskey revoked = key;
    revoked.flags |= 128;
    println("{} {}", key == key, key == revoked);
}
```

Output:

```text
true false
```

## See also

- [key_tag](key_tag.md): a revoked key has another tag
- [dnskey](README.md)
