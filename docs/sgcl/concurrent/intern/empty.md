[sgcl](../../README.md) › [concurrent](../README.md) › [intern](README.md)

# sgcl::concurrent::intern\<T, Hash, KeyEqual\>::empty

```cpp
bool empty() const noexcept;
```

Checks whether the pool holds an entry, live or dead: a walk of the table's list to its first entry, from the start
the table keeps before it ([set: How it works](../set/README.md#how-it-works)).

## Parameters

None.

## Return value

`true` when the walk found no entry, `false` otherwise.

## Complexity

The dummy nodes between the table's start and its first entry ([set: empty](../set/empty.md)). While no value is
entered before the start, constant amortized over the sweeps: a call that has passed more than a small, fixed number
of them moves the start past them, so the dummies of the buckets that sweeps or erasures emptied are walked by that
call and not by the calls after it. An insertion lowers the start to its bucket whatever becomes of its entry, and
only a walk moves it up again: after values entered before the first entry and swept again, the next call is linear
in the dummies between the lowest bucket entered into since the last call and the first entry, at most the buckets
of the array, and every such value makes the next call pay it again. The sweeps never lower the buckets in use, so
after most of the objects died that bound stays the buckets of the pool's peak.

## Exceptions

None.

## Notes

A dead entry is an entry until a sweep drops it: `empty` is exact after a [sweep](sweep.md) with the other threads
quiet. Under concurrent insertions it finds every entry whose insertion returned before the call and that no sweep
drops while it runs; an insertion still under way may be missed, as weak consistency allows. It writes nothing to
the pool but the one word of the table's start, when it moves it, and the start bucket's slot when it has no dummy,
making the bucket's dummy as a lookup does.

## Example

```cpp
#include <sgcl/concurrent.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    concurrent::intern<string> tags;
    println("{}", tags.empty());

    string red = tags.of("red");
    println("{}", tags.empty());

    tags.clear();
    println("{}", tags.empty());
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
- [sgcl::concurrent::intern\<T, Hash, KeyEqual\>](README.md)
