[sgcl](../../README.md) › [core](../README.md)

# sgcl::default_accessor\<T\>

```cpp
#include <sgcl/core/mdspan.h>   // not in <sgcl/core.h>

namespace sgcl {
    template<class T>
    struct default_accessor;
}
```

C++23's `std::default_accessor`: the accessor of an [mdspan](../mdspan/README.md) whose handle is a plain pointer
and whose element is `p[i]`. Empty and trivially copyable. The standard's own where the build has `<mdspan>`, the
library's own otherwise.

## Template parameters

| Parameter | Description |
|---|---|
| `T` | The type of the elements: a complete object type, not an array or an abstract class. |

## Member types

| Type | Definition |
|---|---|
| `offset_policy` | `default_accessor` |
| `element_type` | `T` |
| `reference` | `T&` |
| `data_handle_type` | `T*` |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](default_accessor.md) | the accessor, or another element type's converted |
| [access](access.md) | the element at an offset |
| [offset](offset.md) | the handle of the element at an offset |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/mdspan.h>
#include <sgcl/io.h>
#include <array>

using namespace sgcl;

int main() {
    int x[4] = {1, 2, 3, 4};
    mdspan<int, dims<2>> m(x, 2, 2);
    println("{} {}", m.accessor().access(m.data_handle(), 3), sizeof(default_accessor<int>));
}
```

Output:

```text
4 1
```

## See also

- [mdspan](../mdspan/README.md), [sgcl::core](../README.md)
