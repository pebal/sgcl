[sgcl](../../README.md) › [concurrent](../README.md) › [weak_set](README.md)

# sgcl::concurrent::weak_set\<Key\>::clear

```cpp
void clear() noexcept;
```

Erases every entry there is at the time of the walk, dead or alive: the buckets in use lowered to the floor of 16
first, then a walk of the table's list that erases each entry it reaches, as [erase](erase.md) does, and takes out
the dummies of the buckets given up that it passes, as [set::clear](../set/clear.md) does. The count of insertions
towards the next sweep starts again from zero, with the threshold back at 16.

## Parameters

None.

## Return value

None.

## Complexity

Linear in the number of entries and the dummies of the table's list, those of the peak not yet taken out included:
one walk.

## Exceptions

None.

## Notes

`clear` is a walk of erasures, not one exchange: under concurrent insertions an entry inserted while it runs may be
erased or left, and the set may hold entries when it returns. Each erasure is lock-free. The objects are not
touched: the set never kept them alive.

## Example

```cpp
#include <sgcl/concurrent.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

struct Listener {
    int id;
};

int main() {
    concurrent::weak_set<Listener> listeners;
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
- [sgcl::concurrent::weak_set\<Key\>](README.md)
