[sgcl](../../README.md) › [office](../README.md) › [cell_value](README.md)

# sgcl::office::cell_value::date

```cpp
const time::datetime& date() const noexcept;
```

A date's value; the default [datetime](../../time/datetime/README.md) for the other kinds.

## Parameters

None.

## Return value

The date.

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

    println("{}", row[4].date());
}
```

Output:

```text
2026-01-31T18:00:00Z
```

## See also

- [time::datetime](../../time/datetime/README.md)
- [sgcl::office::cell_value](README.md)
