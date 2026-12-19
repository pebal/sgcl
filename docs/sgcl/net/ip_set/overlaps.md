[sgcl](../../README.md) › [net](../README.md) › [ip_set](README.md)

# sgcl::net::ip_set::overlaps

```cpp
bool overlaps(const ip_network& n) const noexcept;
```

Whether an address of the network `n` is in the set: `n` within a network held, or holding one.

## Parameters

| Parameter | Description |
|---|---|
| `n` | the network |

## Return value

`true` when one is; `false` otherwise, and for the empty network.

## Complexity

In 32 or 128 steps at most.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::ip_set s("192.0.2.0/24");
    println("{} {} {}", s.overlaps(net::ip_network("192.0.0.0/16")), s.overlaps(net::ip_network("192.0.2.128/25")),
            s.overlaps(net::ip_network("198.51.100.0/24")));
}
```

Output:

```text
true true false
```

## See also

- [contains](contains.md)
- [ip_set](README.md)
