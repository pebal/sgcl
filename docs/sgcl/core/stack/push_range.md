[sgcl](../../README.md) › [core](../README.md) › [stack](README.md)

# sgcl::stack\<T, Container\>::push_range

```cpp
template<std::ranges::input_range R>
void push_range(R&& r);
```

Pushes the elements of the range `r` (C++23): pushed in their order, the last on top, by the container's
`append_range` when it has one (the library's containers do), else by `push_back` of each. The elements of `r`
convert to `T`; the end of `r` may be a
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
    stack<int> s;
    s.push_range(views::iota(1, 4));
    vector<int> order;
    while (!s.empty()) {
        order.push_back(s.top());
        s.pop();
    }
    println("{}", order);
}
```

Output:

```text
[3, 2, 1]
```

## See also

- [push](push.md): one element
- [sgcl::stack\<T, Container\>](README.md)
