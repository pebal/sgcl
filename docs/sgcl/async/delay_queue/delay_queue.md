[sgcl](../../README.md) › [async](../README.md) › [delay_queue](README.md)

# sgcl::async::delay_queue\<T\>::delay_queue

```cpp
delay_queue() noexcept;                            // (1)
delay_queue(const delay_queue& other) noexcept;    // (2)
```

Makes a queue, or another handle of an existing one.

1. An empty, open queue: its state made on the managed heap here, its tables empty until the first insert.
2. A handle of the queue `other` is: the copies share the state, and `==` gives `true` for them. A move is this copy:
   `other` still refers to the queue.

## Parameters

| Parameter | Description |
|---|---|
| `other` | the handle of the queue to refer to |

## Complexity

Constant: (1) one managed object, no table and no timer yet.

## Exceptions

None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;
using namespace std::chrono_literals;

int main() {
    async::delay_queue<int> q;
    async::delay_queue<int> same = q;
    same.insert(1, 1s);
    println("{} {}", q.size(), q == same);
}
```

Output:

```text
1 true
```

## See also

- [operator=](operator_assign.md): makes the handle one of another queue
- [sgcl::async::delay_queue\<T\>](README.md)
