[sgcl](../../README.md) › [async](../README.md) › [delay_queue](README.md)

# sgcl::async::delay_queue\<T\>::remove

```cpp
optional<T> remove(const key& k) const;
```

Takes the element `k` names out of the queue before it comes out, and gives it back: a request answered before its
timeout. The key is spent. The timer is not armed again: when the element was the earliest, the timer fires at its
time, finds nothing due and arms itself for the next one.

## Parameters

| Parameter | Description |
|---|---|
| `k` | the key [insert](insert.md) gave |

## Return value

The element, or `nullopt` when `k` names none: it came out, was removed, or is the default key.

## Complexity

Logarithmic in the number of elements. The tables are let go of when the queue becomes empty (the first managed
block kept, under 544 bytes for an entry, `optional<T>`, of up to 256 bytes), and the heap's room halved when a quarter of it is
used.

## Exceptions

What the move constructor of `T` throws.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;
using namespace std::chrono_literals;

int main() {
    async::delay_queue<int> timeouts;
    auto request = timeouts.insert(17, 1s);
    println("{}", timeouts.remove(request));  // answered in time
    println("{} {}", timeouts.remove(request), timeouts.size());
}
```

Output:

```text
17
nullopt 0
```

## See also

- [reset](reset.md): the element kept, its time moved
- [sgcl::async::delay_queue\<T\>](README.md)
