[sgcl](../../README.md) › [async](../README.md) › [channel](README.md)

# sgcl::async::channel\<T\>::try_send

```cpp
bool try_send(const T& value) const;    // (1)
bool try_send(T&& value) const;         // (2)
bool try_send() const;                  // (3)
```

Sends an element if it can without waiting for a receiver to come: to a waiting receiver when the buffer is empty, or
into the buffer when it has room. A rendezvous has no buffer, so there a `try_send` succeeds only when a receiver
waits.

1. Sends a copy of `value`.
2. Sends `value`, moved out of it only when it is delivered.
3. `channel<void>`: sends a signal.

## Parameters

| Parameter | Description |
|---|---|
| `value` | the element to send |

## Return value

`true` when the element was delivered; `false` when the channel is closed, when the buffer is full (or the receive
of the slot at its tail, a lap before, has not ended: [Notes](#notes)), or, on a rendezvous, when no receiver waits.

## Complexity

Constant: one compare-exchange on the ring, or the take of a waiting receiver; plus its wake.

## Exceptions

- `std::system_error` when the send hands its element straight to a waiting receiver (an empty buffer, a rendezvous)
  and the wake of the receiver's task starts the scheduler's workers, one of which cannot be started.
- What the copy (1) or the move constructor of `T` throws.

A move of `T` that throws leaves the channel as it was: the element is not delivered, a receiver it was
being handed to waits on, and a slot of the buffer it was being moved into is passed over by the receives.

## Notes

(2) moves the element only when it delivers it: a `false`, whether the channel is closed, the buffer is full or no
receiver waits, leaves `value` as it was, so a move-only element can be kept or sent another way.

A receive that has taken a slot of the buffer and not yet moved its element out holds the sends at that slot a lap
later: `try_send` answers that there is no room there although later receives may have returned, for as long as that
receive takes to move the element out, destroy it in the slot and store, or as long as that thread is off its
processor. That `false` is the state of the slot, not of the channel, and is not linearizable
([How it works](README.md#how-it-works)).

A send that serves a waiting receiver still registering (a coroutine's waiter or a select's case, a task's or a
thread's, between its push on the list and its publication) waits for that receiver's owner to publish it: a few
rounds of pauses, then yields to the system ([How it works](README.md#how-it-works)). On a thread that sweeps (in a
destructor the collector runs) a select still registering is not waited for: it is left to look at the channel again,
so into a rendezvous whose only receiver is such a select `try_send(v)` gives `false`.
A receiver that another send or receive holds at that moment (a select's case taken through another of its
channels) is waited for until that side serves it or puts it back, the move of one element. So `try_send(v)` in a destructor the
collector runs waits for another thread's element move; an element whose move makes managed memory at the memory
ceiling makes that wait one for the collection the destructor runs in ([How it works](README.md#how-it-works)).

The receivers a send serves from the buffer after its element went in (waiting receivers it finds after its push: ones
that registered meanwhile, or that a slot another send had not finished held back) are woken without throwing: a
receiver whose wake cannot start the scheduler's workers runs at their next start, and the send serves the others all
the same.

In a destructor the collector runs (a member of garbage, a local of an abandoned task), on a channel that dies in the
same sweep, `try_send(v)` gives `false`, as on a closed channel: nothing of its state is read ([the rules of
core](../../core/README.md#the-rules), rule 5).

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    async::channel<int> numbers(2);
    for (int i : range(1, 4)) {
        println("{}: {}", i, numbers.try_send(i));
    }
    println("{} in the buffer", numbers.size());

    async::channel<int> meeting;  // a rendezvous, nobody receiving
    println("{}", meeting.try_send(1));

    numbers.close();
    println("{}", numbers.try_send(4));

    async::channel<void> signals(1);
    bool first = signals.try_send();
    bool second = signals.try_send();
    println("{} {}", first, second);
}
```

Output:

```text
1: true
2: true
3: false
2 in the buffer
false
false
true false
```

## See also

- [send](send.md): waits for room or for a receiver
- [on_send](on_send.md): a send as a case of a select, with `otherwise` for a poll
- [try_receive](try_receive.md): receives without waiting for a sender
- [sgcl::async::channel\<T\>](README.md)
