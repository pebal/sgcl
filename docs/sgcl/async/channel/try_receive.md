[sgcl](../../README.md) › [async](../README.md) › [channel](README.md)

# sgcl::async::channel\<T\>::try_receive

```cpp
optional<T> try_receive() const noexcept(std::is_nothrow_move_constructible_v<T>);    // (1)
bool try_receive() const noexcept;                                                    // (2), channel<void>
```

Receives an element if one is there, without waiting for a sender to come: the first element of the buffer, with the
first waiting sender's element moved in behind it, or, when the buffer is empty, a waiting sender's element. On a
rendezvous an element is there only when a sender waits. A closed channel gives what was sent before the close, then
nothing: a send that took its place before the close and is still moving its element in is waited for, never a new
send.

1. Receives an element.
2. `channel<void>`: receives a signal.

## Parameters

None.

## Return value

- (1) The element, or `nullopt` when there was none at the head of the buffer: the channel was empty, or the send
  of that slot had not ended ([Notes](#notes)). `optional` is the alias of `std::optional`
  ([aliases](../../core/aliases.md)).
- (2) `true` when a signal was there, `false` otherwise, as (1).

## Complexity

Constant: one compare-exchange on the ring, plus the wake of the sender whose element it moved in; an empty
channel also looks at whether it is closed. On a closed channel it may wait for a send that took its place before the
close, the move of one element, holding its thread (a task's worker too) meanwhile.

## Exceptions

- (1) What the move constructor of `T` throws; none when it is noexcept.
- (2) None.

A move of `T` that throws loses the element being moved and leaves the channel otherwise as it was: its slot
of the buffer is free for the sends after it.

## Notes

`nullopt` does not tell an empty channel from a closed one: [closed](closed.md) does, and a channel closed with
elements in it still gives them. A drain after the close looks at `closed()` first and then calls `try_receive()`
until `nullopt`, which then means the channel is closed and drained: every element sent before the close was
received. A `nullopt` got before `closed()` gave `true` means no such end: a send may still have come before the
close.

On an open channel, a send that has taken the slot at the head of the buffer and not yet put its element in holds the
receives at that slot: `try_receive` answers nothing there although later sends may have put their elements in and
returned, and no receive gets past that slot until the send ends, its move of the element in and one store, or as
long as that thread is off its processor. That `nullopt` is the state of the slot, not of the channel, and is not
linearizable ([How it works](README.md#how-it-works)).

A receive that serves a waiting sender still registering (a coroutine's waiter or a select's case, a task's or a
thread's, between its push on the list and its publication) waits for that sender's owner to publish it: a few rounds
of pauses, then yields to the system ([How it works](README.md#how-it-works)). On a thread that sweeps (in a
destructor the collector runs) a select still registering is not waited for: it is left to look at the channel again,
its element still its own.
A sender that another send or receive holds at that moment (a select's case taken through another of its channels)
is waited for until that side serves it or puts it back, the move of one element. So `try_receive()` in a destructor
the collector runs waits for another thread's element move; an element whose move makes managed memory at the memory
ceiling makes that wait one for the collection the destructor runs in ([How it works](README.md#how-it-works)).

A waiting sender the receive releases (whose element it took, or moved into the buffer behind it) is woken without
throwing: when its wake cannot start the scheduler's workers, its task runs at their next start, and the receive
returns the element it took.

In a destructor the collector runs (a member of garbage, a local of an abandoned task), on a channel that dies in the
same sweep, `try_receive()` gives nothing: nothing of its state is read ([the rules of
core](../../core/README.md#the-rules), rule 5).

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    async::channel<string> words(4);
    words.send("first").wait();
    words.send("second").wait();

    while (auto w = words.try_receive()) {
        println("{}", *w);
    }
    println("{}", words.try_receive());

    async::channel<void> signals(1);
    signals.send().wait();
    bool first = signals.try_receive();
    bool second = signals.try_receive();
    println("{} {}", first, second);
}
```

Output:

```text
first
second
nullopt
true false
```

## See also

- [receive](receive.md): waits for an element
- [on_receive](on_receive.md): with `otherwise`, a receive in a select that never waits
- [try_send](try_send.md): sends without waiting for a receiver
- [sgcl::async::channel\<T\>](README.md)
