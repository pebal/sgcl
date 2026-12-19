[sgcl](../../README.md) › [office](../README.md) › [cell_value](README.md)

# sgcl::office::cell_value::number

```cpp
double number() const noexcept;
```

A number's value; 0 for the other kinds (an integer's is [integer](integer.md)).

## Parameters

None.

## Return value

The number, or 0.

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

    println("{} {}", row[2].number(), row[1].number());
}
```

Output:

```text
1.5 0
```

## See also

- [integer](integer.md)
- [sgcl::office::cell_value](README.md)
