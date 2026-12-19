[sgcl](../../README.md) › [core](../README.md) › [mdslice](README.md)

# sgcl::mdslice\<T, Rank\>::size

```cpp
size_t size() const noexcept;
```

The number of elements: the product of the extents.

## Parameters

None.

## Return value

The product of the extents.

## Complexity

Linear in `Rank`.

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
    println("{}", m.size());
}
```

Output:

```text
6
```

## See also

- [sgcl::mdslice\<T, Rank\>](README.md)
