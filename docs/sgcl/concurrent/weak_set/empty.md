[sgcl](../../README.md) › [concurrent](../README.md) › [weak_set](README.md)

# sgcl::concurrent::weak_set\<Key\>::empty

```cpp
bool empty() const noexcept;
```

Checks whether the set holds an entry: a walk of the table's list to its first entry, from the start the table keeps
before it ([set: How it works](../set/README.md#how-it-works)). An entry whose object is gone and that no sweep has
dropped yet is an entry: `empty` answers for the table, as [size](size.md) counts it, not for the live objects.

## Parameters

None.

## Return value

`true` when the walk found no entry, `false` otherwise.

## Complexity

The dummy nodes between the table's start and its first entry ([set: empty](../set/empty.md)). While nothing is
inserted before the start, constant amortized over the erasures and sweeps: a call that has passed more than a
small, fixed number of them moves the start past them, so the dummies of the buckets that erasures or sweeps emptied
are walked by that call and not by the calls after it. An insertion lowers the start to its bucket whatever becomes
of its entry, and only a walk moves it up again: after objects inserted before the first entry and erased or swept
again, the next call is linear in the dummies between the lowest bucket inserted into since the last call and the
first entry, at most the buckets in use, and every such insertion makes the next call pay it again. The erasures
and sweeps lower the buckets in use with the entries, so after a mass death and a sweep that is at most the dummies
of a few times the live entries, about a thousand buckets at most while they are few, or of the floor of 16; the dead
dummies of the buckets given up are paid once, by the walk that passes them first, which takes them out.

## Exceptions

None.

## Notes

Lock-free; it writes nothing to the set but the one word of the table's start, when it moves it, the links of the
dead dummies it passes, which it takes out, and, once after the array of buckets doubled or the start bucket's dummy
was taken out, the start bucket's slot, making the bucket's dummy, as
[find](find.md) does. Under concurrent insertions and erasures it finds every entry whose insertion returned before
the call and that no thread erases while it runs; an insertion still under way may be missed, as weak consistency
allows. The answer may be stale when it returns. It is exact after a [sweep](sweep.md) with the threads quiet.
Whether the set holds a live object is what [begin](begin.md) answers: `begin() == end()`.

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
    println("{}", listeners.empty());

    listeners.insert(make_tracked<Listener>(1));  // nobody else holds the listener
    collector::force_collect(true);  // optional, for the demonstration: the entry is found dead
    println("{} {}", listeners.empty(), listeners.begin() == listeners.end());

    listeners.sweep();
    println("{}", listeners.empty());
}
```

Output:

```text
true
false true
true
```

## See also

- [size](size.md): the number of entries
- [sweep](sweep.md): erases the dead entries
- [sgcl::concurrent::weak_set\<Key\>](README.md)
