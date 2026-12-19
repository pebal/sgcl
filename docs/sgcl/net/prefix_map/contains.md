[sgcl](../../README.md) › [net](../README.md) › [prefix_map](README.md)

# sgcl::net::prefix_map\<T\>::contains

```cpp
bool contains(const ip_address& a) const noexcept;
```

Whether a network of the map holds the address: [lookup](lookup.md) found something.

## Parameters

| Parameter | Description |
|---|---|
| `a` | the address |

## Return value

`true` when one does.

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
    net::prefix_map<int> m = {{net::ip_network("2001:db8::/32"), 1}};
    println("{} {}", m.contains(net::ip_address("2001:db8::7")), m.contains(net::ip_address("::1")));
}
```

Output:

```text
true false
```

## See also

- [lookup](lookup.md)
- [prefix_map](README.md)
