[sgcl](../../README.md) › [core](../README.md) › [mdslice](README.md)

# sgcl::mdslice\<T, Rank\>::stride

```cpp
ptrdiff_t stride(size_t r) const noexcept;
```

The step in elements along dimension `r`.

## Parameters

| Parameter | Description |
|---|---|
| `r` | the dimension |

## Return value

The stride.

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
    vector<int> v = {1, 2, 3, 4, 5, 6};
    mdslice<int> m(v, {2, 3});
    println("{} {} | {} {}", m.stride(0), m.stride(1), m.transposed().stride(0), m.transposed().stride(1));
}
```

Output:

```text
3 1 | 1 3
```

## See also

- [sgcl::mdslice\<T, Rank\>](README.md)
