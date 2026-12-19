[sgcl](../../README.md) › [net](../README.md) › [prefix_map](README.md)

# sgcl::net::prefix_map\<T\>::entries

```cpp
vector<pair<ip_network, T>> entries() const;
```

Every entry, copies: IPv4 first, then IPv6, each family by address, a shorter prefix before a longer one of the same
address.

## Parameters

None.

## Return value

The entries; empty for the empty map.

## Complexity

Linear in the entries and the nodes.

## Exceptions

What the copy of `T` throws.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::prefix_map<string> m = {{net::ip_network("::/0"), "six"}, {net::ip_network("10.0.0.0/16"), "narrow"},
                                 {net::ip_network("10.0.0.0/8"), "wide"}};
    for (auto& [network, name] : m.entries()) {
        println("{} {}", network, name);
    }
}
```

Output:

```text
10.0.0.0/8 wide
10.0.0.0/16 narrow
::/0 six
```

## See also

- [prefix_map](README.md)
