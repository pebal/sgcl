[sgcl](../../README.md) › [hash](../README.md) › [rendezvous](README.md)

# sgcl::hash::rendezvous::remove

```cpp
bool remove(string_view node) noexcept;
```

Takes the node out. Only the keys that went to it move: each to the node that scores next highest for it. The node
is found by an index of the names; the nodes added after it move down by one place.

## Parameters

| Parameter | Description |
|---|---|
| `node` | the node's name |

## Return value

Whether the node was there.

## Complexity

Linear in the nodes added after it; constant on average to find the node.

## Exceptions

None.

## Example

```cpp
#include <sgcl/hash.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    hash::rendezvous r;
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
- [sgcl::hash::rendezvous](README.md)
