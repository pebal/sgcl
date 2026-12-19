[sgcl](../../README.md) › [core](../README.md) › [mdslice](README.md)

# sgcl::mdslice\<T, Rank\>::contiguous

```cpp
bool contiguous() const noexcept;
```

Whether the elements are row-major without gaps: the elements in order are those of [elements()](elements.md). A dimension of extent 1 takes any stride.

## Parameters

None.

## Return value

Whether the view is contiguous.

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
    println("{} {} {}", m.contiguous(), m.transposed().contiguous(), m.row(1).contiguous());
}
```

Output:

```text
true false true
```

## See also

- [sgcl::mdslice\<T, Rank\>](README.md)
