[sgcl](../../README.md) › [office](../README.md) › [cell_value](README.md)

# sgcl::office::cell_value::style

```cpp
const optional<office::style>& style() const noexcept;
```

The value's [style](../style.md), when it was given one.

## Parameters

None.

## Return value

The style, or `nullopt`.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/office.h>
#include <sgcl/time.h>

using namespace sgcl;

int main() {
    auto day = time::date(2026, 1, 31).at(18, 0, time::zone::utc());
    office::cell_value row[] = {"pen", 3, 1.5, true, day, office::formula{"B1*C1", 4.5}};

    office::cell_value red(row[2], {.color = 0xC00000});
    println("{} {:06X}", row[2].style().has_value(), *red.style()->color);
}
```

Output:

```text
false C00000
```

## See also

- [style](../style.md)
- [sgcl::office::cell_value](README.md)
