[sgcl](../../README.md) › [async](../README.md)

# sgcl::async::channel\<T\>

```cpp
#include <sgcl/async/channel.h>   // or <sgcl/async.h>

namespace sgcl::async {
    template<class T>
    class channel {
    public:
        using families = sgcl::families<family::receiver>;
    };

    template<>
    class channel<void> {
    public:
        using families = sgcl::families<family::receiver>;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::async::channel<T>` is the channel of Go: a queue with the synchronization of both ends. A channel of
capacity *n* buffers *n* elements; one of capacity 0 buffers none, and a send waits until a receive takes the
element, so that the pair is a meeting of the two sides (a rendezvous) and not a delivery to a buffer. A receive on
an empty channel waits, a send on a full one waits: a producer ahead of its consumer stops (back-pressure).
[close](close.md) ends the stream: what was sent is still received, then every receive gives nothing at
once and every send gives `false`; a range-for over the channel runs until then.

The waiting is done by a thread, on an atomic of its own, or by a coroutine: `co_await ch.receive()` and
`co_await ch.send(v)` suspend the coroutine, its frame held by a waiter on the channel's list of waiters, and the
send or the receive that serves it hands it to the [scheduler](../scheduler/README.md), which runs it on a worker; the
serving thread returns at once. A [select](../select.md) waits on several channels at once, each through a case
([on_receive](on_receive.md), [on_send](on_send.md)).

