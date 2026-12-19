[sgcl](../../README.md) › [core](../README.md) › [weak_set](README.md)

# sgcl::weak_set\<Key\>::clear

```cpp
void clear() noexcept;
```

Erases every entry, dead or alive; the table keeps its buckets. The set's expiry queue is replaced by a new one
(one managed allocation of 40 bytes): the keys that had come are dropped, the objects erased alive forgotten, and
the nodes that watched the objects are freed by the cycle that frees the old queue. A set without an entry, and
without an object erased alive, changes nothing.

## Parameters

None.

## Return value

None.

## Complexity

Linear in the number of entries.

## Exceptions

None.

## Notes

Every iterator to the set is invalid after the call. The table's nodes and the queue's are left to the collector.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

struct Listener {
    int id;
};

int main() {
    weak_set<Listener> listeners;
    tracked_ptr a = make_tracked<Listener>(1);
    tracked_ptr b = make_tracked<Listener>(2);
    listeners.insert(a);
    listeners.insert(b);

    listeners.clear();
    println("{} {} {}", listeners.empty(), listeners.size(), listeners.contains(a));
}
```

Output:

```text
true 0 false
```

## See also

- [erase](erase.md): erases one entry
- [sweep](sweep.md): erases the dead entries alone
- [sgcl::weak_set\<Key\>](README.md)
