[sgcl](../../README.md) › [net](../README.md) › [prefix_map](README.md)

# sgcl::net::prefix_map\<T\>::lookup

```cpp
const T* lookup(const ip_address& a) const noexcept;
```

The value of the longest network that holds the address: the most specific route, the narrowest block of a GeoIP
table. An IPv4-mapped address is looked up as its IPv4 address, a zone is ignored. The pointer is good until the map
changes.

## Parameters

| Parameter | Description |
|---|---|
| `a` | the address |

## Return value

A pointer to the value; null when no network holds the address, and for an empty address.

## Complexity

In 32 or 128 steps at most, whatever the number of entries.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::prefix_map<string> geo = {{net::ip_network("0.0.0.0/0"), "elsewhere"},
                                   {net::ip_network("192.0.2.0/24"), "lab"},
                                   {net::ip_network("192.0.2.128/25"), "lab, east wing"}};
    for (const char* a : {"192.0.2.200", "192.0.2.5", "8.8.8.8"}) {
        println("{}: {}", a, *geo.lookup(net::ip_address(a)));
    }
    println("{}", geo.lookup(net::ip_address("2001:db8::1")) == nullptr);
}
```

Output:

```text
192.0.2.200: lab, east wing
192.0.2.5: lab
8.8.8.8: elsewhere
true
```

## See also

- [lookup_prefix](lookup_prefix.md)
- [find](find.md)
- [prefix_map](README.md)
