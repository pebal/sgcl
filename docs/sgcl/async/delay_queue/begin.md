[sgcl](../../README.md) › [async](../README.md) › [delay_queue](README.md)

# sgcl::async::delay_queue\<T\>::begin

```cpp
iterator begin() const noexcept;
```

Returns an input iterator over the elements as they fall due, for a range-for on a thread: `for (T& v : q)` receives
an element at each turn, waiting for it as `receive().wait()` does, and ends when the queue is closed and holds nothing
due, or, once [the end of the program](../README.md#the-rules) has begun, when it holds nothing due, the queue left
open. The receive is made at the first look at the iterator (`*it`, or its comparison with [end](end.md)), so `begin()`
itself never waits. Not in a task: a task loops with `co_await q.receive()`. On a worker a build with assertions says
so at that first look, whether or not an element is due (`a range-for over a delay queue blocks the worker: co_await
q.receive() in a loop from a task`), as over a [channel](../channel/begin.md).

## Parameters

None.

## Return value

The iterator.

## Complexity

Constant; each step a receive.

## Exceptions

None. A step throws what the move constructor of `T` throws.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;
using namespace std::chrono_literals;

async::task<> close_later(async::delay_queue<int> q) {
    co_await async::sleep(30ms);
    q.close();  // the due elements stay to be received
}

int main() {
    async::delay_queue<int> q;
    q.insert(2, 20ms);
    q.insert(1, 10ms);
    auto closing = async::spawn(close_later(q));
    for (int v : q) {
        println("{}", v);
    }
    closing.wait();
}
```

Output:

```text
1
2
```

## See also

- [end](end.md)
- [receive](receive.md)
- [sgcl::async::delay_queue\<T\>](README.md)
