[sgcl](../../README.md) › [core](../README.md) › [family](README.md)

# sgcl::family::weak_container\<T\>

```cpp
#include <sgcl/core/family.h>   // or <sgcl/core.h>

namespace sgcl::family {
    template<class T = void>
    struct weak_container;  // objects held by weak pointers, keyed by the object; T the key_type
}
```

A container of objects held by weak pointers, keyed by the object's identity: an entry whose object is gone is
dead — never found, passed over by the iteration, erased later by the container itself, as each member's page says,
or at once by `sweep()`. [weak_map](../weak_map/README.md),
[weak_multimap](../weak_multimap/README.md) and [weak_set](../weak_set/README.md) declare it, and so do the two
shared by threads, [concurrent::weak_map](../../concurrent/weak_map/README.md) and
[concurrent::weak_set](../../concurrent/weak_set/README.md). The kind `T` is the `key_type`, the type of the
objects held. The family is static: its operations are called per object, on the library's classes and the
program's, each through its own type ([the families](README.md)).

## Contract

What a function over `req::declares<family::weak_container<>> auto&` may call; `sweep` and `clear` write, and a
function that only reads takes it `const` and calls `count`, `contains`, `size` and `empty`:

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `key_pointer` | `using key_pointer` | A `tracked_ptr` to an object, the key | Always | None |
| `count(object)` | `size_t count(const key_pointer&) const` | The number of entries of an object, 0 for a dead one or a null pointer | Always | The container's own search |
| `contains(object)` | `bool contains(const key_pointer&) const` | Whether an object has an entry | Always | The container's own search |
| `size()` | `size_t size() const` | The number of entries, the dead ones not yet erased included | Always | Constant |
| `empty()` | `bool empty() const` | Whether there is no entry | Always | Constant |
| `sweep()` | `void sweep()` | Drops the entries whose objects are gone | Always | Linear in the entries at most; in the three of core, linear in the dead objects whose keys have come |
| `clear()` | `void clear()` | Drops every entry | Always | Linear in the entries |
| `begin()`, `end()` | `It begin()`, `S end()` | The walk of the live entries | Always | Constant, plus the dead entries before the first live one, which `begin()` passes |

The contract asks for no `noexcept`.

## Implications

None. The iteration walks the live entries only and gives out the objects as `tracked_ptr`s, not the elements
of a range, so a weak container is not [enumerable](enumerable.md) and not a [lookup](lookup.md); nothing
implies it.

## Provider

[mixin::weak_container](../mixin/weak_container/README.md) gives a member `contains` as the class's `count` of
the object compared with zero, inline, allocating nothing; it looks at no other family. A member derives it for
the shared code and keeps the line that declares the family.

## Value

None. The family is static: its operations are called per object, and nothing keeps a container of an erased
type past the call (DESIGN 786).

## The form of a function

A function that sweeps or clears takes the full class, `req::declares<family::weak_container<>> auto&`, or with
its kind, `family::weak_container<Session>`; one that reads takes it `const`, a sink or a coroutine by value. A
test checks membership with `static_assert(req::declares<weak_set<Session>, family::weak_container<Session>>)` and
its negation for a type outside,
`static_assert(!req::declares<map<weak_ptr<Session>, int>, family::weak_container<>>)`.

## A class of the program

A class joins with the line `using families = sgcl::families<family::weak_container<T>>;` after its first
`public:`, `key_pointer` and the methods of the contract; deriving `mixin::weak_container<C>` gives it `contains`
over its `count`. A type the program cannot change joins through one specialization of `family_traits`, the one
place that knows its spelling.

## Satisfied by

- [weak_map](../weak_map/README.md), [weak_multimap](../weak_multimap/README.md), [weak_set](../weak_set/README.md),
  [concurrent::weak_map](../../concurrent/weak_map/README.md), [concurrent::weak_set](../../concurrent/weak_set/README.md).

Not by a container keyed by weak pointers (`map<weak_ptr<T>, U>`), which keeps its dead entries as keys, nor by
a [weak_ptr](../weak_ptr/README.md), nor by [expiry_queue](../expiry_queue/README.md), nor by
[concurrent::intern](../../concurrent/intern/README.md), a pool of values held weakly and keyed by their contents,
nor by a class of the program's with the same members and no declaration.

## Example

```cpp
#include <sgcl/concurrent.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

struct Session {
    int id;
};

// Any weak container: the entries counted, the dead ones not yet erased included
size_t entries(const req::declares<family::weak_container<>> auto& table) {
    return table.size();
}

int main() {
    tracked_ptr s = make_tracked<Session>(1);
    weak_set<Session> open;
    open.insert(s);
    concurrent::weak_map<Session, int> hits;
    hits.try_emplace(s, 3);
    println("{} {}", entries(open), entries(hits));
    println("{} {}", req::declares<concurrent::weak_set<Session>, family::weak_container<Session>>,
            req::declares<map<weak_ptr<Session>, int>, family::weak_container<>>);
}
```

Output:

```text
1 1
true false
```

## See also

- [The families](README.md)
- [mixin::weak_container](../mixin/weak_container/README.md): the provider, the member it gives
- [container_adapter](container_adapter.md): the other family of core without the iteration of the ranges
- [req::declares](../req/declares.md)
