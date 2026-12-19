[sgcl](../../README.md) › [core](../README.md) › [mdslice](README.md)

# sgcl::mdslice\<T, Rank\>::at

```cpp
T& at(const array<size_t, Rank>& i) const;
```

The element at the indices, checked: `out_of_range` for an index past its extent.

## Parameters

| Parameter | Description |
|---|---|
| `i` | the indices |

## Return value

A reference to the element.

## Complexity

Linear in `Rank`.

## Exceptions

- `out_of_range` when an index is not below its extent.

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
    println("{}", m.at({1, 2}));
    try {
        m.at({2, 0});
    } catch (const out_of_range&) {
        println("no row 2");
    }
}
```

Output:

```text
6
no row 2
```

## See also

- [sgcl::mdslice\<T, Rank\>](README.md)
