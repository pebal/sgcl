[sgcl](../../README.md) › [core](../README.md) › [mdslice](README.md)

# sgcl::mdslice\<T, Rank\>::sub

```cpp
template<class... P>
mdslice sub(P... parts) const;
```

A part of the view, the rank kept, one part per dimension: a pair `{begin, end}` for `[begin, end)`, an index for
that one element (its dimension kept with extent 1), [full_extent](../full_extent_t.md) for the whole dimension. The
part holds the owner and shares the elements: nothing is copied.

## Parameters

| Parameter | Description |
|---|---|
| `parts` | one part per dimension |

## Return value

The part.

## Complexity

Linear in `Rank`.

## Exceptions

- `out_of_range` for a part outside its dimension.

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
    auto right = m.sub(full_extent, std::pair{1, 3});
    println("{}x{} {} {}", right.extent(0), right.extent(1), right(0, 0), right(1, 1));
}
```

Output:

```text
2x2 2 6
```

## See also

- [sgcl::mdslice\<T, Rank\>](README.md)
