[sgcl](../../README.md) › [core](../README.md) › [weak_set](README.md)

# sgcl::weak_set\<Key\>::sweep

```cpp
size_type sweep() noexcept;
```

Erases the entries whose objects are gone: every key the set's expiry queue holds, each the expired key of an
object a cycle has swept, erases the entry equal to it. While the keys are few, each is looked up; once they pass a
quarter of the entries, the rest of the dead entries go by one walk of the table in order, which erases every entry
whose object is gone, the keys left taken before it without a lookup (each names entries whose weak pointers have all expired, which the walk erases); only the keys handed in while it walks, by a cycle that ended meanwhile, are looked up after it. The work is linear in the keys that have come, and
one walk of the table once they pass a quarter of its entries.

Every call that changes the set does the same for at most 8 keys after its own work, so the dead entries
go by themselves as the program inserts and erases. A program calls `sweep` when it changes the set little and wants
the memory of the dead entries back at once, or wants [size](size.md) to count the live objects.

## Parameters

None.

## Return value

The number of entries erased.

## Complexity

Linear in the number of keys that have come, constant on average a key, plus one walk of the table once they pass a
quarter of its entries.

## Exceptions

None.

## Notes

An entry is dead once a cycle of the collector has found its object unreachable; its key comes with the cycle that
sweeps the object (an object made before a cycle began, and marked by it, waits for the next full cycle), and until
then a sweep keeps the entry. An entry an iterator stands on is never dead: the iterator holds its object.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

struct Listener {
    int id;
};

void register_temporaries(weak_set<Listener>& listeners) {
    for (int i : range(1, 8)) {
        tracked_ptr listener = make_tracked<Listener>(i);
        listeners.insert(listener);
    }
}

int main() {
    weak_set<Listener> listeners;
    tracked_ptr kept = make_tracked<Listener>(0);
    listeners.insert(kept);
    register_temporaries(listeners);

    collector::clear_stack();  // the dead frame zeroed: nothing on the stack keeps the listeners
    collector::force_collect(true);  // optional, for the demonstration
    size_t swept = listeners.sweep();
    println("{} swept, {} left", swept, listeners.size());

    swept = listeners.sweep();
    println("{} swept", swept);
}
```

Output:

```text
7 swept, 1 left
0 swept
```

## See also

- [size](size.md): the number of entries, the dead ones not yet erased included
- [erase](erase.md): erases an object
- [sgcl::weak_set\<Key\>](README.md)
