[sgcl](../../README.md) › [hash](../README.md) › [ring](README.md)

# sgcl::hash::ring::add

```cpp
void add(const string& node, unsigned weight = 1);
```

Puts the node on the ring at `replicas() * weight` points, the hashes of its name with the seeds 1, 2, …; a name already there takes the new weight. A node of weight 2 takes about twice the keys of one of weight 1. Only keys that now land on the new points move, all of them to the new node.

## How it works

The node is found by an index of the names. Only its own points are hashed and sorted, then merged into the ring's
sorted array from its end in one pass, every point of the ring moved once; a name already there has its points
dropped in one pass and the new ones merged. The points are where a ring laid out from scratch with the same nodes
puts them. Measured on this machine: 14 µs an add to a ring of 100 nodes, 0.75 ms to one of 10 000 (1.6 million
points of 16 bytes); a ring built node by node moves its points at every add, so many nodes added one by one cost
the square of their number in moves.

A ring holds at most 16777216 points (2^24, 256 MB of them). A weight that would take `replicas()` times the sum of the weights (the node's new weight in place of its old one) past that is refused before anything changes, so a weight from a setting cannot ask for billions of points.

## Parameters

| Parameter | Description |
|---|---|
| `node` | the node's name: an address, a host |
| `weight` | its share, 1 or more |

## Return value

None.

## Complexity

Linear in the ring's points, and the node's own k points times log k; constant on average to find the node.

## Exceptions

- `invalid_argument` when `weight` is 0, or when the ring would hold more than 16777216 points.

The ring is then as it was.

## Example

```cpp
#include <sgcl/hash.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    hash::ring r;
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
- [sgcl::hash::ring](README.md)
