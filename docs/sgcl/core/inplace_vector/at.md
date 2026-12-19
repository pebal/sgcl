[sgcl](../../README.md) › [core](../README.md) › [inplace_vector](README.md)

# sgcl::inplace_vector\<T, N\>::at

```cpp
reference at(size_type pos);                // (1)
const_reference at(size_type pos) const;    // (2)
```

The element at `pos`, checked: `out_of_range` past the end.

## Parameters

| Parameter | Description |
|---|---|
| `pos` | the position |

## Return value

A reference to the element.

## Complexity

Constant.

## Exceptions

`out_of_range` when `pos >= size()`.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/inplace_vector.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    inplace_vector<int, 4> v = {10, 20};
    println("{}", v.at(1));
    try {
        v.at(2);
    } catch (const out_of_range&) {
        println("past the end");
    }
}
```

Output:

```text
20
past the end
```

## See also

- [operator\[\]](operator_at.md): unchecked
- [sgcl::inplace_vector\<T, N\>](README.md)
