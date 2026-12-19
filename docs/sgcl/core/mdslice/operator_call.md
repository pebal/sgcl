[sgcl](../../README.md) › [core](../README.md) › [mdslice](README.md)

# sgcl::mdslice\<T, Rank\>::operator()

```cpp
template<class... I>
T& operator()(I... i) const noexcept;
```

The element at the indices, one per dimension, in any standard: not checked in a release build, asserted in a debug one.

## Parameters

| Parameter | Description |
|---|---|
| `i` | one index per dimension, below its extent |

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
    vector<int> v = {1, 2, 3, 4, 5, 6};
    mdslice<int> m(v, {2, 3});
    m(1, 0) = 40;
    println("{} {}", m(0, 2), v[3]);
}
```

Output:

```text
3 40
```

## See also

- [sgcl::mdslice\<T, Rank\>](README.md)
