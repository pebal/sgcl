[sgcl](../../README.md) › [concurrent](../README.md)

# sgcl::concurrent::counter

```cpp
#include <sgcl/concurrent/counter.h>   // or <sgcl/concurrent.h>

namespace sgcl::concurrent {
    class counter;
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::concurrent::counter` is a count many threads add to at once, Java's `LongAdder`: the requests and the bytes of
a server, the events of a log, the base of a metric. An atomic counter that 24 threads add to is one cache line
passed between their cores on every add; here the adds go to cells of their own, each a cache line wide, and
[value](value.md) sums the cells. Go has no counterpart in its library; an `atomic.Int64` is what its programs use.

Until two adds collide there are no cells: the count is one word, added to with a compare-exchange, as cheap as an
atomic add. The first add that loses one makes the cells for good, as many as the processor has threads (a power of
two, up to 64), each on a line of its own. A thread takes a cell by an index of its own, given out in turn the first
time it counts and kept for its life, so up to that many threads, the scheduler's workers among them, each add to a
line no other thread writes. The adds are relaxed: a count, not a synchronization.

## Rules

- A counter is an object, not a handle: it is neither copied nor moved, as `atomic` is not. Threads and tasks reach
  it through the object that holds it.
- Every member may be called from any thread at any time. [value](value.md) is the sum at no single moment while adds
  go on, as `LongAdder.sum()` is; [reset](reset.md) takes each cell's count with an exchange, and an add made during it
  is counted in what it returns or in what follows, never lost.
- The count wraps in two's complement, as `atomic<int64_t>::fetch_add` does: [add](add.md)`(INT64_MAX)` and then
  `add(1)` leave −9223372036854775808, `INT64_MIN`, and [sub](sub.md)`(INT64_MIN)` adds `INT64_MIN`, the number
  that is its own negation. No add is checked, and none is undefined: the adds, the sum of [value](value.md) and the
  sum [reset](reset.md) takes are computed in `uint64_t` and read back as `int64_t`, on every path.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](counter.md) | makes a counter at zero |

#### Modifiers

| Function | Description |
|---|---|
| [add](add.md) | adds to the count |
| [sub](sub.md) | subtracts from the count |
| [operator+=, operator-=](operator_arith.md) | adds, subtracts |
| [operator++, operator--](operator_inc.md) | adds one, subtracts one |
| [reset](reset.md) | takes the count and starts again from zero |

#### Observers

| Function | Description |
|---|---|
| [value](value.md) | the sum of the adds |
| [cells](cells.md) | the cells the adds are spread over |

## Complexity

An add: a compare-exchange on the one word before the cells exist, then a relaxed atomic add on the thread's cell. A
value or a reset: linear in the cells, at most 64.

## Example

```cpp
#include <sgcl/concurrent.h>
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <thread>
#include <vector>

using namespace sgcl;

struct stats {
    concurrent::counter requests;
    concurrent::counter bytes;
};

int main() {
    tracked_ptr s = make_tracked<stats>();
    std::vector<std::thread> threads;
    for (int t : range(8)) {
        threads.emplace_back([&s] {
            for (int i : range(100000)) {
                ++s->requests;
                s->bytes += 512;
            }
        });
    }
    for (auto& t : threads) {
        t.join();
    }
    println("{} requests, {} bytes", s->requests.value(), s->bytes.value());
}
```

Output:

```text
800000 requests, 409600000 bytes
```

## See also

- [atomic](../../core/atomic.md): one word, for a value that is also read often
- [count_min_sketch](../count_min_sketch/README.md): counts per key
- [hyperloglog](../hyperloglog/README.md): the distinct keys counted
