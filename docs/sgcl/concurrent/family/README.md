[sgcl](../../README.md) › [concurrent](../README.md) › family

# sgcl::concurrent::family

```cpp
#include <sgcl/concurrent/family.h>   // namespace sgcl::concurrent::family; or <sgcl/concurrent.h>

namespace sgcl::concurrent::family {
    template<class T = void> struct queue;           // push(v), pop(), try_pop(), empty(), size()
    template<class T = void> struct bounded_queue;   // try_emplace(v), try_push(v), capacity(), full();
                                                     // implies queue<T>
    template<class T = void> struct associative;     // begin(), end(), find(k), contains(k), count(k),
                                                     // insert(v), emplace(v), erase, clear(), size(), empty()
    template<class T = void> struct lookup;          // try_emplace(k, x), value_or(k, x);
                                                     // implies associative<T>
    struct sketch;                                   // add(key): a uint64_t, a string_view, a span<const byte>;
                                                     // merge(s), clear(), clone(), to_bytes(),
                                                     // static from_bytes(bytes)
}
```

The families of concurrent say which structures of the module do one thing with one meaning: the queues shared by
any number of threads, whose `pop` waits for an element and returns it, the rings among them, the lock-free maps
and sets, the maps among them read by their key, and the sketches many threads add keys to at once. A **family** is
a declaration and a contract, never a base class ([the families of core](../../core/family/README.md)): its tag is an
empty type in `sgcl::concurrent::family`, and a class says which families it belongs to in one line in its body:

`using families = sgcl::families<concurrent::family::queue<T>>;`

Each tag carries its contract, the members the family requires of the full class, and a function that takes any
member asks for the declaration and the contract together, [req::declares](../../core/req/declares.md). Membership
is nominal: a class with the methods and no line is not a member, and one that lists a family without its members
is refused where it is passed, the error saying that the family's contract is not met. The four families of
containers are **kinded**, as core's are: `queue<int>` holds for a queue of `int` (its `value_type`),
`associative<pair<const K, T>>` for a map and `associative<K>` for a set (the element `begin()` gives), and `queue<>`
for any queue. `sketch` has no kind: every sketch takes the same keys.

Two families **imply** another of the module: a class that lists [bounded_queue](bounded_queue.md) is a
[queue](queue.md) by that line, and one that lists [lookup](lookup.md) an [associative](associative.md) container,
each meeting the implied contract too. No tag implies one of core's, and none has a value: all five are
**static**. An element is pushed, a key looked up or added one at a time, and every member is the library's or the
program's own class, which a function takes whole and calls by name; the class's own method is the one that runs, a
static call, and nothing is made at the call.

Two **providers** ([the mixins of concurrent](../mixin/README.md)) are where shared code lives:
[mixin::bounded_queue](../mixin/bounded_queue/README.md), `try_push`, `empty` and `full` of a ring over its own
`try_emplace`, `size` and `capacity`, and [mixin::lookup](../mixin/lookup/README.md), `value_or` of a map over its
own `find`. A class derives one and keeps the line that declares its family; the provider declares nothing. The
other three families have no provider: a list of nodes, a ring of cells or a heap under a lock, a split-ordered list
or a skip list, and the bits, counters or registers of a sketch are each its member's own algorithm.

## The rules

- **One line declares.** A class lists every family of concurrent it belongs to in its own `using families =
  sgcl::families<…>;`, after its first `public:`, and has the contract's members under the contract's names. The
  line is an alias, not a base: it adds no subobject, changes no size and no layout (a sketch stays one word, a hash
  map three), and costs nothing at run time.
- **The static form.** A function over any member takes the full class:
  `req::declares<concurrent::family::queue<>> auto&` where it pushes, pops, inserts, erases or adds, since those
  change the object, and `const req::declares<concurrent::family::lookup<>> auto&` where it only looks up or walks.
  A function that names the class twice, a sketch's `S::from_bytes`, writes
  `template<class S> requires req::declares<S, concurrent::family::sketch>`.
- **The cost is the class's.** A call through the family's form is a static call of the class's own method or of
  its provider's, inline where that one is: nothing is made, kept or looked up at the call.
- **No value.** Nothing in the library keeps a member whose type it does not know: the queues of
  [async](../../async/README.md) are `concurrent::queue`s by their type, and a structure shared by threads has one
  place, reached by reference.
- **A class of the program.** A class joins a family by the line and the contract's members, with or without the
  provider; every function of the form above takes it then as it takes the library's. A type the program cannot
  change joins through one specialization of `sgcl::family_traits<T>` with its `families` line.
