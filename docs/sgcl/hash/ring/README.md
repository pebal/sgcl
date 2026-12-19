[sgcl](../../README.md) › [hash](../README.md)

# sgcl::hash::ring

```cpp
#include <sgcl/hash/consistent.h>   // or <sgcl/hash.h>

namespace sgcl::hash {
    class ring {
    public:
        using families = sgcl::families<hash::family::consistent_hash>;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::hash::ring` is the hash ring of consistent hashing (Karger et al.) with virtual nodes: each node stands at
`replicas` points of a ring of 2^64 per unit of weight (160, as ketama has it), and a key goes to the node of the first
point at or after its hash. A node's coming or going moves only the keys of its points, about 1/n of them, and a
[pick](pick.md) is a binary search over the points: for caches, shards and the upstreams of a proxy of tens to
thousands of nodes. [pick](pick.md)`(key, n)` gives the n distinct nodes the ring meets from the key on, where its
replicas go and the order to fall back in. Go's standard library has none; [rendezvous](../rendezvous/README.md) does the
same without a ring, for few nodes, and [jump](../jump.md) for buckets numbered by the program.

## Rules

- **A handle.** One word to the nodes and the points: a copy shares them and is equal to it
  ([operator==](operator_cmp.md)), [clone](clone.md) copies them into another ring. A moved-from ring is the same
  ring, a move of the word being a copy; the constructor makes the state, so there is no empty ring.
- A ring takes part in the atomics by its word ([atomic](../../core/atomic-handle/README.md)),
  `atomic<hash::ring>` and `atomic_ref<hash::ring>`, compared by identity.
- **Not synchronized.** Any number of threads pick at once; a change ([add](add.md), [remove](remove.md)) excludes
  them, by a lock of the program's or by a ring built anew and handed over (an `atomic` of it).
- **The hashes are XXH3-64**, of the key and of each node's name with the seeds 1 to its points: fixed values, so
  every process with the same nodes sends a key to the same node.
- **A change touches only its node's points** ([How it works](#how-it-works)); picks are the path that matters.
- **At most 16777216 points**, `replicas` times the sum of the weights: a change past it is refused
  (`invalid_argument`) and leaves the ring as it was.

## How it works

The state holds the nodes in the order they were added, an index of their names (a hash map of the name to its
place), and the points of every node in one sorted array, 16 bytes a point (the point and the node's place), all of
it managed memory: a ring let go of is counted by the collector's trigger, so 1000 rings of 50 nodes, let go of one
after another, peak at 12.8 MB, where they peaked at 64.7 to 64.9 MB while the points were plain memory. A ring of
nodes of weight 1 at 160 replicas measured 8.3 KB a node at its peak and 10.9 KB allocated a node, the array growing
by doubling.

[add](add.md) finds the node by the index, hashes only the new node's `replicas() * weight` points, sorts them apart
and merges them into the array from its end in one pass: the node's own points cost their sort, the ring's points
a move each. A new weight drops the node's points and merges the new ones; [remove](remove.md) drops a node's points
in one pass. Measured on this machine, a ring of 100 nodes is built at about 14 µs an add, and one of 10 000 nodes at
about 0.75 ms an add (7.4 s for the whole, 1.6 million points); an add and a remove on 10 000 nodes take about 2.7 ms,
two passes over the points. Building a large ring node by node thus moves the ring's points at every add, a cost
that grows with the square of the nodes; a [pick](pick.md) is a binary search over the points, its cost unchanged.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](ring.md) | an empty ring |
| [clone](clone.md) | a ring of the same nodes that changes on its own |

#### Modifiers

| Function | Description |
|---|---|
| [add](add.md) | adds a node of a weight, or gives one its new weight |
| [remove](remove.md) | takes a node out |

#### Lookup

| Function | Description |
|---|---|
| [pick](pick.md) | the node of a key, or its n nodes in order |

#### Observers

| Function | Description |
|---|---|
| [size](size.md) | the number of nodes |
| [empty](empty.md) | checks whether there are no nodes |
| [nodes](nodes.md) | the nodes and their weights |
| [replicas](replicas.md) | the points a node of weight 1 has |

## Non-member functions

| Function | Description |
|---|---|
| [operator==, operator!=](operator_cmp.md) | checks whether two handles are the same ring |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/hash.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    hash::ring r;
    for (auto n : {"cache-a:11211", "cache-b:11211", "cache-c:11211", "cache-d:11211"}) {
        r.add(n);
    }
    // which node each of 10 000 keys goes to, before and after a node leaves
    vector<string> before;
    for (int i : range(10000)) {
        before.push_back(*r.pick("user:" + to_string(i)));
    }
    r.remove("cache-b:11211");
    int moved = 0, from_others = 0;
    for (int i : range(10000)) {
        string now = *r.pick("user:" + to_string(i));
        moved += now != before[i];
        from_others += now != before[i] && before[i] != "cache-b:11211";
    }
    println("{} {}", moved > 2000 && moved < 3000, from_others);
}
```

Output:

```text
true 0
```

## See also

- [jump](../jump.md), [rendezvous](../rendezvous/README.md): the other consistent hashes
- [sgcl::hash](../README.md)
- [family::consistent_hash](../family/consistent_hash.md): the family it declares, taken by
  `const req::declares<hash::family::consistent_hash> auto&`
