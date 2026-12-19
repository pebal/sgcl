[sgcl](../../README.md) › [concurrent](../README.md) › [map](README.md)

# sgcl::concurrent::map\<Key, T, Hash, KeyEqual\>::empty

```cpp
bool empty() const noexcept;
```

Checks whether the map holds an element: the walk of [begin](begin.md), from the start the map keeps before its
first element ([How it works](README.md#how-it-works)), to the first element that is there. The striped count is not
read: `empty()` answers as `begin() == end()` does.

## Parameters

None.

## Return value

`true` when the walk found no element, `false` otherwise.

## Complexity

The dummies and the erased nodes between the start and the first element ([How it works](README.md#how-it-works)).
While nothing is inserted before the start, constant amortized over the erasures: a call that has passed more than a
small, fixed number of dummies moves the start past them, so the dummies of the buckets that erasures or a
[clear](clear.md) emptied are walked by that call and not by the calls after it. An insertion lowers the start to
its bucket whatever becomes of its key, and only a walk moves it up again: after keys inserted before the first
element and erased again, the next call is linear in the dummies between the lowest bucket inserted into since the
last call and the first element, at most the buckets in use, and every such insertion makes the next call pay it
again. The buckets in use fall as the elements go, so after a peak that is at most the dummies of a few times the
elements left, about a thousand buckets at most while they are few, or of the floor, 16 by default, not those of
every bucket the peak used. The dead dummies of the buckets given up are paid once, by the first call that passes
them, which takes them out: about a millisecond after 100 000 erasures, measured
([How it works](README.md#how-it-works)).

## Exceptions

None.

## Notes

Lock-free. It writes nothing to the map but the one word of the start, when it moves it, the links of the dead
dummies it passes, which it takes out, a marker allocated for each, and, once after the array doubled or the start
bucket's dummy was taken out, the start bucket's slot, making the bucket's dummy, as [find](find.md) does. Under
concurrent insertions and erasures it finds every element whose insertion returned before the call and that no
thread erases while it runs; an insertion still under way may be missed though [find](find.md) already finds its
element, the two calls overlapping, as weak consistency allows. The answer may be stale when it returns: a thread
that inserts a key unless it is there asks [try_emplace](try_emplace.md), whose answer is the element itself, rather
than `empty` or [contains](contains.md) and then an insertion.

## Example

```cpp
#include <sgcl/concurrent.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    concurrent::map<int, string> names;
    println("{}", names.empty());

    names.try_emplace(1, "Ada");
    println("{}", names.empty());

    names.erase(1);
    println("{}", names.empty());
}
```

Output:

```text
true
false
true
```

## See also

- [size](size.md): the number of elements
- [sgcl::concurrent::map\<Key, T, Hash, KeyEqual\>](README.md)