- **A derived class** inherits the line of its base: it is a member where it still meets the contract. A class
  derived from a queue, a ring or a map is one.
- **Two meanings of a queue.** The queues here wait in `pop` for an element and return it; core's adapters remove
  the next element in `pop`, return nothing and never wait
  ([family::container_adapter](../../core/family/container_adapter.md)). Neither family takes the other's members.
- **Not the ranges of core.** The maps and sets of the module declare none of core's families: their walk is weakly
  consistent, `begin()` and `empty()` of the hash ones are not constant after erasures, and core's
  [lookup](../../core/family/lookup.md) gives a pointer into the map, which keeps nothing once another thread erases the
  element. They stay ranges of `std` (`std::ranges::forward_range`), so a range-for and the algorithms of
  `std::ranges` walk them.
- **Written with `concurrent::`.** The tags stand in `sgcl::concurrent::family` and the providers in
  `sgcl::concurrent::mixin`, beside core's `sgcl::family` and `sgcl::mixin`: under `using namespace sgcl;` they are
  `concurrent::family::queue` and `concurrent::mixin::lookup`, while a bare `family::` is core's. A file that also
  writes `using namespace sgcl::concurrent;` finds a bare `family::` and `mixin::` ambiguous, and writes them in
  full.
- **A test** checks membership with `static_assert(req::declares<T, concurrent::family::queue<>>)`, and its negation
  for a type outside the family: a class with the methods and no line, a class with the line and a member missing.

## Families

The tags of concurrent, each with its page: the contract as a table, the provider, the members, and the form a
function and a test take.

| Family | Header | Description |
|---|---|---|
| [associative](associative.md) | `family.h` | a lock-free map or set shared by any number of threads, walked weakly consistently: `map`, `set`, `sorted_map`, `sorted_set` |
| [bounded_queue](bounded_queue.md) | `family.h` | a queue of a fixed number of cells, a ring: `bounded_queue`, `spsc_queue`; the provider `mixin::bounded_queue` |
| [lookup](lookup.md) | `family.h` | a lock-free map read by its key, the value out as a copy: `map`, `sorted_map`; the provider `mixin::lookup` |
| [queue](queue.md) | `family.h` | a queue shared by threads, whose `pop` waits for an element and returns it: `queue`, `stack`, `priority_queue`, `bounded_queue`, `spsc_queue` |
| [sketch](sketch.md) | `family.h` | a sketch of a stream of keys many threads add to at once, a handle: `bloom_filter`, `count_min_sketch`, `hyperloglog` |

## What each class declares

| Class | Declares |
|---|---|
| [bloom_filter](../bloom_filter/README.md), [count_min_sketch](../count_min_sketch/README.md), [hyperloglog](../hyperloglog/README.md) | `sketch` |
| [bounded_queue\<T\>](../bounded_queue/README.md), [spsc_queue\<T\>](../spsc_queue/README.md) | `bounded_queue<T>`, and so `queue<T>` |
| [map\<Key, T, Hash, KeyEqual\>](../map/README.md), [sorted_map\<Key, T, Compare\>](../sorted_map/README.md) | `lookup<pair<const Key, T>>`, and so `associative<pair<const Key, T>>` |
| [queue\<T\>](../queue/README.md), [stack\<T\>](../stack/README.md), [priority_queue\<T, Compare\>](../priority_queue/README.md) | `queue<T>` |
| [set\<Key, Hash, KeyEqual\>](../set/README.md), [sorted_set\<Key, Compare\>](../sorted_set/README.md) | `associative<Key>` |

The weak containers, [weak_map](../weak_map/README.md) and [weak_set](../weak_set/README.md), declare core's
[family::weak_container](../../core/family/weak_container.md), with the sequential ones, and the module's
[error](../error/README.md) core's [family::error](../../core/family/error.md), the family of the library's errors. Of no
family, each for its reason: a [cache](../cache/README.md), whose entries keep a time to live and a weight, an
[intern](../intern/README.md) pool, whose values are found by their contents and held weakly, a
[counter](../counter/README.md), an exact count without keys, and a [copy_on_write](../copy_on_write/README.md), a
value replaced whole.

## See also

- [req::declares](../../core/req/declares.md): the concept that asks for a family
- [the families of core](../../core/family/README.md): the model, `families` and `family_traits`
- [the mixins of concurrent](../mixin/README.md): the two providers
- [sgcl::concurrent](../README.md)
- `tests/concurrent/families.cpp`: every member, the families both ways, every operation through the family's form
