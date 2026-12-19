[sgcl](../../../README.md) › [concurrent](../../README.md) › [mixin](../README.md) › [bounded_queue](README.md)

# sgcl::concurrent::mixin::bounded_queue\<D\>::empty

```cpp
bool empty() const noexcept(noexcept(std::declval<const D&>().size()));
```

Checks whether the ring holds an element: its size against zero —
[bounded_queue::size](../../bounded_queue/size.md), [spsc_queue::size](../../spsc_queue/size.md). Any thread may ask,
in a `spsc_queue` too.

## Parameters

None.

## Return value

`true` when the size was zero, `false` otherwise.

## Complexity

Constant.

## Exceptions

What the class's `size()` throws; none in the rings of the module, whose `size()` is noexcept.

## Notes

Under concurrent pushes and pops the answer is of the moment of the loads of the size and may be stale when it
returns: a consumer takes an element with `try_pop`, whose answer is the element itself, rather than with `empty`
and then a pop. In a `bounded_queue` a cell whose element threw in its constructor counts in the size until a
consumer has passed it ([try_push: Exceptions](try_push.md#exceptions)), and `empty` is `false` meanwhile.

## Example

```cpp
#include <sgcl/concurrent.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    concurrent::bounded_queue<int> numbers(4);
    println("{}", numbers.empty());

    numbers.push(7);
    println("{}", numbers.empty());

    numbers.try_pop();
    println("{}", numbers.empty());
}
```

Output:

```text
true
false
true
```

## See also

- [full](full.md): checks whether the ring holds as many elements as it has cells
- [bounded_queue::size](../../bounded_queue/size.md), [spsc_queue::size](../../spsc_queue/size.md): the number of
  elements
- [sgcl::concurrent::mixin::bounded_queue\<D\>](README.md)
