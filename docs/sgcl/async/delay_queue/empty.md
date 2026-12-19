[sgcl](../../README.md) › [async](../README.md) › [delay_queue](README.md)

# sgcl::async::delay_queue\<T\>::empty

```cpp
bool empty() const noexcept;
```

Checks whether the queue holds no element, due or not: `size() == 0`.

## Parameters

None.

## Return value

`true` when the queue holds no element.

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
    println("{}", q.empty());
    auto k = q.insert(1, 1h);
    println("{}", q.empty());
    q.remove(k);
    println("{}", q.empty());
}
```

Output:

```text
true
false
true
```

## See also

- [size](size.md)
- [sgcl::async::delay_queue\<T\>](README.md)
