[sgcl](../../README.md) › [core](../README.md) › [mdslice](README.md)

# sgcl::mdslice\<T, Rank\>::transposed

```cpp
mdslice transposed() const noexcept requires(Rank == 2);
```

The rows and the columns swapped: the extents and the strides exchanged, nothing copied.

## Parameters

None.

## Return value

The transposed view.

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
    auto t = m.transposed();
    println("{}x{} {}", t.extent(0), t.extent(1), t(2, 1));
}
```

Output:

```text
3x2 6
```

## See also

- [sgcl::mdslice\<T, Rank\>](README.md)
