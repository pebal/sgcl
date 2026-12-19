[sgcl](../../README.md) › [office](../README.md) › [cell_value](README.md)

# sgcl::office::cell_value::text

```cpp
const string& text() const noexcept;
```

A text's text, or a formula's; empty for the other kinds.

## Parameters

None.

## Return value

The text, or an empty string.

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

    println("{} {}", row[0].text(), row[5].text());
}
```

Output:

```text
pen B1*C1
```

## See also

- [cached](cached.md)
- [sgcl::office::cell_value](README.md)
