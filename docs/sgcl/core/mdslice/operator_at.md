[sgcl](../../README.md) › [core](../README.md) › [mdslice](README.md)

# sgcl::mdslice\<T, Rank\>::operator[]

```cpp
template<class... I>
T& operator[](I... i) const noexcept;
```

The element at the indices, as [operator()](operator_call.md): with several indices where the compiler has C++23's multidimensional subscript, with one for rank 1 in C++20.

## Parameters

| Parameter | Description |
|---|---|
| `i` | the indices |

## Return value

A reference to the element.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/mdspan.h>
#include <sgcl/io.h>
#include <array>

using namespace sgcl;

int main() {
    vector<int> v = {7, 8, 9};
    mdslice<int, 1> line(v, {3});
    println("{}", line[2]);
}
```

Output:

```text
9
```

## See also

- [sgcl::mdslice\<T, Rank\>](README.md)
