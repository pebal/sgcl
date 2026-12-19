[sgcl](../../README.md) › [core](../README.md) › [mdslice](README.md)

# sgcl::mdslice\<T, Rank\>::empty

```cpp
bool empty() const noexcept;
```

Whether an extent is 0.

## Parameters

None.

## Return value

`size() == 0`.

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
    println("{} {}", m.empty(), mdslice<int>().empty());
}
```

Output:

```text
false true
```

## See also

- [sgcl::mdslice\<T, Rank\>](README.md)
