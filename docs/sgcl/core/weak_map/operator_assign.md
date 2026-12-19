[sgcl](../../README.md) › [core](../README.md) › [weak_map](README.md)

# sgcl::weak_map\<Key, T\>::operator=

```cpp
weak_map& operator=(weak_map&& other) noexcept;    // (1)
weak_map& operator=(const weak_map&) = delete;     // (2)
```

Replaces the entries of the map.

1. Destroys the values of this map at once and takes the table of `other` over, with its queue, no entry copied
   or moved; `other` is empty after, with a new queue of its own. The nodes that watched this map's objects are
   freed by the cycle that frees the queue they watched for. Assigning a map to itself changes nothing.
2. The map is not copyable, as its [constructor](weak_map.md) says.

## Parameters

| Parameter | Description |
|---|---|
| `other` | the map whose entries are taken over |

## Return value

`*this`.

## Complexity

Linear in the size of this map, whose values are destroyed; constant in the size of `other`.

## Exceptions

None.

## Notes

Every iterator to this map is invalid after the assignment.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

struct Node {
    int id;
};

int main() {
    tracked_ptr a = make_tracked<Node>(1);
    tracked_ptr b = make_tracked<Node>(2);
    weak_map<Node, string> names;
    names[a] = "a";
    weak_map<Node, string> other;
    other[b] = "b";

    names = std::move(other);
    println("{} {} {}", names.contains(a), names.find(b)->value, other.empty());
}
```

Output:

```text
false b true
```

## See also

- [(constructor)](weak_map.md): constructs the map
- [clear](clear.md): erases every entry
- [sgcl::weak_map\<Key, T\>](README.md)
