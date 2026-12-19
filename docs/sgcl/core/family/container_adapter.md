[sgcl](../../README.md) › [core](../README.md) › [family](README.md)

# sgcl::family::container_adapter\<T\>

```cpp
#include <sgcl/core/family.h>   // or <sgcl/core.h>

namespace sgcl::family {
    template<class T = void>
    struct container_adapter;  // an adapter of std over a container: push, pop, empty, size
}
```

An adapter of `std` over a container of the library, its elements kept in a container it holds and taken from
one end: [queue](../queue/README.md), [stack](../stack/README.md) and [priority_queue](../priority_queue/README.md).
`push` puts an element in, `pop` removes the next one and returns nothing, and never waits; `empty` and `size`
ask the container. The kind `T` is the adapter's `value_type`. Not the queues of
[concurrent](../../concurrent/README.md), whose `pop` waits for an element and returns it, a family of their own
([concurrent::family::queue](../../concurrent/family/queue.md)). The family is static: its operations are called
per element, on the library's classes and the program's, each through its own type ([the families](README.md)).

## Contract

What a function over `req::declares<family::container_adapter<>> auto&` may call; `push` and `pop` write, and a
function that only reads takes it `const` and calls `empty` and `size`:

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `container_type` | `using container_type` | The container the elements are kept in | Always | None |
| `size_type` | `using size_type` | The container's size type | Always | None |
| `value_type` | `using value_type` | The type of an element, `T` when the kind is given | Always | None |
| `empty()` | `bool empty() const` | Whether there is no element | Always | The container's own, constant |
| `size()` | `size_type size() const` | The number of elements | Always | The container's own, constant |
| `push(v)` | `void push(const value_type&)` | Puts an element in: at the back of a queue or a stack, into the heap of a priority queue | Always | The container's own; logarithmic in a priority queue |
| `pop()` | `void pop()` | Removes the next element and returns nothing; an empty adapter is a precondition broken, as in `std` | Always | The container's own; logarithmic in a priority queue |

The contract asks for no `noexcept`.

## Implications

None. An adapter does not iterate as a range of values, so it is not [enumerable](enumerable.md), as
`std::queue` has no `begin`; nothing implies it.

## Provider

[mixin::container_adapter](../mixin/container_adapter/README.md) gives a member `empty` and `size` over the
protected container `c`, inline and as `noexcept` as the container's own, allocating nothing; it looks at no
other family. A member derives it for the shared code and keeps the line that declares the family.

## Value

None. The family is static: its operations are called per element, and nothing keeps an adapter of an erased
type past the call (DESIGN 786).

## The form of a function

A function that pushes or pops takes the full class, `req::declares<family::container_adapter<>> auto&`, or with
its kind, `family::container_adapter<int>`; one that reads takes it `const`, a sink or a coroutine by value. A test
checks membership with `static_assert(req::declares<queue<int>, family::container_adapter<int>>)` and its negation
for a type outside, `static_assert(!req::declares<list<int>, family::container_adapter<>>)`.

## A class of the program

A class joins with the line `using families = sgcl::families<family::container_adapter<int>>;` after its first
`public:`, the three member types and the four methods; deriving `mixin::container_adapter<C>` gives it `empty`
and `size` over a protected container `c`. A type the program cannot change joins through one specialization of
`family_traits`, the one place that knows its spelling.

## Satisfied by

- [queue](../queue/README.md), [stack](../stack/README.md), [priority_queue](../priority_queue/README.md), over any
  container they take.

Not by the containers they sit on ([deque](../deque/README.md), [vector](../vector/README.md),
[list](../list/README.md)), nor by `std::queue` and `std::stack`, nor by a class of the program's with the same
members and no declaration, nor by the queues of concurrent.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

// Any adapter: the number of elements, and whether there are none
void show(const req::declares<family::container_adapter<>> auto& waiting) {
    println("{} {}", waiting.size(), waiting.empty());
}

int main() {
    queue<int, list<int>> fifo;
    fifo.push(4);
    stack<string> lifo;
    show(fifo);
    show(lifo);
    println("{} {}", req::declares<priority_queue<int>, family::container_adapter<>>,
            req::declares<list<int>, family::container_adapter<>>);
    println("{} {}", req::declares<queue<int>, family::enumerable<>>,
            req::declares<queue<int>, family::container_adapter<int>>);
}
```

Output:

```text
1 false
0 true
true false
false true
```

## See also

- [The families](README.md)
- [mixin::container_adapter](../mixin/container_adapter/README.md): the provider, the members it gives
- [weak_container](weak_container.md): the other family of core without the iteration of the ranges
- [req::declares](../req/declares.md)
