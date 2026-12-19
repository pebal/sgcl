[sgcl](../../README.md) › [hash](../README.md) › [ring](README.md)

# sgcl::hash::ring::pick

```cpp
optional<string> pick(string_view key) const noexcept;       // (1)
vector<string> pick(string_view key, size_t count) const;    // (2)
```

1. The node of the key: the node of the first point at or after the key's XXH3-64 on the ring, the first of the
   ring past the last; none when there are no nodes.
2. The `count` distinct nodes the ring meets from the key on, the first that (1) gives: where the key's replicas
   go, the order to fall back in; all the nodes when there are fewer.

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

- (1) Logarithmic in the ring's points.
- (2) Linear in the points walked, until `count` nodes are met.

## Exceptions

- (1) None.
- (2) None.

## Example

```cpp
#include <sgcl/hash.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    hash::ring r;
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
- [sgcl::hash::ring](README.md)
