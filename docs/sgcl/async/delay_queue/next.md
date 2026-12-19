[sgcl](../../README.md) › [async](../README.md) › [delay_queue](README.md)

# sgcl::async::delay_queue\<T\>::next

```cpp
optional<time_point> next() const noexcept;
```

Returns the earliest time the queue holds, due or not: the time the next element comes out at, or passed for an
element due and not yet received.

## Parameters

None.

## Return value

The earliest time, or `nullopt` for an empty queue.

## Complexity

Constant: the top of the heap, under the queue's lock.

## Exceptions

None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;
using namespace std::chrono_literals;

int main() {
    async::delay_queue<int> q;
    println("{}", q.next().has_value());
    time_point now = sgcl::clock::now();
    q.insert(1, now + 3s);
    q.insert(2, now + 1s);
    println("{}", q.next() == now + 1s);
}
```

Output:

```text
false
true
```

## See also

- [deadline](deadline.md): the time of one element
- [sgcl::async::delay_queue\<T\>](README.md)
