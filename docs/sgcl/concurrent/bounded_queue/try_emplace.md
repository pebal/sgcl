[sgcl](../../README.md) › [concurrent](../README.md) › [bounded_queue](README.md)

# sgcl::concurrent::bounded_queue\<T\>::try_emplace

```cpp
template<class... A>
bool try_emplace(A&&... a) noexcept(std::is_nothrow_constructible_v<T, A...>);
```

Appends an element constructed in place from `a...` when there is room: `T(std::forward<A>(a)...)` in the cell
at the enqueue position. When the queue is full, nothing is constructed.

The push looks at the cell at the enqueue position: when its sequence is the position, the cell is free, and the
push wins the position with a compare-exchange, constructs the element in the cell and publishes it, the sequence
stored as the position plus one. When the cell is not yet released by the consumer of the previous lap, nothing is
constructed: the queue was full, or that consumer had not finished moving its element out ([Notes](#notes)).

## Parameters

| Parameter | Description |
|---|---|
| `a` | the arguments the element is constructed from |

## Return value

`true` when the element was appended, `false` when the cell at the enqueue position was not free: the queue was
full, or the pop of that cell a lap before had not ended.

## Complexity

Constant, plus the retries of a lost compare-exchange when other producers push at once.

## Exceptions

What the constructor of `T` throws; none when it is noexcept. The cell whose position was won is published without an element and passed
over by the consumer that reaches it; the queue is as it was, except that the cell counts in [size](size.md)
until a consumer has passed it.

## Notes

It never waits: it returns after its own steps and the retries of exchanges other producers won, and an element
it appends takes effect at the compare-exchange on the enqueue position. A lost exchange, or a position found
stale because another producer won it, backs off before the retry, exponentially up to 1024 pause instructions:
at eight producers and eight consumers that turns the storm of lost exchanges into near-serial ones
([Benchmarks: The rings against the unbounded queue](../benchmarks.md#the-rings-against-the-unbounded-queue)).
[try_push](../mixin/bounded_queue/try_push.md) is this function with the value as its argument.

The queue is full for a push when the cell at its position is not yet released: a consumer that has won that cell and
is still moving its element out counts, so `try_emplace` may return `false` after [size](size.md) has dropped below
the capacity and later pops have returned. That `false` is the state of the cell, not of the queue, and is not
linearizable; it lasts the element's move and destruction and one store, or as long as that consumer is off its
processor. After publishing, the push wakes the threads waiting in [pop](pop.md) on that cell, only when a thread
waits at all: a queue nobody waits on pays no wake. The blocking [push](push.md) has no emplacing form: construct the
element and push it, or loop on `try_emplace`.

## Example

```cpp
#include <sgcl/concurrent.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

struct Job {
    string name;
    int priority;
};

int main() {
    concurrent::bounded_queue<Job> jobs(2);
    println("{}", jobs.try_emplace("backup", 2));
    println("{}", jobs.try_emplace("report", 1));
    println("{}", jobs.try_emplace("cleanup", 3));

    while (auto job = jobs.try_pop()) {
        println("{} {}", job->name, job->priority);
    }
}
```

Output:

```text
true
true
false
backup 2
report 1
```

## See also

- [try_push](../mixin/bounded_queue/try_push.md): appends a copy or a moved value
- [push](push.md): waits for room
- [sgcl::concurrent::bounded_queue\<T\>](README.md)
