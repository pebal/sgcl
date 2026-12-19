[sgcl](../../README.md) › [concurrent](../README.md) › mixin

# sgcl::concurrent::mixin

```cpp
#include <sgcl/concurrent/mixin/bounded_queue.h>   // namespace sgcl::concurrent::mixin; or <sgcl/concurrent.h>
#include <sgcl/concurrent/mixin/lookup.h>          // namespace sgcl::concurrent::mixin; or <sgcl/concurrent.h>
```

The structures of concurrent that offer the same operations with the same meaning form families
([the families of concurrent](../family/README.md)): the queues shared by threads, the rings among them, the
lock-free maps and sets, the maps among them read by their key, and the sketches. A **mixin** of concurrent is a
**provider**: a base class its members name themselves as the argument of
(`class spsc_queue : public mixin::bounded_queue<spsc_queue<T>>`), which carries the methods whose body is the same
in every member, once — `try_push`, `empty` and `full` of a ring, `value_or` of a map. It is the pattern of the
[mixins of core](../../core/mixin/README.md) and of [async](../../async/mixin/README.md): a flat CRTP base, no
virtual method, no state.

A provider declares nothing: the class lists its family in its own line,
`using families = sgcl::families<concurrent::family::bounded_queue<T>>;`, and that line, with the contract, is what
a function asks for ([req::declares](../../core/req/declares.md)). The other three families —
[queue](../family/queue.md), [associative](../family/associative.md), [sketch](../family/sketch.md) — have no
provider: every body follows its member, a list of nodes, a ring of cells or a heap under a lock, a split-ordered
list or a skip list, the bits, counters or registers of a sketch. The weak containers of the module derive core's
[mixin::weak_container](../../core/mixin/weak_container/README.md), with the sequential ones.

## The rules

- A provider is a base of the class it names, `D`, reaches the class through `self()`, a cast of itself to `D`, and
  calls `D`'s members by name: [bounded_queue](bounded_queue/README.md) the ring's `try_emplace`, `size` and
  `capacity`, [lookup](lookup/README.md) the map's `find` and `end`.
- **What the class gives is checked at its first object.** The provider's default constructor, which every constructor
  of the class runs but a defaulted copy or move (the first object is never one), checks it where the class is complete,
  with the return types it deduces: a class that lacks what its provider calls is refused at its first object, a
  `constinit` one or one made in a constant expression too, by a message naming the missing member and the family's
  contract. `value_or` by a key of another type checks the map's `find` with that key at its call.
- **The class's own method wins.** A class whose own form is better hides the provider's with a member of the same
  name, as C++ hides a base's name: a ring with its own `full()` keeps it, and the provider's `try_push` and `empty`
  serve it beside.
- **A carried method calls the member's own.** `try_push` is the ring's `try_emplace`, `empty` and `full` its `size`
  against zero and against its `capacity`, `value_or` the map's `find` and a copy: inline, and as `noexcept` as what
  they call. A call through a provider is a static call.
- **An empty base.** A member keeps its size, its layout and its manners: a ring and a map stay as non-copyable and
  non-movable as they were.
- **Nothing taken by value.** The provider's default constructor is public, `constexpr` and `noexcept`, and its copy
  constructor and assignment protected, so that a provider is never copied apart from its class.
- **A derived class** derives the provider through its base and inherits the base's line: it is a member of the
  family, and the provider's methods serve it.
- **Written with `concurrent::`.** The providers stand in `sgcl::concurrent::mixin`, beside core's `sgcl::mixin`:
  under `using namespace sgcl;` they are `concurrent::mixin::lookup`, while a bare `mixin::lookup` is core's. A file
  that also writes `using namespace sgcl::concurrent;` finds a bare `mixin::` ambiguous, and writes
  `concurrent::mixin::` in full.
- The library writes the bases one per line, in alphabetical order of the provider's name.

## Mixins

| Mixin | Header | Description |
|---|---|---|
| [bounded_queue](bounded_queue/README.md) | `sgcl/concurrent/mixin/bounded_queue.h` | `try_push` of a copy or a moved value, `empty`, `full` of a ring, over the class's `try_emplace`, `size` and `capacity`; the provider of [family::bounded_queue](../family/bounded_queue.md) |
| [lookup](lookup/README.md) | `sgcl/concurrent/mixin/lookup.h` | `value_or`, by the key type and by a key of another type, over the class's `find` and `end`; the provider of [family::lookup](../family/lookup.md) |

## Who derives what

| Class | Mixin | What it gives the class |
|---|---|---|
| [bounded_queue](../bounded_queue/README.md) | bounded_queue | `try_push(v)`, `empty()`, `full()`; its own `try_emplace`, `size`, `capacity` |
| [map](../map/README.md) | lookup | `value_or(k, x)`; its own `find`, `end`, `try_emplace` |
| [sorted_map](../sorted_map/README.md) | lookup | `value_or(k, x)`; its own `find`, `end`, `try_emplace` |
| [spsc_queue](../spsc_queue/README.md) | bounded_queue | `try_push(v)`, `empty()`, `full()`; its own `try_emplace`, `size`, `capacity` |

## See also

- [the families of concurrent](../family/README.md): the contracts, and what each class declares
- [the mixins of core](../../core/mixin/README.md): the same pattern for the containers, and
  [mixin::weak_container](../../core/mixin/weak_container/README.md), which the weak containers of the module derive
- [sgcl::concurrent](../README.md)
- `tests/concurrent/families.cpp`: every member, the families both ways, the sizes, the providers' form and methods
