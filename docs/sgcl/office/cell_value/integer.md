[sgcl](../../README.md) › [office](../README.md) › [cell_value](README.md)

# sgcl::office::cell_value::integer

```cpp
int64_t integer() const noexcept;
```

An integer's value; 0 for the other kinds but a boolean, whose is 1 or 0.

## Parameters

None.

## Return value

The integer.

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

    println("{} {}", row[1].integer(), row[2].integer());
}
```

Output:

```text
3 0
```

## See also

- [number](number.md)
- [sgcl::office::cell_value](README.md)
