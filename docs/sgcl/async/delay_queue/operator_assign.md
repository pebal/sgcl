[sgcl](../../README.md) › [async](../README.md) › [delay_queue](README.md)

# sgcl::async::delay_queue\<T\>::operator=

```cpp
delay_queue& operator=(const delay_queue& other) noexcept;
```

Makes the handle one of the queue `other` refers to. The queue this handle referred to before is not touched: it is not
closed, and it lives on while another handle or a receiver that waits holds it; its timer holds it weakly, keeping
nothing alive. A move is this copy: `other` still refers to the
queue after.

## Parameters

| Parameter | Description |
|---|---|
| `other` | the handle of the queue to refer to |

## Return value

`*this`.

## Complexity

Constant: a store of one tracked word.

## Exceptions

None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;
using namespace std::chrono_literals;

int main() {
    async::delay_queue<int> first, second;
    async::delay_queue<int> current = first;
    current.insert(1, 0ms);

    current = second;  // first keeps its element
    current.insert(2, 0ms);
    println("{} {}", first.receive().wait(), second.receive().wait());
    println("{}", current == second);
}
```

Output:

```text
1 2
true
```

## See also

- [(constructor)](delay_queue.md): makes a queue, or another handle of one
- [operator==, operator!=](operator_cmp.md): whether two handles are of the same queue
- [sgcl::async::delay_queue\<T\>](README.md)
