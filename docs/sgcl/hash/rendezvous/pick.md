[sgcl](../../README.md) › [hash](../README.md) › [rendezvous](README.md)

# sgcl::hash::rendezvous::pick

```cpp
optional<string> pick(string_view key) const noexcept;       // (1)
vector<string> pick(string_view key, size_t count) const;    // (2)
```

1. The node of the key: the one whose score with the key, -weight / ln u for u the key's and the node's hashes
   mixed into (0, 1), is the highest; none when there are no nodes.
2. The `count` nodes of the highest scores, the best first: where the key's replicas go, the order to fall back in;
   all the nodes when there are fewer.

The same key gives the same node in every process that has the same nodes.

## Parameters

| Parameter | Description |
|---|---|
| `key` | the key: a session's cookie, a user, an address |
| `count` | how many nodes |

## Return value

- (1) The node's name, or `nullopt`.
- (2) The names, at most `count`.

## Complexity

- (1) Linear in the nodes.
- (2) Linear in the nodes, and `count` times a logarithm of them.

## Exceptions

- (1) None.
- (2) None.

## Example

```cpp
#include <sgcl/hash.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    hash::rendezvous r;
    for (auto n : {"a", "b", "c", "d"}) {
        r.add(n);
    }
    auto first = r.pick("session:9f2c");
    auto order = r.pick("session:9f2c", 3);
    println("{} {}", order.size(), order[0] == *first);
    println("{}", r.pick("session:9f2c", 10).size());
}
```

Output:

```text
3 true
4
```

## See also

- [add](add.md)
- [sgcl::hash::rendezvous](README.md)
