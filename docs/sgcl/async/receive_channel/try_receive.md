[sgcl](../../README.md) › [async](../README.md) › [receive_channel](README.md)

# sgcl::async::receive_channel\<T\>::try_receive

```cpp
optional<T> try_receive() const noexcept(std::is_nothrow_move_constructible_v<T>);    // (1)
bool try_receive() const noexcept;                                                    // (2), receive_channel<void>
```

Receives an element if one is there, without waiting for a sender: the channel's
[try_receive](../channel/try_receive.md).

1. Receives an element.
2. `receive_channel<void>`: receives a signal.

## Parameters

None.

## Return value

- (1) The element, or `nullopt` when there was none.
- (2) `true` when a signal was there, `false` otherwise.

## Complexity

Constant: one compare-exchange on the ring, plus the wake of the sender whose element it moved in.

## Exceptions

- (1) What the move constructor of `T` throws; none when it is noexcept.
- (2) None.

A move of `T` that throws loses the element being moved and leaves the channel otherwise as it was: its slot
of the buffer is free for the sends after it.

## Notes

`nullopt` does not tell an empty channel from a closed one: [closed](closed.md) does.

A waiting sender the receive releases (whose element it took, or moved into the buffer behind it) is woken without
throwing: when its wake cannot start the scheduler's workers, its task runs at their next start, and the receive
returns the element it took.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    async::channel<int> numbers(2);
    async::receive_channel<int> in = numbers;
    println("{}", in.try_receive());
    numbers.send(3).wait();
    println("{}", in.try_receive());
}
```

Output:

```text
nullopt
3
```

## See also

- [receive](receive.md): waits for an element
- [sgcl::async::receive_channel\<T\>](README.md)
