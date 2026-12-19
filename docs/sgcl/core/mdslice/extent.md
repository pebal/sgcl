[sgcl](../../README.md) › [core](../README.md) › [mdslice](README.md)

# sgcl::mdslice\<T, Rank\>::extent

```cpp
size_t extent(size_t r) const noexcept;
```

The extent of dimension `r` (below `Rank`).

## Parameters

| Parameter | Description |
|---|---|
| `r` | the dimension |

## Return value

The extent.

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
    println("{}x{}", m.extent(0), m.extent(1));
}
```

Output:

```text
2x3
```

## See also

- [sgcl::mdslice\<T, Rank\>](README.md)
