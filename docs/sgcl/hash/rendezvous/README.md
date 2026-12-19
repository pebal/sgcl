[sgcl](../../README.md) › [hash](../README.md)

# sgcl::hash::rendezvous

```cpp
#include <sgcl/hash/consistent.h>   // or <sgcl/hash.h>

namespace sgcl::hash {
    class rendezvous {
    public:
        using families = sgcl::families<hash::family::consistent_hash>;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::hash::rendezvous` is rendezvous hashing, highest random weight (Thaler and Ravishankar): a key goes to the
node whose hash with it scores highest, the score of a node of weight w being -w / ln u for u the two hashes mixed into
(0, 1), so each node takes a share of the keys in proportion to its weight. A node's coming or going moves only its own
keys, with no ring and no points to keep; a [pick](pick.md) scores every node, for a few to some tens of them.
[pick](pick.md)`(key, n)` gives the n best nodes, where the key's replicas go and the order to fall back in. Go's
standard library has none; [ring](../ring/README.md) is a search instead of a walk, for many nodes, and
[jump](../jump.md) for buckets numbered by the program.

## Rules

- **A handle.** One word to the nodes: a copy shares them and is equal to it ([operator==](operator_cmp.md)),
  [clone](clone.md) copies them into another rendezvous. A moved-from rendezvous is the same rendezvous, a move of
  the word being a copy; the constructor makes the state, so there is no empty one.
- A rendezvous takes part in the atomics by its word ([atomic](../../core/atomic-handle/README.md)),
  `atomic<hash::rendezvous>` and `atomic_ref<hash::rendezvous>`, compared by identity.
- **Not synchronized.** Any number of threads pick at once; a change ([add](add.md), [remove](remove.md)) excludes
  them, by a lock of the program's or by a rendezvous built anew and handed over (an `atomic` of it).
- **The hashes are XXH3-64**, of the key and of each node's name: fixed values, so every process with the same nodes
  sends a key to the same node. A weight is any finite number above 0.

## How it works

The state holds the nodes in the order they were added, each with its name, its weight and its name's hash, and an
index of the names (a hash map of the name to the node's place), managed memory; a rendezvous measured 124 bytes a
node. [add](add.md) finds a node by the index, so adding n nodes costs n, not n²: about 78 ns an add to a rendezvous
of 10 000 nodes on this machine. [remove](remove.md) finds it the same way and moves the nodes after it down by one
place. A [pick](pick.md) scores every node, by design: for many nodes a [ring](../ring/README.md) searches instead.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](rendezvous.md) | an empty rendezvous |
| [clone](clone.md) | a rendezvous of the same nodes that changes on its own |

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

## Non-member functions

| Function | Description |
|---|---|
| [operator==, operator!=](operator_cmp.md) | checks whether two handles are the same rendezvous |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/hash.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    hash::rendezvous r;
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

- [jump](../jump.md), [ring](../ring/README.md): the other consistent hashes
- [sgcl::hash](../README.md)
- [family::consistent_hash](../family/consistent_hash.md): the family it declares, taken by
  `const req::declares<hash::family::consistent_hash> auto&`
