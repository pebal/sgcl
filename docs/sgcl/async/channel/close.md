[sgcl](../../README.md) › [async](../README.md) › [channel](README.md)

# sgcl::async::channel\<T\>::close

```cpp
void close() const;
```

Closes the channel: the end of the stream. Every sender waiting is woken and gets `false` with its element
undelivered, and every later send gives `false`. A send at the same moment as the close is ordered by it: before
it, and its element is received, or after it, and it gives `false`; never `true` with its element left behind. Every
receiver waiting is woken and gets an element sent before the close that was still being moved in, if there is one,
nothing otherwise. What is in the buffer, those elements too, is still received, then every receive gives nothing
at once. A select case on the channel is served at once from then
on ([on_receive](on_receive.md), [on_send](on_send.md)); a select still registering its cases is not waited for, but
marked, and looks at the channel again before it waits ([select](../select.md)), so that a close a destructor the
collector runs makes never waits for a select whose registration waits for that collection. A second `close()` does
nothing, and so does a close by a
destructor the collector runs (a local of an abandoned task, a member of garbage) on a channel that dies in the same
sweep: its waiters die with it, and none is woken.

The same for `channel<void>`.

## Parameters

None.

## Return value

None.

## Complexity

Linear in the number of waiters, each woken. A case of a select that another channel is serving at that moment is
waited for, the few steps until it is served or put back (the move of its element); a case of a select still
registering is not waited for.

## Exceptions

`std::system_error` when the close wakes a waiting task and the wake starts the scheduler's workers, one of which
cannot be started. It comes after every waiter is woken: the channel is closed, and a task the workers could not take
runs at their next start.

## Notes

The closing side is the sending one, as in Go: a receiver learns of the end by the empty `optional`, a range-for
by its end. A send to a closed channel is not an error here (Go panics): it gives `false`.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

async::task<int> count(async::channel<int> numbers) {
    int n = 0;
    while (co_await numbers.receive()) {
        ++n;
    }
    co_return n;  // woken by the close
}

int main() {
    async::channel<int> numbers;
    async::task<int> counting = async::spawn(count(numbers));
    for (int i : range(3)) {
        numbers.send(i).wait();
    }
    numbers.close();
    numbers.close();  // nothing
    println("{} received", counting.wait());
    println("{} {}", numbers.closed(), numbers.send(3).wait());
}
```

Output:

```text
3 received
true false
```

## See also

- [closed](closed.md): checks whether the channel is closed
- [receive](receive.md), [send](send.md): what they give on a closed channel
- [sgcl::async::channel\<T\>](README.md)
