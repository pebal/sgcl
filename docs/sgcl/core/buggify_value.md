[sgcl](../README.md) › [core](README.md)

# sgcl::buggify_value

```cpp
namespace sgcl {
    template<class T>
    T buggify_value(fault f, T normal, T simulated,
                    source_location where = source_location::current())
        noexcept(std::is_nothrow_move_constructible_v<T>);
}
```

Returns `normal`, or `simulated` when the running simulation chooses so at this site: a knob, as
FoundationDB's randomized knobs, a buffer of 3 bytes instead of 4096 or a pool of one, so that the code meets the
boundaries its usual sizes never show. The choice holds for the whole run at the site. Without the simulation, always
`normal`.

## Parameters

| Parameter | Description |
|---|---|
| `f` | the class (`fault::small_buffers` for sizes) |
| `normal` | the value in production |
| `simulated` | the value a run may choose |
| `where` | the knob's place in the source |

## Return value

`normal`, or `simulated` in a run that chose it.

## Complexity

Constant.

## Exceptions

What the move of `T` throws; none when it is noexcept.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/buggify.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    size_t chunk = buggify_value(fault::small_buffers, size_t(4096), size_t(3));
    println("{}", chunk);
}
```

Output:

```text
4096
```

## See also

- [buggify](buggify.md), [fault](fault.md)
