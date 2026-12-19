[sgcl](../../README.md) › [concurrent](../README.md) › [set](README.md)

# sgcl::concurrent::set\<Key, Hash, KeyEqual\>::clear

```cpp
void clear() noexcept;
```

Erases every element there is at the time of the walk. The buckets in use are lowered first, to the floor (the
buckets the constructor was given, 16 by default, or the most [reserve](reserve.md) asked for); then one walk from
the head of the list erases each element as [erase](erase.md) erases it through an iterator, marked and unlinked,
calling no `Hash`, and takes out of the list every dummy of the buckets given up that it passes, those before the
start the set keeps for `begin` and `empty` ([How it works](README.md#how-it-works)) included, which their walks
never pass. The array keeps its slots.

## Parameters

None.

## Return value

None.

## Complexity

Linear in the number of elements and the dummies of the list, those of the peak not yet taken out included: one walk.
Before the start the walk passes dummies alone: the dead ones, each taken out once, and the live ones of the floor's
buckets, fewer than the floor.

## Exceptions

None.

## Notes

Under concurrent insertions `clear` takes what it reaches: a key inserted while it runs may be erased or left, and
the set may hold elements when it returns. Every erasure of it is lock-free. The elements are destroyed by the
collector, as an erased element is, and so are the dummies taken out. A set at its floor keeps the dummies of its
buckets. An insertion while `clear` runs may raise the buckets in use again, as at any time, and the dummies of the
buckets back in use then stay.

## Example

```cpp
#include <sgcl/concurrent.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    concurrent::set<int> seen;
    for (int i : range(100)) {
        seen.insert(i);
    }

    seen.clear();
    println("{} {} {}", seen.empty(), seen.size(), seen.bucket_count());
}
```

Output:

```text
true 0 16
```

## See also

- [erase](erase.md): erases one element
- [sgcl::concurrent::set\<Key, Hash, KeyEqual\>](README.md)
