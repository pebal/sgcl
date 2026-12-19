[sgcl](../../README.md) › [core](../README.md) › [priority_queue](README.md)

# sgcl::priority_queue\<T, Container, Compare\>::push_range

```cpp
template<std::ranges::input_range R>
void push_range(R&& r);
```

Pushes the elements of the range `r` (C++23): appended to the container, by its `append_range` when it has one (the
library's containers do), else by `push_back` of each, and the heap made again once over the whole container, as
C++23 does it. The elements of `r` convert to `T`; the end of `r` may be a
sentinel of another type than its iterator.

## Parameters

| Parameter | Description |
|---|---|
| `r` | the range of the elements |

## Return value

None.

## Complexity

Linear in the size of `r`, plus the heap made again: linear in the size of the queue.

## Exceptions

What the container's insertion and the construction of `T` from an element of `r` throw, and the iteration of
`r`; with the library's containers, the elements appended before a throw are destroyed again or kept, as the
container's `append_range` says.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/ranges.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    priority_queue<int> q;
    q.push(5);
    q.push_range(vector<int>{3, 8, 1});
    vector<int> order;
    while (!q.empty()) {
        order.push_back(q.top());
        q.pop();
    }
    println("{}", order);
}
```

Output:

```text
[8, 5, 3, 1]
```

## See also

- [push](push.md): one element
- [sgcl::priority_queue\<T, Container, Compare\>](README.md)
