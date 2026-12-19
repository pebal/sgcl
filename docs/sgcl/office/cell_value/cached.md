[sgcl](../../README.md) › [office](../README.md) › [cell_value](README.md)

# sgcl::office::cell_value::cached

```cpp
const optional<double>& cached() const noexcept;
```

A formula's value as the writer calculated it, written beside its text; none for a formula given without one and
for the other kinds.

## Parameters

None.

## Return value

The value, or `nullopt`.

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

    println("{} {}", *row[5].cached(), row[0].cached().has_value());
}
```

Output:

```text
4.5 false
```

## See also

- [formula](../formula.md)
- [sgcl::office::cell_value](README.md)
