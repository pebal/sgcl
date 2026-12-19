[sgcl](../../README.md) › [async](../README.md) › [delay_queue](README.md)

# sgcl::async::delay_queue\<T\>::end

```cpp
std::default_sentinel_t end() const noexcept;
```

Returns the end of a range-for over the queue: an iterator of [begin](begin.md) equals it once the queue is closed and
holds nothing due.

## Parameters

None.

## Return value

`std::default_sentinel`.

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
    q.insert(1, 0ms);
    q.close();
    auto it = q.begin();
    println("{}", it == q.end());
    println("{}", *it);
    ++it;
    println("{}", it == q.end());
}
```

Output:

```text
false
1
true
```

## See also

- [begin](begin.md)
- [sgcl::async::delay_queue\<T\>](README.md)
