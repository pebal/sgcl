[sgcl](../../README.md) › [async](../README.md) › [delay_queue](README.md)

# sgcl::async::delay_queue\<T\>::try_receive

```cpp
optional<T> try_receive() const noexcept(std::is_nothrow_move_constructible_v<T>);
```

Receives the earliest element if its time has come, without waiting: a loop of the program's that runs anyway (a
frame of a game, a pass of a server's own loop) takes what is due on each turn.

## Parameters

None.

## Return value

The element, or `nullopt` when none is due (the queue empty, its earliest element not yet due, or closed and drained).

## Complexity

Logarithmic in the number of elements when one is due; constant otherwise.

## Exceptions

What the move constructor of `T` throws; none when it is noexcept. The element whose move threw is lost.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;
using namespace std::chrono_literals;

int main() {
    async::delay_queue<int> q;
    q.insert(1, 0ms);
    q.insert(2, 1h);
    println("{}", q.try_receive());
    println("{} {}", q.try_receive(), q.size());
}
```

Output:

```text
1
nullopt 1
```

## See also

- [receive](receive.md): waits for an element
- [sgcl::async::delay_queue\<T\>](README.md)
