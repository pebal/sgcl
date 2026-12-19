[sgcl](../../README.md) › [net](../README.md) › [prefix_map](README.md)

# sgcl::net::prefix_map\<T\>::insert_or_assign

```cpp
void insert_or_assign(const ip_network& n, T value);
```

The network's value set: the entry made, or its value replaced when the network is a key already. The network is
the key as [masked](../ip_network/masked.md): `10.1.2.3/8` is `10.0.0.0/8`. An empty network is no key: nothing is
done.

## Parameters

| Parameter | Description |
|---|---|
| `n` | the network |
| `value` | its value, taken by value |

## Return value

None.

## Complexity

In 32 or 128 steps at most.

## Exceptions

What the move of `T` throws.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::prefix_map<int> m;
    m.insert_or_assign(net::ip_network("10.1.2.3/8"), 1);
    m.insert_or_assign(net::ip_network("10.0.0.0/8"), 2);
    println("{} {}", m.size(), *m.find(net::ip_network("10.0.0.0/8")));
}
```

Output:

```text
1 2
```

## See also

- [erase](erase.md)
- [prefix_map](README.md)
