[sgcl](../../README.md) › [net](../README.md) › [ip_set](README.md)

# sgcl::net::operator==, operator!= (sgcl::net::ip_set)

```cpp
friend bool operator==(const ip_set& a, const ip_set& b) noexcept;    // (1)
friend bool operator!=(const ip_set& a, const ip_set& b) noexcept;    // (2), rewritten from (1)
```

1. Whether the two sets hold the same addresses, however they were made: a network added whole and its two halves
   added are the same set.
2. Its negation.

## How it works

A set is kept in its fewest networks, so two sets of the same addresses have the same tree of address bits; the
two trees are walked together, node by node, and the comparison ends at the first node that differs. Nothing is
allocated.

## Parameters

| Parameter | Description |
|---|---|
| `a` | a set |
| `b` | another |

## Return value

`true` when they hold the same addresses.

## Complexity

Linear in the nodes of both.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::ip_set whole("10.0.0.0/8");
    net::ip_set halves("10.0.0.0/9, 10.128.0.0/9");
    println("{} {}", whole == halves, whole != net::ip_set("10.0.0.0/9"));
}
```

Output:

```text
true true
```

## See also

- [networks](networks.md)
- [ip_set](README.md)
