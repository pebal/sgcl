[sgcl](../../README.md) › [core](../README.md) › [weak_multimap](README.md)

# sgcl::weak_multimap\<Key, T\>::weak_multimap

```cpp
weak_multimap() noexcept;                         // (1)
weak_multimap(weak_multimap&& other) noexcept;    // (2)
weak_multimap(const weak_multimap&) = delete;     // (3)
```

Constructs a map.

1. An empty map. The map's expiry queue is made, one managed allocation of 40 bytes; the table gets its buckets at
   the first insertion.
2. Takes the table of `other` over, with its queue and the nodes watching for it, no entry copied or moved; `other`
   is empty after, with a queue of its own made as in (1).
3. The map is not copyable: a copy would copy the values and share the keys, and which of the two a program means
   is its own to say.

## Parameters

| Parameter | Description |
|---|---|
| `other` | the map whose entries are taken over |

## Complexity

Constant.

## Exceptions

None.

## Notes

The map holds tracked pointers, so it lives on a stack or inside a managed object
([The rules](../README.md#the-rules), 1).

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <type_traits>

using namespace sgcl;

struct Node {
    int id;
};

struct Registry {
    weak_multimap<Node, string> tags;  // a member of a managed object
};

int main() {
    weak_multimap<Node, int> scores;  // on the stack
    tracked_ptr registry = make_tracked<Registry>();
    println("{} {}", scores.empty(), registry->tags.empty());

    tracked_ptr node = make_tracked<Node>(1);
    scores.insert(node, 10);
    scores.insert(node, 20);
    weak_multimap<Node, int> taken = std::move(scores);
    println("{} {}", scores.empty(), taken.count(node));

    println("{}", std::is_copy_constructible_v<weak_multimap<Node, int>>);
}
```

Output:

```text
true true
true 2
false
```

## See also

- [operator=](operator_assign.md): takes the entries of another map over
- [emplace](emplace.md), [insert](insert.md): add an entry
- [sgcl::weak_multimap\<Key, T\>](README.md)
