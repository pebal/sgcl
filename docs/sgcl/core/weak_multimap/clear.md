[sgcl](../../README.md) › [core](../README.md) › [weak_multimap](README.md)

# sgcl::weak_multimap\<Key, T\>::clear

```cpp
void clear() noexcept;
```

Erases every entry, dead or alive, and destroys the values at once; the table keeps its buckets. The map's expiry
queue is replaced by a new one (one managed allocation of 40 bytes): the keys that had come are dropped, the
objects erased alive forgotten, and the nodes that watched the objects are freed by the cycle that frees the old
queue. A map without an entry, and without an object erased alive, changes nothing.

## Parameters

None.

## Return value

None.

## Complexity

Linear in the number of entries.

## Exceptions

None.

## Notes

Every iterator to the map is invalid after the call. The table's nodes and the queue's are left to the collector.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

struct Node {
    int id;
};

int main() {
    weak_multimap<Node, string> tags;
    tracked_ptr a = make_tracked<Node>(1);
    tracked_ptr b = make_tracked<Node>(2);
    tags.insert(a, "x");
    tags.insert(a, "y");
    tags.insert(b, "z");

    tags.clear();
    println("{} {} {}", tags.empty(), tags.size(), tags.contains(a));
}
```

Output:

```text
true 0 false
```

## See also

- [erase](erase.md): erases the entries of an object, or one entry
- [sweep](sweep.md): erases the dead entries alone
- [sgcl::weak_multimap\<Key, T\>](README.md)
