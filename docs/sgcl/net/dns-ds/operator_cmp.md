[sgcl](../../README.md) › [net](../README.md) › [dns](../dns/README.md) › [ds](README.md)

# sgcl::net::dns::ds::operator==, operator!=

```cpp
friend bool operator==(const ds&, const ds&) noexcept = default;
```

Whether two DS are the same: every field equal. `!=` is its negation.

## Parameters

| Parameter | Description |
|---|---|
| (the two DS) | the DS compared |

## Return value

`true` when every field is equal.

## Complexity

Linear in the size of the digests.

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
    net::dns::ds sha256 = net::dns::ds::of("example.test.", key);
    println("{}", sha256 == net::dns::ds::of("example.test.", key, 4));
}
```

Output:

```text
false
```

## See also

- [of](of.md)
- [ds](README.md)
