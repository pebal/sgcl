[sgcl](../../README.md) › [office](../README.md) › [cell_value](README.md)

# sgcl::office::cell_value::type

```cpp
kind type() const noexcept;
```

The kind of the value ([cell_value::kind](../cell_value-kind.md)).

## Parameters

None.

## Return value

The kind.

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

    using k = office::cell_value::kind;
    for (const auto& v : row) {
        auto t = v.type();
        println(t == k::number ? "number" : t == k::integer ? "integer" : t == k::text ? "text"
                : t == k::boolean ? "boolean" : t == k::date ? "date"
                : t == k::formula ? "formula" : "empty");
    }
}
```

Output:

```text
text
integer
number
boolean
date
formula
```

## See also

- [cell_value::kind](../cell_value-kind.md)
- [sgcl::office::cell_value](README.md)
