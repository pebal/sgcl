[sgcl](../../README.md) › [async](../README.md)

# sgcl::async::broadcast\<T\>

```cpp
#include <sgcl/async/broadcast.h>   // or <sgcl/async.h>

namespace sgcl::async {
    template<class T>
    class broadcast;
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::async::broadcast<T>` is a channel every subscriber receives every value from: tokio's `broadcast`, Kotlin's
`SharedFlow`, the event bus of a user interface. A [channel](../channel/README.md) hands each element to one receiver; here
`b.send(v)` goes to every [subscription](../broadcast-subscription/README.md) alive, each reading at its own pace from one ring
shared by all: the sender's position and a cursor per subscription. A subscription made later starts at the position
of its making and sees what is sent from then on. The ring holds `capacity` values, rounded up to a power of two: a
subscription that falls further behind loses the oldest, its next receive is the oldest still there, and
[lagged()](../broadcast-subscription/lagged.md) says how many were lost before it (tokio's `Lagged(n)`, as a count
beside the value rather than an error in its place). A value stays in the ring until every subscription alive at its
send has passed it, or until it is lapped, and is let go of then: a `tracked_ptr` value is held exactly that long,
and a subscription dropped counts itself off the values it has not passed. [close](close.md) ends every
subscription: what was sent is still received, then nothing. A subscription is received from the three ways of the
module: a thread blocks on `s.receive().wait()`, a task writes `co_await s.receive()` and holds no thread, a
[select](../select.md) takes `s.on_receive(f)` as a case; a send never waits.

## Rules

- A `broadcast` is neither copyable nor movable. A subscription is movable, not copyable; the ring outlives the
  `broadcast` object while a subscription holds it.
