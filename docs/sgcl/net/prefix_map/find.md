[sgcl](../../README.md) › [net](../README.md) › [prefix_map](README.md)

# sgcl::net::prefix_map\<T\>::find

```cpp
const T* find(const ip_network& n) const noexcept;    // (1)
T* find(const ip_network& n) noexcept;                // (2)
```

The value of the network itself, as a key (not the longest prefix that holds it: [lookup](lookup.md)); (2) to change
it in place. The pointer is good until the map changes.

## Parameters

| Parameter | Description |
|---|---|
| `n` | the network, masked as a key is |

## Return value

A pointer to the value; null when the network is no key.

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
    net::prefix_map<int> hits = {{net::ip_network("192.0.2.0/24"), 0}};
    ++*hits.find(net::ip_network("192.0.2.0/24"));
    println("{}", *hits.find(net::ip_network("192.0.2.0/24")));
    println("{}", hits.find(net::ip_network("192.0.2.0/25")) == nullptr);
}
```

Output:

```text
1
true
```

## See also

- [lookup](lookup.md)
- [prefix_map](README.md)
