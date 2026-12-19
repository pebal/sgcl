[sgcl](../../README.md) › [hash](../README.md) › [ring](README.md)

# sgcl::hash::ring::ring

```cpp
explicit ring(size_t replicas = 160);
```

Makes an empty ring whose nodes stand at `replicas` points each per unit of weight: 160 by default, as ketama has it. More points spread the keys more evenly over the nodes, at a larger ring.

## Parameters

| Parameter | Description |
|---|---|
| `replicas` | the points a node of weight 1 has, 1 to 16777216 |

## Complexity

Constant: one managed object.

## Exceptions

- `invalid_argument` when `replicas` is 0 or past 16777216, the most points a ring holds ([add](add.md)).

## Example

```cpp
#include <sgcl/hash.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    hash::ring r;
    println("{} {}", r.size(), r.empty());
    println("{}", r.pick("anything").has_value());
}
```

Output:

```text
0 true
false
```

## See also

- [add](add.md)
- [sgcl::hash::ring](README.md)
