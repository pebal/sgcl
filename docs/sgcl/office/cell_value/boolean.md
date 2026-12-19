[sgcl](../../README.md) › [office](../README.md) › [cell_value](README.md)

# sgcl::office::cell_value::boolean

```cpp
bool boolean() const noexcept;
```

A boolean's value; `false` for the other kinds.

## Parameters

None.

## Return value

The value.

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

    println("{} {}", row[3].boolean(), row[1].boolean());
}
```

Output:

```text
true false
```

## See also

- [type](type.md)
- [sgcl::office::cell_value](README.md)
