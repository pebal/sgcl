[sgcl](../../../README.md) › [core](../../README.md) › [mixin](../README.md) › [container_adapter](README.md)

# sgcl::mixin::container_adapter\<D\>::empty

```cpp
bool empty() const noexcept(noexcept(c.empty()));
```

Checks whether the adapter has no elements: `c.empty()`, the answer of the container the
[queue](../../queue/README.md), the [stack](../../stack/README.md) or the
[priority_queue](../../priority_queue/README.md) keeps its elements in.

## Parameters

None.

## Return value

`true` when the adapter has no elements, `false` otherwise.

## Complexity

Constant for the containers of the library.

## Exceptions

None for the containers of the library, whose `empty` is noexcept; what the container's `empty` throws otherwise.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    queue<int> q;
    println("{}", q.empty());
    q.push(1);
    println("{}", q.empty());
    q.pop();
    println("{}", q.empty());
}
```

Output:

```text
true
false
true
```

A priority queue emptied in the order of its elements:

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    priority_queue<int> pq(less<int>(), vector{2, 7, 5});
    while (!pq.empty()) {
        println("{}", pq.top());
        pq.pop();
    }
}
```

Output:

```text
7
5
2
```

## See also

- [size](size.md): the number of elements
- [sgcl::mixin::container_adapter\<D\>](README.md)
