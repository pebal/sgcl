[sgcl](../../README.md) › [async](../README.md) › [delay_queue](README.md)

# sgcl::async::delay_queue\<T\>::deadline

```cpp
optional<time_point> deadline(const key& k) const noexcept;
```

Returns when the element `k` names is due, a point of the core's [clock](../../core/clock/README.md), as
[insert](insert.md) or the last [reset](reset.md) set it.

## Parameters

| Parameter | Description |
|---|---|
| `k` | the key [insert](insert.md) gave |

## Return value

The time, or `nullopt` when `k` names no element.

## Complexity

Constant: the slot's place in the heap, under the queue's lock.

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
    time_point at = sgcl::clock::now() + 5s;
    auto k = q.insert(1, at);
    println("{}", q.deadline(k) == at);
    q.reset(k, at + 1s);
    println("{}", *q.deadline(k) - at == 1s);
    q.remove(k);
    println("{}", q.deadline(k).has_value());
}
```

Output:

```text
true
true
false
```

## See also

- [next](next.md): the earliest time of all
- [sgcl::async::delay_queue\<T\>](README.md)