The buffer is a ring without a lock, the bounded queue of Vyukov
([bounded_queue](../../concurrent/bounded_queue/README.md)): an array of slots made once, a sequence number per slot,
one compare-exchange per send or receive and no allocation per element. The ring has a power of two of slots, at
least the capacity, and the capacity is enforced apart (a channel of 3 has a ring of 4). The lists of waiters are
[concurrent::queue](../../concurrent/queue/README.md)s, and every waiter is a managed object: nothing in the channel
takes a lock, nothing frees anything, and a waiter that was cancelled or served is reclaimed by the collector
([README: Lock-free containers](../../concurrent/README.md#lock-free-containers)). A rendezvous has a small ring too,
through which a waiting sender's element passes to the receiver that serves it, so that waiting senders are served in
their order. A buffered channel keeps a count of the entries of each list beside it, so that a send that has pushed
and a receive that has popped, with nobody waiting, which is the common case, look at one word rather than at the
head of a queue; a rendezvous, which serves every element through the lists, keeps none.

What differs from Go: a send to a closed channel gives `false` where Go panics, a receive from a closed and drained
one gives an empty `optional` where Go gives the zero value and `false`, and there is no nil channel: every channel
is made by its constructor. `size()` and `capacity()` are Go's `len` and `cap`.

## Rules

- A channel is a handle: one word, a tracked word to the channel's state (the ring, the lists), which copies share;
  `==` says whether two are the same channel. It is made by the constructor, `channel<T> ch;` a rendezvous and
  `channel<T> ch(n)` a buffer of *n*; there is no empty channel. A task takes it as a parameter by value,
  `async::task<> worker(async::channel<Job> jobs)`, the copy keeping the channel for as long as the task runs.
- [send](send.md) and [receive](receive.md) return an [operation](../operation/README.md), carried out by
  `co_await` in a task or by `.wait()` on a thread ([README: Waiting operations](../README.md#waiting-operations)).
  They wait only for the other side; [try_send](try_send.md) and [try_receive](try_receive.md) never
  wait for the other side to come, but may wait for a thread inside one step of its own: a waiter they serve that is
  still registering (a coroutine's, or a select's case, a task's or a thread's) or that another taker holds for a
  moment, and for `try_receive` on a closed channel a send that took its slot before the close. At a slot whose send or receive has not ended they answer
  that there is no room or nothing to take although later sends or receives have returned. Nothing of the channel
  takes a lock (a wake that finds the scheduler's workers stopped starts them under the scheduler's lock); a step
  that waits for another thread lasts a few instructions and the element's own move or destruction, or as long as
  that thread is off its processor ([How it works](#how-it-works)).
- Elements are delivered in the order each sender sent them; between senders sending at the same moment the order
  is theirs.
- A coroutine that awaits a channel must have a managed frame (a [task](../task/README.md), or a promise derived from
  `managed_frame`; a `static_assert` says so otherwise), so that the tracked pointers of its frame are roots while it
  waits ([README: Coroutines](../README.md#coroutines)). The channel's waiter holds the frame for the length of the
  wait, so a task nobody holds may wait.
- A coroutine's waiter is on the list before the coroutine looks at the channel one last time (for a send or a
  receive that came meanwhile), and is published to the serving side only after that look: nothing serves it before,
  so the coroutine cannot be resumed, finished and its channel destroyed while the look still reads it. A thread's
  wait has no such window, since the thread blocks and its channel stays. The thread that serves a coroutine's wait
  makes it ready on the scheduler and goes on; a worker runs the coroutine.
- A send to a closed channel gives `false`; a send waiting when the channel closes gives `false` with its element
  undelivered. A second `close()` does nothing.
- What a move of `T` threw on the serving side reaches the waiting side as that exception itself, kept in its waiter
  from the throw until the waiting thread or task reads it after its wake and rethrows it. A task that is woken and
  never resumed keeps it until the collector frees the waiter, and that sweep destroys the exception object on the
  collector's thread. So a move of `T` must not throw an exception that holds a root (a `root_ptr`, a `box`, a
  `box_ptr`, as `bad_expected_access` keeps its error) reaching back to the task that awaits the element: while the
  waiter keeps it, the task and the exception keep each other for good. And the destructor of an exception type that
  a move of `T` throws follows the rules of a destructor the collector runs ([the rules of
  core](../../core/README.md#the-rules)).
- In a destructor the collector runs (a member of garbage, a local of an abandoned task), on a channel that dies in
  the same sweep, every operation touches nothing of its state and wakes no one: a send, blocking or not, gives
  `false` at once and a receive nothing, as on a closed channel, a select serves its case at once as a closed
  channel's, a close does nothing, and the queries answer empty, closed or zero (`capacity()` too). No `if_alive()` is
  needed ([the rules of core](../../core/README.md#the-rules), rule 5).

## How it works

Nothing of the channel takes a lock (a wake of a task that finds the scheduler's workers stopped, after
[scheduler::stop](../scheduler/stop.md), starts them under the scheduler's own lock), and senders do not hold up
senders nor receivers receivers: a lost compare-exchange on the ring is another's won slot. The ring is where one
side waits for the other: a receive waits for the send of the slot at the head, and a send for the receive of the
slot at the tail a lap before. While that thread is between its compare-exchange and its store (a sender's move of
the element in; a receiver's move of it out and its destruction; or its time off the processor), a receive finds
nothing there, `try_receive` answering nothing and `receive` waiting, although later sends may have put their
elements in and returned; a send finds no room, although later receives may have returned. Those answers of
`try_receive` and `try_send` are the state of one slot, not of the channel, and are not linearizable. A `receive`
that finds nothing, or a `send` no room, registers as a waiter, and the other side wakes it after its store.

Five more steps wait for another thread that is inside one step of its own, spinning a few rounds and then yielding
to the system, never parking:

- a receive or a `try_receive` on a closed channel, for a slot a send took before the close and has not yet written;
- a send or a receive, the try forms included, that serves a coroutine's waiter or a select's case (a task's or a
  thread's) still registering (between its push on the list and its publication), for that waiter's owner to publish
  it;
- a take from a list of waiters, for an entry the sweep of the dead waiters holds for its look;
- a `close`, for a [select](../select.md)'s case another taker has claimed;
- a send or a receive, the try forms included, that meets a waiter another taker holds (a select's case taken
  through another of its channels, or a waiter another send or receive of this channel is serving), until that taker
  serves it or puts it back: a take that put it back and went on would leave its element in the buffer with the
  select waiting on, once the other taker let the case go.

Each lasts a few instructions and the element's own move or destruction (for a select's case in a delay queue's
hand, a hold of that queue's lock), or as long as the thread waited for is off its processor; no side waits for
another while it holds a waiter itself, so two never wait for each other. A side that serves or closes a waiter holds it over the move of its element alone: it writes what the
waiter reads after its wake (the element, or the exception its move threw, kept as the caught exception itself, with
no allocation) and lets the waiter go before what allocates or waits (the wake of its task, a waiter put back, the
refill of the buffer from the waiting senders): nothing that waits for a waiter in another's hand waits for a
collection. One case is left to the element itself: an element whose move makes managed memory, at the memory
ceiling, waits for a collection inside that hold, and a close, or a send or a receive (the try forms included), that a
destructor of that collection's sweep makes on the channel and that meets the held waiter waits for the hold. A thread
that sweeps cannot give up instead: the element it would leave in the buffer would be lost to the select, as above. An element whose move allocates nothing managed never does: a handle, a string, a
vector move by copying words; a `root_ptr`, whose move takes a cell, is such an element.

A select's registration is longer than a waiter's: between its first case's push and its publication lie the pushes
of its other cases, each a node of a list (managed memory), and at the memory ceiling such an allocation waits for a
full collection ([collector](../../core/collector/README.md#the-memory-limit)). A `close` never waits for a select
that registers, nor does a send or a receive on a thread that sweeps (a destructor the collector runs): it marks the
select and leaves its case, and the select, which publishes itself only when no such mark came, looks at its
channels again and finds the close, or the element the send put in the buffer. A close before the select's look is
seen by the look; one after the publication serves the case as any close does. So a destructor the collector runs
that closes a live channel, or sends into one, never waits for a select whose next push waits for that collection. A
send on such a thread into a rendezvous whose only receiver is a select still registering finds no receiver
(`try_send` gives `false`).

## Template parameters

| Parameter | Description |
|---|---|
| `T` | The type of the elements: an object type that is move-constructible; the overloads that take a `const T&` copy it. `channel<void>` is a [specialization](#specializations). |

## Member types

| Type | Definition |
|---|---|
| `value_type` | `T` |
| `size_type` | `size_t` |
| `iterator` | an input iterator that receives at the first look at an element, equal to `std::default_sentinel` once the channel is closed and drained ([begin](begin.md)) |
| `receive_op` | the awaiter of a receive in a task ([receive](receive.md)) |
| `send_op` | the awaiter of a send in a task ([send](send.md)) |
| `receive_case<F>` | a receive case of a select ([on_receive](on_receive.md)) |
| `send_case<F>` | a send case of a select ([on_send](on_send.md)) |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](channel.md) | makes a channel, or another handle of the same channel |
| `(destructor)` | lets go of the handle; the state is the collector's once no handle holds it |
| [operator=](operator_assign.md) | makes the handle one of another channel |

#### Operations

| Function | Description |
|---|---|
| [send](send.md) | sends an element, waiting for room or for a receiver |
| [try_send](try_send.md) | sends an element if it can without waiting for a receiver |
| [receive](receive.md) | receives an element, waiting for one |
| [try_receive](try_receive.md) | receives an element if one is there |
| [close](close.md) | ends the stream |

#### Select cases

| Function | Description |
|---|---|
| [on_receive](on_receive.md) | a case of a select served by an element or by the close |
| [on_send](on_send.md) | a case of a select served when the element is delivered |

#### Iterators

| Function | Description |
|---|---|
| [begin](begin.md) | receives the first element, for a range-for |
| [end](end.md) | the end of a range-for, `std::default_sentinel` |

#### Capacity

| Function | Description |
|---|---|
| [empty](empty.md) | checks whether no element is in the buffer and no sender waits |
| [size](size.md) | the number of elements in the buffer |
| [capacity](capacity.md) | the number of elements the buffer holds; 0 for a rendezvous |

#### Observers

| Function | Description |
|---|---|
| [closed](closed.md) | checks whether the channel is closed |

## Non-member functions

| Function | Description |
|---|---|
| [operator==, operator!=](operator_cmp.md) | checks whether two handles are of the same channel |

## Specializations

`channel<void>` is a channel of signals: it carries nothing but the fact of a send, for a signal of readiness or a
cancellation. Its [send](send.md), [try_send](try_send.md), [on_send](on_send.md) take no
element, its [receive](receive.md) gives `true` for a signal and `false` once the channel is closed and
drained, [try_receive](try_receive.md) whether a signal was there, and the body of its
[on_receive](on_receive.md) takes no argument and is called for a signal and for the close alike. It has no
`iterator`, `begin`, `end`, `send_op`, `receive_case` or `send_case`; the rest (`close`, `closed`, `capacity`,
`size`, `empty`, `==`, the constructors and the assignments) is the primary's.

## Complexity

- A send or a receive that does not wait: constant, one compare-exchange on the ring, and no allocation; plus the
  wake of a waiter it serves.
- A send or a receive that waits: one managed object, the waiter, pushed on a list.
- `close`: linear in the number of waiters, each woken.

A channel of a capacity up to 8 of small elements (a slot of at most 64 bytes, a rendezvous included) has its ring
in its state: one managed object for the channel. A larger ring is an array of its own.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

async::task<> produce(async::channel<int> numbers) {  // by value: the same channel
    for (int i : range(1, 6)) {
        co_await numbers.send(i);  // suspends while the buffer is full
    }
    numbers.close();
}

async::task<> square(async::channel<int> numbers, async::channel<int> squares) {
    while (auto n = co_await numbers.receive()) {
        co_await squares.send(*n * *n);
    }
    squares.close();  // numbers closed and drained: the stream ends downstream
}

int main() {
    async::channel<int> numbers(2);
    async::channel<int> squares;  // a rendezvous
    async::go(produce(numbers));
    async::go(square(numbers, squares));

    vector<int> received;
    for (int s : squares) {  // the thread waits until squares is closed
        received.push_back(s);
    }
    println("{}", received);
}
```

Output:

```text
[1, 4, 9, 16, 25]
```

## See also

- [select](../select.md): a wait on several channels at once
- [receive_channel](../receive_channel/README.md): the receiving end alone, for a function that only receives
- [broadcast](../broadcast/README.md): every subscriber receives every value
- [promise](../promise/README.md), [event](../event/README.md): a completion set once
- [concurrent::queue](../../concurrent/queue/README.md): the lists of waiters;
  [concurrent::bounded_queue](../../concurrent/bounded_queue/README.md): a ring without the waiting
- [task](../task/README.md), [scheduler](../scheduler/README.md): the tasks that await a channel and what runs them
- [README: Handles](../README.md#handles), [README: Waiting operations](../README.md#waiting-operations)
- [family::receiver](../family/receiver.md): the family it declares
