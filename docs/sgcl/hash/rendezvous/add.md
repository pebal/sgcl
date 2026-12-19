[sgcl](../../README.md) › [hash](../README.md) › [rendezvous](README.md)

# sgcl::hash::rendezvous::add

```cpp
void add(const string& node, double weight = 1.0);
```

Adds the node of the weight; a name already there takes the new weight. A node of weight 2 takes about twice the keys of one of weight 1. Only keys whose score is now highest with the new node move, all of them to it.
The node is found by an index of the names, so an add costs the same whatever the number of nodes.

## Parameters

| Parameter | Description |
|---|---|
| `node` | the node's name: an address, a host |
| `weight` | its share, a finite number above 0 |

## Return value

None.

## Complexity

Constant on average.

## Exceptions

- `invalid_argument` when `weight` is not a finite number above 0.

## Example

```cpp
#include <sgcl/hash.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    hash::rendezvous r;
    r.add("a", 1);
    r.add("b", 3);
    r.add("a", 2);  // a name again: its new weight
    for (auto [node, weight] : r.nodes()) {
        println("{} {}", node, weight);
    }
}
```

Output:

```text
a 2
b 3
```

## See also

- [remove](remove.md), [nodes](nodes.md)
- [sgcl::hash::rendezvous](README.md)
