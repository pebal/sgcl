[sgcl](../../README.md) › [net](../README.md) › [prefix_map](README.md)

# sgcl::net::prefix_map\<T\>::lookup_prefix

```cpp
optional<pair<ip_network, T>> lookup_prefix(const ip_address& a) const;
```

The longest network that holds the address and its value, a copy: what [lookup](lookup.md) finds, with the network
it found it under.

## Parameters

| Parameter | Description |
|---|---|
| `a` | the address |

## Return value

The network and the value; `nullopt` when no network holds the address.

## Complexity

In 32 or 128 steps at most, and the copy of the value.

## Exceptions

What the copy of `T` throws.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::prefix_map<int> m = {{net::ip_network("10.0.0.0/8"), 8}, {net::ip_network("10.20.0.0/16"), 16}};
    auto hit = m.lookup_prefix(net::ip_address("10.20.30.40"));
    println("{} {}", hit->first, hit->second);
}
```

Output:

```text
10.20.0.0/16 16
```

## See also

- [lookup](lookup.md)
- [prefix_map](README.md)