- `T` is copied to every subscription.
- A send never waits and never fails but for the close: a value nobody subscribes to is dropped, and a subscription
  that does not read is lapped, never a brake on the sender (Go's channel and tokio's `mpsc` apply back-pressure,
  tokio's `broadcast` does not).
- Each subscription is read by one thread or task at a time, its cursor being its own; many threads and tasks may
  send at once.
- The order is the order of the sends: each subscription sees every value it does not lose in that order.
- `capacity` is rounded up to a power of two, at least 1. Up to 4095 subscriptions at once
  ([subscribe](subscribe.md) throws `length_error` beyond), and up to 2^52 values over the life of a
  broadcast: at a hundred million sends a second, a bus runs for over a year.
- A sender takes a position only when its slot is free for that lap, the position a ring before it committed, so the
  senders run at most a ring ahead of the commit point. A sender that finds them a ring ahead waits holding no
  position: it pauses for 16 rounds of the exponential backoff (`config::backoff_max`), then gives up its processor
  at every round, so a sender the system took off its core gets one back. Only a sender between the reservation of
  its position and its store holds up the others, the readers of that position and the senders a lap behind it, and
  only for those few instructions; a reader waiting for such a commit pauses and then yields the same way. Nothing
  else in the broadcast waits for anything but a value.
- In a destructor the collector runs (a member of garbage, a local of an abandoned task), on a broadcast that dies in
  the same sweep, every operation touches nothing of its state and wakes no one: a send gives `false`, as on a closed
  broadcast, a close does nothing, `subscribe()` gives an empty subscription, and the queries answer closed, no
  subscribers or a capacity of 0; a subscription's operations as [its page](../broadcast-subscription/README.md) says.
  No `if_alive()` is needed ([the rules of core](../../core/README.md#the-rules), rule 5).

## How it works

One word holds the positions reserved so far and the number of subscriptions together, so that a send takes the
next position and the count of the subscriptions that will read it in one compare-exchange, made once the slot of
that position is free for its lap, and a subscription takes its cursor and counts itself in with another: the count on a value is exact, and the value's node lets the value go when
the count reaches zero. The slots of the ring hold the values' nodes by atomic tracked pointers: a reader loads the
node, copies the value out of it and counts itself off, and a sender overwriting the slot meanwhile frees nothing
(the node is the collector's when nothing holds it), which is what lets readers read a slot no lock protects
([README: Lock-free containers](../../concurrent/README.md#lock-free-containers)). Senders publish in order: a second
word counts the positions committed, advanced by whichever sender finds the next slot stored (a sender that stored
ahead of a slower one leaves its commit to that one), so that a reader waits for a position by its commit alone.

The wait of a receive is kept with the subscription (tokio's shape, the waker in the receiver): the position it waits
for, its task's frame or its thread's park word, and a link in the list of subscriptions the senders walk. A receive
that finds nothing registers the position and looks once more; the sender that commits past it walks the
subscriptions and claims each registration behind the commit with a compare-exchange, so that each subscriber waiting
is woken once; nothing is allocated and no list shared by every waiter is pushed on per value. The tasks one walk
claims go to the scheduler's queues together, with one worker woken for them. A thread looks for the next commit for
a few microseconds before it parks, as the queues of the concurrent module do, since a sender at work is nanoseconds
from it. The threads one walk finds parked are linked into a chain through their subscriptions' records, and the
sender wakes the heads of up to four parts of it itself, the parts as even as they come. A thread woken with a part
of n threads first wakes the thread at the middle of its part, which takes the second half, then the middle of what
is left, down to itself, and then reads its value. Waking a parked thread is a system call, the longest step of a
send that wakes threads: the sender makes at most four of them, whatever the number of threads parked, and each
thread woken at most log2(n), the threads making the rest in parallel. Measured (medians, a load of about 25 on 24
cores): a send that finds 64, 16 or 4 threads parked costs its sender 23, 13 and 12 µs, where a sender that woke
every thread itself spent 284, 64 and 11, and the last thread has the value about as soon as before, after 264, 94
and 24 µs against 298, 89 and 22. Where the subscribers outnumber the cores, tasks are the better receivers: a thread
without a core parks and is woken by a system call, while the tasks share the workers and one walk hands them all to
the scheduler at once.

A select case keeps a round of its own, a channel of signals closed by the commit of the position it waits for,
since a case must be served with a value and a registration kept with a subscription could be a stale one.

## Template parameters

| Parameter | Description |
|---|---|
| `T` | The type of the values: a copy-constructible object type, copied to every subscription (a `static_assert` says so otherwise). A `tracked_ptr` is the usual `T`. |

## Member types

| Type | Definition |
|---|---|
| `value_type` | `T` |
| `size_type` | `size_t` |
| [subscription](../broadcast-subscription/README.md) | a receiver with a cursor of its own into the ring |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](broadcast.md) | makes a broadcast with a ring of a capacity |
| `(destructor)` | lets go of the ring, which the subscriptions alive keep |

#### Operations

| Function | Description |
|---|---|
| [subscribe](subscribe.md) | a subscription starting at the next value sent |
| [send](send.md) | sends a value to every subscription, without waiting |
| [close](close.md) | ends every subscription |

#### Observers

| Function | Description |
|---|---|
| [closed](closed.md) | checks whether the broadcast is closed |
| [capacity](capacity.md) | the number of values the ring holds |
| [subscribers](subscribers.md) | the number of subscriptions alive |

## Complexity

- A send: the allocation of the value's node, a load and a compare-exchange, a store, the commit, and a walk over the
  subscriptions, a load each; linear in the number of subscriptions. Waking the subscribers it finds parked costs the
  sender at most four system calls, whatever their number, and each thread woken at most log2(n) more for the n
  threads of its part; the tasks it wakes go to the scheduler together, with one worker woken.
- A receive that finds its value: constant, a copy of the value. A subscriber that finds several values waiting takes
  them without a wake between, so a bus that sends in bursts pays the wake once per burst per subscriber.
- A subscription dropped counts itself off the values still in the ring, at most the capacity, whatever its lag.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

struct Message {
    int number;
};

using Bus = async::broadcast<tracked_ptr<Message>>;

async::task<int> count_all(Bus::subscription messages) {
    int count = 0;
    while (co_await messages.receive()) {  // no thread held between messages
        ++count;
    }
    co_return count;
}

async::task<int> sum_all(Bus::subscription messages) {
    int sum = 0;
    while (auto m = co_await messages.receive()) {
        sum += (*m)->number;
    }
    co_return sum;
}

int main() {
    Bus bus(16);
    async::task<int> counter = async::spawn(count_all(bus.subscribe()));
    async::task<int> summer = async::spawn(sum_all(bus.subscribe()));
    for (int n : range(1, 11)) {
        bus.send(make_tracked<Message>(n));  // to both, without waiting
    }
    bus.close();  // what was sent is still received, then nothing
    println("{} messages", counter.wait());
    println("sum {}", summer.wait());
}
```

Output:

```text
10 messages
sum 55
```

## See also

- [subscription](../broadcast-subscription/README.md): the receiving side
- [channel](../channel/README.md): one receiver per element, and back-pressure
- [select](../select.md): a subscription's receive as a case
- [event](../event/README.md): one signal, to any number of waiters
- [task](../task/README.md), [scheduler](../scheduler/README.md): the tasks that receive and where they run
