[sgcl](../../../README.md) › [core](../../README.md) › [mixin](../README.md) › [weak_container](README.md)

# sgcl::mixin::weak_container\<D\>::contains

```cpp
bool contains(const typename D::key_pointer& object) const noexcept;
```

Checks whether `object` has an entry: the container's `count(object)` compared with zero —
[weak_map::count](../../weak_map/count.md), [weak_multimap::count](../../weak_multimap/count.md),
[weak_set::count](../../weak_set/count.md), [concurrent::weak_map::count](../../../concurrent/weak_map/count.md),
[concurrent::weak_set::count](../../../concurrent/weak_set/count.md). A null pointer has no entry, and an object
that is gone has none.

## Parameters

| Parameter | Description |
|---|---|
| `object` | the object to look for |

## Return value

`true` when `object` has an entry, `false` otherwise.

## Complexity

Constant on average: the search of the object's bucket; in a `weak_multimap`, plus linear in the number of the
object's entries, which the count walks.

## Exceptions

None.

## Notes

In [concurrent::weak_map](../../../concurrent/weak_map/README.md) and
[concurrent::weak_set](../../../concurrent/weak_set/README.md) it is lock-free, not wait-free, as their `find` is: a
word the search follows is read again while another thread changes that very word. Under concurrent insertions and
erasures of the same object the answer is of the moment of the search: a thread that wants the value takes it with
`find`, or adds it with `try_emplace` or `insert`, whose answer is the entry itself or whether this call added it.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

struct Node {
    int id;
};

int main() {
    weak_map<Node, int> ranks;
    tracked_ptr a = make_tracked<Node>(1);
    tracked_ptr b = make_tracked<Node>(2);
    ranks[a] = 10;

    println("{} {} {}", ranks.contains(a), ranks.contains(b), ranks.contains(nullptr));
    ranks.erase(a);
    println("{}", ranks.contains(a));
}
```

Output:

```text
true false false
false
```

Several entries of one object, and a set shared by threads:

```cpp
#include <sgcl/concurrent.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

struct Listener {
    int id;
};

int main() {
    weak_multimap<Listener, string> tags;
    tracked_ptr a = make_tracked<Listener>(1);
    tracked_ptr b = make_tracked<Listener>(2);
    tags.insert(a, "x");
    tags.insert(a, "y");
    println("{} {}", tags.contains(a), tags.contains(b));

    concurrent::weak_set<Listener> listeners;
    listeners.insert(b);
    println("{} {}", listeners.contains(a), listeners.contains(b));
    listeners.erase(b);
    println("{}", listeners.contains(b));
}
```

Output:

```text
true false
false true
false
```

## See also

- [weak_map::find](../../weak_map/find.md), [weak_set::find](../../weak_set/find.md): the entry of an object
- [weak_map::count](../../weak_map/count.md): the same question as a number
- [sgcl::mixin::weak_container\<D\>](README.md)
