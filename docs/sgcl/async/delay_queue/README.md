[sgcl](../../README.md) › [async](../README.md)

# sgcl::async::delay_queue\<T\>

```cpp
#include <sgcl/async/delay_queue.h>   // or <sgcl/async.h>

namespace sgcl::async {
    template<class T>
    class delay_queue {
    public:
        using families = sgcl::families<family::receiver>;

        class key;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::async::delay_queue<T>` holds elements that come out at their time: [insert](insert.md) puts an element in with
a time (a point, or a duration from now) and gives a [key](../delay_queue-key.md) to it; [reset](reset.md) moves its
time, [remove](remove.md) takes it back before it is due, and [receive](receive.md) gives the next element whose time
has come, waiting for it as a [channel](../channel/README.md)'s receive waits — in a task by `co_await`, on a thread by
`.wait()`, or as a case of a [select](../select.md) ([on_receive](on_receive.md)). It is tokio's `DelayQueue` and
Java's `DelayQueue`: the timeouts of many connections, the entries of a cache that expire, the retries of many
requests, each a key the program keeps and resets, with one timer under all of them rather than one per element. Go has
no such type: a program there keeps a `container/heap` of its own and one `time.Timer` over it.

The time is the core's [clock](../../core/clock/README.md), the monotonic clock, or a
[manual_clock](../manual_clock/README.md) installed by a test. Elements due at the same time come out in the order
they were inserted (a [reset](reset.md) counts as an insert again). [close](close.md) ends the queue: no insert
after it, the elements already due are still received, then every receive gives `nullopt`.

## Rules

- A handle: one word, a tracked word to the queue's state, which copies share; `==` says whether two are the same
  queue. The constructor makes the state; there is no empty queue. A task takes it by value.
- A queue takes part in the atomics by its word ([atomic](../../core/atomic-handle/README.md)),
  `atomic<async::delay_queue<T>>` and `atomic_ref<async::delay_queue<T>>`, compared by identity.
- Many tasks and threads insert, reset, remove and receive at once: the queue has one lock, held for O(log n) steps
  of a call, O(n) for a [close](close.md). An element's move runs under it, so a `T` whose move constructor uses the
  same queue waits on itself. Nothing managed is made under it (a destructor the collector runs may close the queue,
  and a collection an allocation waits for would wait for that destructor): the room a call needs is made with the
  lock let go of, and the call looks at the queue again under the next hold.
- The queue's timer holds it weakly: a queue that no handle and no waiting receiver holds is the collector's with its
  elements, before their time comes. A receiver that waits holds the queue through its operation, so the timer still
  serves it.
