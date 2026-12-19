[sgcl](../../README.md) › [hash](../README.md) › [ring](README.md)

# sgcl::hash::ring::remove

```cpp
bool remove(string_view node) noexcept;
```

Takes the node out. Only the keys that went to it move: each to the node whose point comes next on the ring. The
node is found by an index of the names, and its points are dropped from the ring's sorted array in one pass, the
array's order kept.

## Parameters

| Parameter | Description |
|---|---|
| `node` | the node's name |

## Return value

Whether the node was there.

## Complexity

Linear in the ring's points and in the nodes added after it, whose places move down by one.

## Exceptions

None.

## Example

```cpp
#include <sgcl/hash.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    hash::ring r;
    for (auto n : {"a", "b", "c"}) {
        r.add(n);
    }
    string before = *r.pick("key-1");
    println("{} {}", r.remove("x"), r.remove(before));
    println("{}", *r.pick("key-1") != before);
}
```

Output:

```text
false true
true
```

## See also

- [add](add.md)
- [sgcl::hash::ring](README.md)
