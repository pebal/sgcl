[sgcl](../../README.md) › [concurrent](../README.md) › [weak_map](README.md)

# sgcl::concurrent::weak_map\<Key, T\>::find

```cpp
iterator find(const key_pointer& object) noexcept;
```

Finds the entry of `object`: a search of the table by the object's address, from the dummy node of its bucket along
the list to the entry whose weak pointer holds that address. A null pointer has no entry, and an object that is gone
has none: its entry equals no strong pointer, so it is never found, and the entry of an object that later takes the same
address is a different one.

## Parameters

| Parameter | Description |
|---|---|
| `object` | the object whose entry to find |

## Return value

An iterator to the entry of `object`, holding its node and the object, or [end](end.md) when `object` has no entry
or is null.

## Complexity

Constant on average: the walk of the object's bucket, an entry or two.

## Exceptions

None.

## Notes

Lock-free, not wait-free, as the search of [map](../map/find.md#notes) is: a word it follows is read again while
another thread changes that very word. The iterator then takes the object from the entry's weak pointer, a read made
again only while the collector clears that entry, at most once. Of the table it writes nothing but the dummy of the
object's bucket when it has none, and the dead dummies it takes out (below); beside that only the collector's
words, the thread's own hazard pointer and the barrier of the pointers it copies. The first lookup or insertion in a
bucket that has no dummy makes it, an allocation and a compare-exchange, lock-free, once
per bucket while it is in use. After the buckets in use fell, a lookup that has passed a small, fixed number of dead
dummies of the buckets its bucket took in takes them out after its answer, lock-free
([map: find](../map/find.md#notes)).

The iterator holds the node, so the value it reaches stays alive while the iterator exists, even when another thread
erases the entry meanwhile.

## Example

```cpp
#include <sgcl/concurrent.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

struct Node {
    int id;
};

int main() {
    concurrent::weak_map<Node, string> names;
    tracked_ptr a = make_tracked<Node>(1);
    tracked_ptr b = make_tracked<Node>(2);
    names.try_emplace(a, "first");

    auto it = names.find(a);
    if (it != names.end()) {
        println("{} {}", it->key->id, it->value);
    }
    println("{}", names.find(b) == names.end());
    println("{}", names.find(nullptr) == names.end());
}
```

Output:

```text
1 first
true
true
```

## See also

- [contains](../../core/mixin/weak_container/contains.md): checks whether an object has an entry
- [count](count.md): the number of entries of an object
- [sgcl::concurrent::weak_map\<Key, T\>](README.md)
