[sgcl](../../README.md) › [async](../README.md) › [delay_queue](README.md)

# sgcl::async::delay_queue\<T\>::size

```cpp
size_t size() const noexcept;
```

Returns the number of elements the queue holds, due or not. Other threads may change it at once: a count for a
statistic or a test, not a decision.

## Parameters

None.

## Return value

The number of elements.

## Complexity

Constant.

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
    q.insert(1, 1h);
    q.insert(2, 0ms);
    println("{}", q.size());
    q.receive().wait();
    println("{}", q.size());
}
```

Output:

```text
2
1
```

## See also

- [empty](empty.md)
- [sgcl::async::delay_queue\<T\>](README.md)
