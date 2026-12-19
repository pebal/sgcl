[sgcl](../../README.md) › [concurrent](../README.md) › [cache](README.md)

# sgcl::concurrent::cache\<Key, T, Hash, KeyEqual\>::empty

```cpp
bool empty() const noexcept;
```

Checks whether the cache holds an entry: the map's [empty](../map/empty.md), a walk of its list to the first entry
not erased, from the start the map keeps before it.

## Parameters

None.

## Return value

`true` when the walk found no entry, `false` otherwise.

## Complexity

The map's [empty](../map/empty.md): the dummy nodes between the map's start and its first entry. While no key is put
before the start, constant amortized over the erasures: a call that has passed more than a small, fixed number of
them moves the start past them. After keys put before the first entry and erased again, the next call is linear in
the dummies between the lowest bucket put into since the last call and the first entry, at most the map's buckets
in use, and every such key makes the next call pay it again. The capacity sets the floor of the buckets in use, so a
cache keeps the buckets of its capacity; one with a weight function starts at 16, and its buckets in use fall as the
entries go, the first call after that paying, once, the dead dummies the erasures left between the start and the
first entry ([map: How it works](../map/README.md#how-it-works)).

## Exceptions

None.

## Notes

Under concurrent `put`s and erasures it finds every entry whose insertion returned before the call and that no
thread erases while it runs, and may be stale when it returns; it writes nothing to the cache but the one word of
the map's start, when it moves it, the start bucket's slot when it has no dummy, and the dead dummies it takes out.
It asks the map, not the count of [size](size.md): an entry that is stale but not yet erased is an entry.

## Example

```cpp
#include <sgcl/concurrent.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    concurrent::cache<int, int> numbers(10);
    println("{}", numbers.empty());

    numbers.put(1, 1);
    println("{}", numbers.empty());

    numbers.erase(1);
    println("{}", numbers.empty());
}
```

Output:

```text
true
false
true
```

## See also

- [size](size.md): the number of entries
- [sgcl::concurrent::cache\<Key, T, Hash, KeyEqual\>](README.md)
