[sgcl](../../README.md) › [concurrent](../README.md) › [spsc_queue](README.md)

# sgcl::concurrent::spsc_queue\<T\>::try_emplace

```cpp
template<class... A>
bool try_emplace(A&&... a) noexcept(std::is_nothrow_constructible_v<T, A...>);
```

The producer's. Appends an element constructed in place from `a...` when there is room: `T(std::forward<A>(a)...)`
in the cell at the tail. When the queue is full, nothing is constructed.

The push looks at the sequence of the cell at the tail: when it is the position, the consumer has taken the
element of the lap before and the cell is free; the push constructs the element there, moves the tail past it and
publishes the cell. When the cell still holds the element of the lap before, the queue is full and nothing is
constructed.

## Parameters

| Parameter | Description |
|---|---|
| `a` | the arguments the element is constructed from |

## Return value

`true` when the element was appended, `false` when the queue was full.

## Complexity

Constant.

## Exceptions

What the constructor of `T` throws; none when it is noexcept. The tail moves and the cell is published only once the element is there: the
queue is as it was.

## Notes

Called by the producer alone, one thread at a time; a second producer is a data race on the tail. Wait-free: a
load of the tail, the producer's own word, a load of the cell's sequence and two stores, no compare-exchange.
The push reads no word of the consumer's: the cell's sequence says whether it is free. After publishing, it wakes
the consumer when the consumer waits in [pop](pop.md) on that cell, and only then.
[try_push](../mixin/bounded_queue/try_push.md) is this function with the value as its argument. The blocking
[push](push.md) has no emplacing form: construct the element and push it, or loop on `try_emplace`.

## Example

```cpp
#include <sgcl/concurrent.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

struct Reading {
    string sensor;
    double value;
};

int main() {
    concurrent::spsc_queue<Reading> readings(2);
    println("{}", readings.try_emplace("left", 20.5));
    println("{}", readings.try_emplace("right", 21.0));
    println("{}", readings.try_emplace("top", 19.5));

    while (auto r = readings.try_pop()) {
        println("{} {}", r->sensor, r->value);
    }
}
```

Output:

```text
true
true
false
left 20.5
right 21
```

## See also

- [try_push](../mixin/bounded_queue/try_push.md): appends a copy or a moved value
- [push](push.md): waits for room
- [sgcl::concurrent::spsc_queue\<T\>](README.md)
