[sgcl](../../README.md) › [async](../README.md) › [delay_queue](README.md)

# sgcl::async::delay_queue\<T\>::reset

```cpp
bool reset(const key& k, time_point at) const;     // (1)
bool reset(const key& k, duration after) const;    // (2)
```

Moves the time of the element `k` names: the timeout of a connection that showed life, the expiry of an entry read
again.

1. To `at`; a point already passed makes it due now.
2. To `after` from now.

The element moves up or down the heap in its place, under the queue's lock, with no removal and no new key: `k` stays
valid. A reset counts as an insert again: among the elements of the same time it comes after those already there. A
move to an earlier time moves the queue's timer to it; a move to a later one does not (the timer fires, finds nothing
due and the queue arms a timer for the new earliest time). An element made due now goes at once to a receiver that
waits; by a destructor the collector runs, never to a [select](../select.md) still registering, which takes it at
its look.

## Parameters

| Parameter | Description |
|---|---|
| `k` | the key [insert](insert.md) gave |
| `at` | the new time |
| `after` | how long from now the new time is |

## Return value

`true`, or `false` when `k` names no element: it came out, was removed, or is the default key.

## Complexity

Logarithmic in the number of elements. A move to the new earliest time moves the queue's timer in the timers' heap,
logarithmic in the timers there, with no allocation; a new timer, one managed object, only when the queue has none in
that heap (none armed yet, or the last one fired) or the one armed is still on its way into it (that one cancelled,
left in its heap until that heap's next sweep of the cancelled ones), made after the queue's lock.

## Exceptions

None. An element made due and handed to a waiting receiver is moved for that receiver: a move of `T` that throws
there is thrown by the receive.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;
using namespace std::chrono_literals;

int main() {
    async::delay_queue<string> idle;
    auto a = idle.insert("a", 10ms);
    idle.insert("b", 20ms);
    println("{}", idle.reset(a, 30ms));  // a showed life
    println("{}", idle.receive().wait());
    println("{}", idle.receive().wait());
    println("{}", idle.reset(a, 1s));
}
```

Output:

```text
true
"b"
"a"
false
```

## See also

- [deadline](deadline.md): the element's time now
- [insert](insert.md), [remove](remove.md)
- [sgcl::async::delay_queue\<T\>](README.md)
