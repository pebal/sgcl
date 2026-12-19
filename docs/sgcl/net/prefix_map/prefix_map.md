[sgcl](../../README.md) › [net](../README.md) › [prefix_map](README.md)

# sgcl::net::prefix_map\<T\>::prefix_map

```cpp
prefix_map();                                                      // (1)
prefix_map(std::initializer_list<pair<ip_network, T>> entries);    // (2)
```

1. The empty map.
2. The entries, as [insert_or_assign](insert_or_assign.md) sets them one after another: of two of the same network,
   the later's value.

## Parameters

| Parameter | Description |
|---|---|
| `entries` | the networks and their values |

## Complexity

- (1) Constant.
- (2) Linear in the entries, each in 32 or 128 steps at most.

## Exceptions

What the copy of `T` throws.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::prefix_map<string> routes = {{net::ip_network("0.0.0.0/0"), "upstream"},
                                      {net::ip_network("10.0.0.0/8"), "vpn"}};
    println("{} {}", routes.size(), *routes.lookup(net::ip_address("10.1.1.1")));
}
```

Output:

```text
2 vpn
```

## See also

- [insert_or_assign](insert_or_assign.md)
- [prefix_map](README.md)
