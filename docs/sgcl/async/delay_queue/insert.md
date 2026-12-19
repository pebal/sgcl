[sgcl](../../README.md) › [async](../README.md) › [delay_queue](README.md)

# sgcl::async::delay_queue\<T\>::insert

```cpp
key insert(T value, time_point at) const;     // (1)
key insert(T value, duration after) const;    // (2)
```

Puts an element in the queue, due at a time, and gives its [key](../delay_queue-key.md).

1. Due at `at`, a point of the core's [clock](../../core/clock/README.md); a point already passed is due now.
2. Due `after` from now: `clock::now() + after`, the end of time where the sum would pass it.

An element due now goes at once to a receiver that waits, as a sent element of a channel goes (made by a destructor
the collector runs, the insert never waits for a [select](../select.md) still registering on the queue: the element
stays due and the select's look takes it); otherwise the queue's
one timer is armed again only when the element's time is the new earliest. Elements due at the same time come out in
the order they were inserted. On a closed queue the value is dropped (destroyed on this thread, as the parameter is)
and the default key comes back, as a send on a closed channel gives `false`.

## Parameters

| Parameter | Description |
|---|---|
| `value` | the element, moved into the queue |
| `at` | when it is due |
| `after` | how long from now it is due |

## Return value

The key of the element, valid until it comes out or is removed; the default `key()` when the queue is closed.

## Complexity

Logarithmic in the number of elements: a push onto the heap; amortized constant growth of the tables. When the time
is the new earliest, the queue's timer is moved to it in the timers' heap, logarithmic in the timers there, with no
allocation; a new timer, one managed object, only when the queue has none in that heap (its first, or the last one
fired) or the one armed is still on its way into it (that one cancelled, left in its heap until that heap's next
sweep of the cancelled ones), at most one a call, made after the queue's lock. The elements of a `T` that may hold a tracked word lie in
managed blocks of doubling size: an insert whose element needs a new block makes it with the lock let go of and
publishes it under the next hold, also when a slot freed meanwhile let the insert go without it (the block is then
there for the next new slot); no element moves. One call makes a block at a time: another insert that needs it
meanwhile waits for it, as it would wait for the lock.

## Exceptions

- What the move constructor of `T` throws; the queue is left as it was.
- `length_error` past 2^31 − 1 elements held at once.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;
using namespace std::chrono_literals;

int main() {
    async::delay_queue<string> q;
    q.insert("later", 20ms);
    q.insert("sooner", sgcl::clock::now() + 10ms);
    q.insert("now", 0ms);
    for (int i : range(3)) {
        println("{}", q.receive().wait());
    }
}
```

Output:

```text
"now"
"sooner"
"later"
```

## See also

- [reset](reset.md), [remove](remove.md): the element's time moved, the element taken back
- [receive](receive.md): the element when it is due
- [sgcl::async::delay_queue\<T\>](README.md)
