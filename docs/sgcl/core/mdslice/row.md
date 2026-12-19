[sgcl](../../README.md) › [core](../README.md) › [mdslice](README.md)

# sgcl::mdslice\<T, Rank\>::row

```cpp
mdslice<T, Rank - 1> row(size_t i) const requires(Rank >= 2);
```

Row `i`: the first dimension taken away, the rest kept. Shares the elements and holds the owner.

## Parameters

| Parameter | Description |
|---|---|
| `i` | the row, below `extent(0)` |

## Return value

The row.

## Complexity

Linear in `Rank`.

## Exceptions

- `out_of_range` when `i >= extent(0)`.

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
    auto second = m.row(1);
    println("{} {}", second.rank(), second(2));
}
```

Output:

```text
1 6
```

## See also

- [sgcl::mdslice\<T, Rank\>](README.md)
