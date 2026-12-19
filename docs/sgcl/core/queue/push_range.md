[sgcl](../../README.md) › [core](../README.md) › [queue](README.md)

# sgcl::queue\<T, Container\>::push_range

```cpp
template<std::ranges::input_range R>
void push_range(R&& r);
```

Pushes the elements of the range `r` (C++23): pushed at the back in their order, by the container's `append_range`
when it has one (the library's containers do), else by `push_back` of each. The elements of `r` convert to `T`; the
end of `r` may be a
sentinel of another type than its iterator.

## Parameters

| Parameter | Description |
|---|---|
| `r` | the range of the elements |

## Return value

None.

## Complexity

Linear in the size of `r`.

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
    queue<int> q;
    q.push_range(views::iota(1, 4));
    q.push_range(vector<int>{9});
    vector<int> order;
    while (!q.empty()) {
        order.push_back(q.front());
        q.pop();
    }
    println("{}", order);
}
```

Output:

```text
[1, 2, 3, 9]
```

## See also

- [push](push.md): one element
- [sgcl::queue\<T, Container\>](README.md)
