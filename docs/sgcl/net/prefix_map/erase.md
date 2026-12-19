[sgcl](../../README.md) › [net](../README.md) › [prefix_map](README.md)

# sgcl::net::prefix_map\<T\>::erase

```cpp
bool erase(const ip_network& n);
```

The network's entry out, its value given back; the entries of the networks around it and within it stay.

## Parameters

| Parameter | Description |
|---|---|
| `n` | the network, masked as a key is |

## Return value

`true` when there was an entry; `false` otherwise.

## Complexity

In 32 or 128 steps at most.

## Exceptions

What the assignment of `T()` throws; none when it is noexcept.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::prefix_map<string> m = {{net::ip_network("10.0.0.0/8"), "wide"}, {net::ip_network("10.1.0.0/16"), "narrow"}};
    println("{}", m.erase(net::ip_network("10.1.0.0/16")));
    println("{}", m.erase(net::ip_network("10.2.0.0/16")));
    println("{}", *m.lookup(net::ip_address("10.1.0.1")));
}
```

Output:

```text
true
false
wide
```

## See also

- [insert_or_assign](insert_or_assign.md)
- [prefix_map](README.md)