- [receive](receive.md) returns an [operation](../operation/README.md), carried out by `co_await` in a task or by
  `.wait()` on a thread ([README: Waiting operations](../README.md#waiting-operations)); [try_receive](try_receive.md)
  never waits.
- A key is valid until its element comes out or is removed; a key used after that is refused (`reset` gives `false`,
  `remove` and `deadline` nothing), never taken for another element's.
- In a destructor the collector runs (a member of garbage, a local of an abandoned task), on a queue that dies in the
  same sweep, every call behaves as on a closed queue and reads nothing of its state
  ([the rules of core](../../core/README.md#the-rules), rule 5).

## How it works

The times are a 4-ary min-heap of entries — the time, a sequence number that breaks ties, the element's slot — over a
table of slots: each slot holds its element's place in the heap and a generation, so that [reset](reset.md) and
[remove](remove.md) find the element at once and move it up or down the heap in O(log n). A key is the slot and its
generation: the generation steps up each time the slot is freed, so a key of an element that left names no other one
(until one slot was reused 2^32 times). The free slots are a list through the slot table itself, with no table of
their own.

One timer serves the queue, armed for the earliest time not yet due. An insert or a reset that makes an earlier time
moves that timer to the new time in the timers' heap, logarithmic in the timers of that heap under its lock, with no
allocation and no cancelled timer left behind; a move to a later time does not touch it (the timer fires, finds
nothing due and the queue arms a timer for the new earliest time). A new timer, one managed object of about 64 bytes,
is armed only when the queue has none in the heap: for its first time, once the last one has fired, or when the one
armed is still on its way into the heap (made by another call that has not yet put it there), which cannot be moved
and is cancelled instead, staying in its heap until that heap's next sweep of the cancelled ones; a new timer is made
after the queue's lock is let go of and published under a short hold of it again, unless an earlier one was armed
meanwhile. The timer
holds the queue by a weak pointer: when it fires it holds the queue for its call, and when the queue is gone it calls
nothing. A queue dropped with elements far ahead is collected as any unreachable object is (one already old at a full
collection), and its timer, cancelled then, leaves the timers' heap at their next sweep of the cancelled ones rather
than at its time. A start of the timer thread that the system refuses (`std::system_error`, the process at its limit
of threads) loses nothing and throws out of no operation of the queue: [insert](insert.md), [reset](reset.md), a
receive and [try_receive](try_receive.md) go on as if the thread had started, and the queue's timer, a new one or one
moved earlier, stays armed in the timers' heap, never cancelled, until the next timer armed in the program starts the
thread; a receiver waiting for the elements due meanwhile is served then. After
[the end of the program](../README.md#the-rules) begins (a static's destructor after `main` returned), the queue arms
no timer: what is due is taken, and an element due later never comes out. A thread's wait on the queue then ends as
on a closed queue: a [receive](receive.md) by `.wait()` (and so the range-for) that finds nothing due, and a
thread's [select](../select.md) with the queue's [on_receive](on_receive.md) among its cases and none that can be
served (the first delay queue's case in the select's order), give the elements due and then `nullopt`, the queue left open (`closed()` false, its elements kept, counted by `size()`). A
task's receive or select stays suspended, as every task waiting then does, and a thread already parked in a receive or
a select when the end begins stays parked, as a thread's timer wait does. Telling the end costs one load of the
runtime's state on the way to the park, nothing on the way that takes a due element. When an element falls due — by the timer,
or at once for an insert or a reset at a time already passed — it is handed to a waiting receiver the way a channel
hands a sent element: the receivers wait on a list as a channel's do (the same protocol, which is what makes
[on_receive](on_receive.md) a case of a select), and the serving side makes a waiting task ready on the scheduler or
wakes a waiting thread. The serving side hands out up to 16 elements a hold of the lock and wakes their receivers
after it, then holds it again for the next ones. A receiver it cannot take at once — a [select](../select.md) still
registering its cases, or a select's case another channel holds for a moment — ends the hold: the serving side waits
for it with the lock let go of, then serves it first at the next hold, or, when no due element is left for it by
then, puts it back at the end of the receivers' list. On a thread that sweeps (an insert or a reset made by a
destructor the collector runs) a select still registering is never waited for, since its next case's push may wait
for that very collection: it is marked and left, the element stays due, and the select, which publishes itself only
when no mark came, looks again and takes it. A [close](close.md) treats a registering select so on every thread. A
served receiver is held over its element's move alone (given the element, or the exception its move threw, kept
with no allocation) and let go of under the lock; its wake and a receiver put back come after. That exception is kept
in the receiver's waiter as the channel's waiters keep it ([channel](../channel/README.md#rules)): until the receiver
reads it after its wake, or, for a task never resumed, until the collector frees the waiter.

Costs: insert, reset, remove and a receive of a due element are O(log n) under the queue's lock, with no allocation
but the growth of the tables (the elements of a `T` that may hold a tracked word lie in managed blocks of doubling
size, each made with the lock let go of and published by the next hold, no element ever moving, a block made while
a slot was freed kept for the next new slot; one block at a time, the other inserts that need it waiting for it, as
they would wait for the lock); an insert or a reset that
makes the earliest time earlier moves the timer, and makes a new one only when the last one has fired or is still on
its way into the heap. The earliest time is read in constant time. A [close](close.md) is
O(n): one pass finds the elements not yet due, which
are moved out and destroyed after the lock, and one more makes the heap again over the due ones. Per element the queue keeps its heap entry
(16 bytes), its slot (8 bytes) and the element: a trivially copyable `T` as its bytes, any other `T` in an
`optional<T>` (in managed blocks when `T` may hold a tracked word: the first of 16 entries of at most 256 bytes,
fewer of a larger entry and at least one, each next one twice the one before, and past the first an index of the
blocks, one word of 24 bytes a block for every block a queue may have, made with the second block: 768 bytes for
strings as allocated). The tables are plain memory grown by
doubling, from 256 KiB on pages of their own that go back to the system as soon as they are let go of; the heap's
room is halved when a quarter of it is used, and every table is let go of when the queue is empty, but the first
managed block, kept for the next insert: as its size class gives it, under twice the bytes asked for with its
16-byte header, so under 544 bytes for an entry (`optional<T>`) of up to 256 bytes (352 bytes for strings) and
under twice one entry and its header for a larger one; the index goes with the blocks past the first. A million
elements of `uint64_t` cost 32 bytes each. A receiver that waits costs its waiter, one managed object, as a channel's.

A [channel](../channel/README.md) is the choice for elements due at once in the order they were sent; a
[debounce](../debounce/README.md) or a [throttle](../throttle/README.md) for one call put off; [after](../after.md) or
[sleep](../sleep.md) for one wait. A delay queue pays for its heap only where many timed elements are kept and changed.

## Template parameters

| Parameter | Description |
|---|---|
| `T` | The type of the elements: an object type that is move-constructible. |

## Member types

| Type | Definition |
|---|---|
| `value_type` | `T` |
| [key](../delay_queue-key.md) | the key of an inserted element, a slot and its generation |
| `iterator` | an input iterator that receives at the first look at an element, equal to `std::default_sentinel` once the queue is closed and drained ([begin](begin.md)) |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](delay_queue.md) | makes a queue, or another handle of the same queue |
| `(destructor)` | lets go of the handle; the state is the collector's once no handle and no waiting receiver holds it (the timer holds it weakly) |
| [operator=](operator_assign.md) | makes the handle one of another queue |

#### Modifiers

| Function | Description |
|---|---|
| [insert](insert.md) | puts an element in, due at a time or after a duration |
| [reset](reset.md) | moves an element's time |
| [remove](remove.md) | takes an element back before it comes out |
| [close](close.md) | no more inserts; the due elements still received |

#### Operations

| Function | Description |
|---|---|
| [receive](receive.md) | receives the next due element, waiting for one |
| [try_receive](try_receive.md) | receives a due element if one is there |
| [on_receive](on_receive.md) | a case of a select served by a due element or by the close |

#### Iterators

| Function | Description |
|---|---|
| [begin](begin.md) | receives the first due element, for a range-for on a thread |
| [end](end.md) | the end of a range-for, `std::default_sentinel` |

#### Lookup

| Function | Description |
|---|---|
| [deadline](deadline.md) | the time of an element |
| [next](next.md) | the earliest time held |

#### Capacity

| Function | Description |
|---|---|
| [empty](empty.md) | checks whether the queue holds no element |
| [size](size.md) | the number of elements, due or not |

#### Observers

| Function | Description |
|---|---|
| [closed](closed.md) | checks whether the queue is closed |

## Non-member functions

| Function | Description |
|---|---|
| [operator==, operator!=](operator_cmp.md) | checks whether two handles are of the same queue |

## Complexity

- [insert](insert.md), [reset](reset.md), [remove](remove.md), a receive of a due element: logarithmic in the number
  of elements; amortized constant growth of the tables.
- [deadline](deadline.md), [next](next.md), [size](size.md), [closed](closed.md): constant.
- [close](close.md): linear in the elements held, those not yet due each destroyed.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;
using namespace std::chrono_literals;

int main() {
    async::delay_queue<string> timeouts;
    timeouts.insert("c", 30ms);
    auto a = timeouts.insert("a", 10ms);
    timeouts.insert("b", 20ms);
    timeouts.reset(a, 40ms);  // a's time moved past c's

    for (int i : range(3)) {
        println("{}", timeouts.receive().wait());
    }
}
```

Output:

```text
"b"
"c"
"a"
```

## See also

- [channel](../channel/README.md): elements due as they are sent
- [select](../select.md): a wait on a queue and other cases at once
- [debounce](../debounce/README.md), [throttle](../throttle/README.md), [after](../after.md): one timed call or wait
- [manual_clock](../manual_clock/README.md): the clock of a test
- [README: Handles](../README.md#handles), [README: Waiting operations](../README.md#waiting-operations)
- [family::receiver](../family/receiver.md): the family it declares
