[sgcl](../../README.md) › [core](../README.md) › [mdslice](README.md)

# sgcl::mdslice\<T, Rank\>::elements

```cpp
const slice<T>& elements() const noexcept;
```

The slice the view was made of, its owner included; for a part, the elements the part reaches, from its first.

## Parameters

None.

## Return value

The slice.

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
    println("{} {}", m.elements().size(), m.row(1).elements());
}
```

Output:

```text
6 [4, 5, 6]
```

## See also

- [sgcl::mdslice\<T, Rank\>](README.md)
