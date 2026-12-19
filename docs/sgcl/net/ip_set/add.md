[sgcl](../../README.md) › [net](../README.md) › [ip_set](README.md)

# sgcl::net::ip_set::add

```cpp
void add(const ip_network& n);    // (1)
void add(const ip_address& a);    // (2)
```

1. The addresses of the network `n` in. A network within one held changes nothing; one that holds networks held
   takes their place; two halves held together become their parent network. An IPv4-mapped network of 96 bits or
   more goes in as its IPv4 network.
2. The address `a` in, a network of 32 or 128 bits: an IPv4-mapped address as its IPv4 address, without its zone.
- (1–2) An empty network or address adds nothing.

## Parameters

| Parameter | Description |
|---|---|
| `n` | the network |
| `a` | the address |

## Return value

None.

## Complexity

In 32 or 128 steps at most, and the nodes given back.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::ip_set s;
    s.add(net::ip_network("10.0.0.0/9"));
    s.add(net::ip_network("10.128.0.0/9"));
    println("{}", s.to_string());
    s.add(net::ip_address("::ffff:192.0.2.1"));
    println("{}", s.to_string());
}
```

Output:

```text
10.0.0.0/8
10.0.0.0/8, 192.0.2.1/32
```

## See also

- [remove](remove.md)
- [contains](contains.md)
- [ip_set](README.md)
