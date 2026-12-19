[sgcl](../../README.md) › [async](../README.md) › [delay_queue](README.md)

# sgcl::async::delay_queue\<T\>::receive

```cpp
auto receive() const noexcept;
```

Receives the next element whose time has come, waiting for one. The call makes an [operation](../operation/README.md)
that does nothing yet; carried out, the receive takes the earliest element when it is due, or waits until one is due
(by the queue's timer, or by an insert or a reset of a time already passed) or the queue is closed.

A task writes `co_await q.receive()`: it is suspended while the receive waits, with no thread held, and resumed on a
worker by the side that hands it the element — the timer's thread, or the thread of the insert. A thread writes
`q.receive().wait()` and blocks ([README: Waiting operations](../README.md#waiting-operations)). A closed queue gives
the elements due at the close, then nothing at once.

## Parameters

None.

## Return value

An [operation](../operation/README.md) that gives, both by `co_await` in a task and by `.wait()` on a thread, an
`optional<T>` with the element, or `nullopt` once the queue is closed and holds no element due. On a thread, once
[the end of the program](../README.md#the-rules) has begun, `.wait()` gives `nullopt` also when the queue is open and
holds no element due: no timer fires any more, and the queue stays open ([How it works](README.md#how-it-works)); a
task's `co_await` stays suspended then.

## Complexity

Logarithmic in the number of elements when an element is due: a pop off the heap. A receive that waits allocates its
waiter, one managed object, as a channel's receive does.

## Exceptions

- The call: none.
- Carried out: what the move constructor of `T` throws; none when it is noexcept. The element whose move threw is
  lost; the queue is otherwise as it was. A receive that waits throws what the move of its element into it threw,
  made by the side that served it.

## Notes

`while (auto v = co_await q.receive())` is the loop of a task over a queue; a thread has the range-for
([begin](begin.md)) besides `while (auto v = q.receive().wait())`. A debug build asserts on an operation made and never
carried out. `.wait()` is never written in a task, where it would hold a worker from every other task.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;
using namespace std::chrono_literals;

async::task<> expire(async::delay_queue<string> sessions) {
    while (auto id = co_await sessions.receive()) {  // suspended until one is due
        println("expired {}", *id);
    }
}

int main() {
    async::delay_queue<string> sessions;
    auto expiring = async::spawn(expire(sessions));
    sessions.insert("s2", 20ms);
    sessions.insert("s1", 10ms);
    async::sleep(40ms).wait();
    sessions.close();
    expiring.wait();
}
```

Output:

```text
expired s1
expired s2
```

## See also

- [try_receive](try_receive.md): receives only what is due
- [on_receive](on_receive.md): a receive as a case of a select
- [begin](begin.md): the range-for of a thread
- [sgcl::async::delay_queue\<T\>](README.md)
