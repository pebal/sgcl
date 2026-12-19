[sgcl](../../README.md) › [async](../README.md) › [channel](README.md)

# sgcl::async::channel\<T\>::receive

```cpp
auto receive() const noexcept;    // (1)
auto receive() const noexcept;    // (2), channel<void>
```

Receives the next element, waiting for one. The call makes an [operation](../operation/README.md) that does nothing yet;
carried out, the receive takes the first element of the buffer, moving the first waiting sender's element in behind
it so that the order of the sends holds; with the buffer empty it takes a waiting sender's element through the
buffer, or on a rendezvous through its small ring, or waits until a send comes or the channel is closed.

1. Receives an element.
2. `channel<void>`: receives a signal.

A task writes `co_await ch.receive()`: it is suspended while the receive waits, with no thread held, and resumed on
a worker by the send that serves it. A thread writes `ch.receive().wait()` and blocks
([README: Waiting operations](../README.md#waiting-operations)). A closed channel gives every element sent before the
close, then nothing at once: a send that took its place before the close and is still moving its element in is waited
for, never a new send.

## How it works

A receive that finds an element, with no waiting sender to release, takes it from the ring: no waiter, no
allocation, no system call. On a thread its `.wait()` then reads no thread-local of its own: for `channel<void>` or a
`T` without tracked pointers it reads none, and for a `T` that holds tracked pointers only what the move of `T`
reads. A receive with nothing to take registers a waiter, two managed objects (the waiter and its node in the
channel's list) each time it registers, and suspends the task, holding no thread, or parks the thread, until a send
serves it or the close ends it.

## Parameters

None.

## Return value

An [operation](../operation/README.md) that gives, both by `co_await` in a task and by `.wait()` on a thread:

- (1) an `optional<T>` with the element, or `nullopt` once the channel is closed and drained;
- (2) `true` for a signal, `false` once the channel is closed and drained.

## Complexity

Constant, one compare-exchange on the ring, when the receive does not wait; plus the wake of the sender whose
element it moved in. On a closed channel the only wait is for a send that took its place before the close, the move
of one element, with the thread (a task's worker too) held meanwhile.

## Exceptions

- The call: none.
- Carried out: (1) what the move constructor of `T` throws, none when it is noexcept: `.wait()` is then declared
  `noexcept`, and `co_await` too when the move assignment of `T` is noexcept as well (a number, a `string`);
  (2) none: by `co_await` and by `.wait()` it is declared `noexcept`.

A move of `T` that throws loses the element being moved and leaves the channel otherwise as it was: its slot
of the buffer is free for the sends after it. A receive that waits throws what the move of its element into it
threw, made by the send that served it.

## Notes

`while (auto v = co_await ch.receive())` is the loop of a task over a channel, Go's `for v := range ch`; a thread
has the range-for ([begin](begin.md)) besides `while (auto v = ch.receive().wait())`. A debug build asserts on an
operation made and never carried out. `.wait()` is never written in a task, where it would hold a worker from every
other task.

A waiting sender the receive releases (whose element it took, or moved into the buffer behind it) is woken without
throwing: when its wake cannot start the scheduler's workers, its task runs at their next start, and the receive
returns the element it took.

In a destructor the collector runs (a member of garbage, a local of an abandoned task), on a channel that dies in the
same sweep, `receive().wait()` gives nothing at once, as a closed and drained channel does: nothing of its state is
read ([the rules of core](../../core/README.md#the-rules), rule 5).

In such a destructor on a live channel, a receive never waits for a [select](../select.md) still registering its
cases: the case is marked and left, its element still its own. A sender another thread holds at that moment (a
select's case taken through another of its channels) is waited for, as on every thread, until that thread's move of
one element ends: an element whose move makes managed memory at the memory ceiling makes that wait one for the
collection the destructor runs in ([How it works](README.md#how-it-works)).

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

async::task<int> sum(async::channel<int> numbers) {
    int total = 0;
    while (auto n = co_await numbers.receive()) {  // suspended while the channel is empty
        total += *n;
    }
    co_return total;  // closed and drained
}

int main() {
    async::channel<int> numbers(4);
    async::task<int> summing = async::spawn(sum(numbers));
    for (int i : range(1, 11)) {
        numbers.send(i).wait();
    }
    numbers.close();
    println("{}", summing.wait());

    async::channel<int> left(2);
    left.send(7).wait();
    left.close();
    println("{}", left.receive().wait());
    println("{}", left.receive().wait());

    async::channel<void> done(1);
    done.send().wait();
    println("{}", done.receive().wait());
}
```

Output:

```text
55
7
nullopt
true
```

## See also

- [try_receive](try_receive.md): receives only what is there
- [on_receive](on_receive.md): a receive as a case of a select
- [begin](begin.md): the range-for of a thread
- [send](send.md), [close](close.md)
- [sgcl::async::channel\<T\>](README.md)
