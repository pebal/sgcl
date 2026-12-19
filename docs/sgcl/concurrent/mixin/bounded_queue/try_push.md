[sgcl](../../../README.md) › [concurrent](../../README.md) › [mixin](../README.md) › [bounded_queue](README.md)

# sgcl::concurrent::mixin::bounded_queue\<D\>::try_push

```cpp
template<class E = D>
    requires std::same_as<E, D>
bool try_push(const typename E::value_type& value)                             // (1)
    noexcept(std::is_nothrow_copy_constructible_v<typename E::value_type>);
template<class E = D>
    requires std::same_as<E, D>
bool try_push(typename E::value_type&& value)                                  // (2)
    noexcept(std::is_nothrow_move_constructible_v<typename E::value_type>);
```

Appends an element at the end of the ring when there is room, and returns at once when there is none: the ring's
`try_emplace` of the value — [bounded_queue::try_emplace](../../bounded_queue/try_emplace.md),
[spsc_queue::try_emplace](../../spsc_queue/try_emplace.md), where the cell is won, the element constructed in it and
published.

1. Appends a copy of `value`.
2. Appends `value`, moved.

- (1–2) In a [spsc_queue](../../spsc_queue/README.md) the producer's alone, one thread at a time; in a
  [bounded_queue](../../bounded_queue/README.md) any thread's. A template over the class alone, `E` being `D`, so
  that the parameter names `D`'s `value_type` only at a call, where `D` is complete: it is called as a plain
  function, `ring.try_push(v)`. A class without `try_emplace(value) -> bool` is refused at its first object, by a
  message that names it ([the provider's rules](README.md#rules)).

## Parameters

| Parameter | Description |
|---|---|
| `value` | the value of the element to append |

## Return value

`true` when the element was appended, `false` when the ring was full. On `false`, (2) has not moved from `value`.

## Complexity

Constant; in a `bounded_queue`, plus the retries of a lost compare-exchange when other producers push at once.

## Exceptions

What the copy or the move constructor of the element throws; none when it is noexcept. In a `spsc_queue` the tail
moves and the cell is published only once the element is there: the ring is as it was. In a `bounded_queue` the
position is won before the element is constructed, so the cell is published without an element, which the consumer
that reaches it releases and passes over; the ring is as it was, except that the cell counts in
[size](../../bounded_queue/size.md), and `empty` is `false`, until a consumer has passed it.

## Notes

In a `bounded_queue` it never waits: it returns after its own steps and the retries of exchanges other producers
won, with a backoff after a lost exchange, and an element it appends takes effect at the compare-exchange on the
enqueue position; wait-free in a `spsc_queue`, no compare-exchange. A ring is full for a push when the cell at its
position is not yet released: in a `bounded_queue` a consumer that has won that cell and is still moving its
element out counts, so `try_push` may return `false` after `size` has dropped below the capacity and later pops
have returned. That `false` is the state of the cell, not of the ring, and is not linearizable; it lasts the
element's move and destruction and one store, or as long as that consumer is off its processor
([bounded_queue: How it works](../../bounded_queue/README.md#how-it-works)). The blocking `push` waits for
room instead.

## Example

```cpp
#include <sgcl/concurrent.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    concurrent::bounded_queue<string> names(2);
    string first = "Ada";
    println("{}", names.try_push(first));
    println("{}", names.try_push("Grace"));
    println("{}", names.try_push("Linus"));  // the ring of two is full

    println("{}", *names.try_pop());
    println("{}", names.try_push("Linus"));
    println("{}", names.size());
}
```

Output:

```text
true
true
false
Ada
true
2
```

A value moved in only when there is room:

```cpp
#include <sgcl/concurrent.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    concurrent::spsc_queue<string> pipe(1);
    string a = "first", b = "second";
    println("{}", pipe.try_push(std::move(a)));
    bool pushed = pipe.try_push(std::move(b));  // full: b keeps its value
    println("{} '{}'", pushed, b);
    println("{}", *pipe.try_pop());
}
```

Output:

```text
true
false 'second'
first
```

## See also

- [bounded_queue::try_emplace](../../bounded_queue/try_emplace.md), [spsc_queue::try_emplace](../../spsc_queue/try_emplace.md):
  the element constructed in place, and how the cell is won
- [bounded_queue::push](../../bounded_queue/push.md), [spsc_queue::push](../../spsc_queue/push.md): wait for room
- [full](full.md): checks whether the ring is full
- [sgcl::concurrent::mixin::bounded_queue\<D\>](README.md)
