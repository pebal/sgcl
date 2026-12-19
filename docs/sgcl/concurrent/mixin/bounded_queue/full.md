[sgcl](../../../README.md) › [concurrent](../../README.md) › [mixin](../README.md) › [bounded_queue](README.md)

# sgcl::concurrent::mixin::bounded_queue\<D\>::full

```cpp
bool full() const noexcept(noexcept(std::declval<const D&>().size())
                           && noexcept(std::declval<const D&>().capacity()));
```

Checks whether the ring holds as many elements as it has cells: its size against its capacity —
[bounded_queue::capacity](../../bounded_queue/capacity.md), [spsc_queue::capacity](../../spsc_queue/capacity.md).
Any thread may ask, in a `spsc_queue` too.

## Parameters

None.

## Return value

`true` when the size was the capacity, `false` otherwise.

## Complexity

Constant.

## Exceptions

What the class's `size()` and `capacity()` throw; none in the rings of the module, whose `size()` and `capacity()`
are noexcept.

## Notes

Under concurrent pushes and pops the answer is of the moment of the loads of the size and may be stale when it
returns: a producer appends with [try_push](try_push.md), whose `false` is the answer, rather than with `full` and
then a push.

## Example

```cpp
#include <sgcl/concurrent.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    concurrent::spsc_queue<int> numbers(2);
    numbers.push(1);
    println("{}", numbers.full());

    numbers.push(2);
    println("{}", numbers.full());
}
```

Output:

```text
false
true
```

## See also

- [empty](empty.md): checks whether the ring holds an element
- [try_push](try_push.md): appends an element, or returns `false` when the ring is full
- [sgcl::concurrent::mixin::bounded_queue\<D\>](README.md)
