[sgcl](../../README.md) › [async](../README.md) › [delay_queue](README.md)

# sgcl::async::delay_queue\<T\>::on_receive

```cpp
template<class F>
auto on_receive(F f) const noexcept(std::is_nothrow_move_constructible_v<F>);
```

A receive as a case of a [select](../select.md): the case is served when the select receives a due element from this
queue, and its body `f` is called then, after the wait. A body that takes `T` is called only with an element; one that
takes `optional<T>` (one callable with it) is also called with `nullopt` once the queue is closed and holds nothing
due, and a case served by the close calls a body that takes `T` with nothing. A thread's select at
[the end of the program](../README.md#the-rules) serves the case the same way when the queue holds nothing due, the
queue left open ([select](../select.md#notes)). The receivers of a queue wait as a
channel's do, so the queue stands among channels, a stop token and timeouts in one select: the timeouts of many
connections beside their messages.

## Parameters

| Parameter | Description |
|---|---|
| `f` | the body of the case: `void(T)` or `void(optional<T>)` |

## Return value

The case, to be passed to [select](../select.md) by value. Nothing is received until the select is carried out, and a
case is for one select.

## Complexity

Constant: `f` is moved into the case.

## Exceptions

What the move constructor of `F` throws; none when it is noexcept. What the body throws when the case is served comes
out of the select.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;
using namespace std::chrono_literals;

int main() {
    async::channel<string> messages(4);
    async::delay_queue<string> timeouts;
    timeouts.insert("peer 7", 20ms);
    messages.send("hello").wait();

    for (int round : {1, 2}) {
        async::select(
            messages.on_receive([](string m) { println("message {}", m); }),
            timeouts.on_receive([](string p) { println("timeout {}", p); })).wait();
    }
}
```

Output:

```text
message hello
timeout peer 7
```

## See also

- [select](../select.md), [otherwise](../otherwise.md): the wait over the cases, and the case taken at once
- [receive](receive.md): the receive alone
- [sgcl::async::delay_queue\<T\>](README.md)
