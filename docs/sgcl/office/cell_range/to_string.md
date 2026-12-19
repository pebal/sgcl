[sgcl](../../README.md) › [office](../README.md) › [cell_range](README.md)

# sgcl::office::cell_range::to_string

```cpp
string to_string() const;
```

The range in A1 notation, without `$`: `"B2:D9"`, or `"A1"` when it is one cell.

## Parameters

None.

## Return value

The text.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/office.h>

using namespace sgcl;

int main() {
    println(office::cell_range{1, 1, 8, 3}.to_string());
    println(office::cell_range{4, 702, 4, 702}.to_string());
}
```

Output:

```text
B2:D9
AAA5
```

## See also

- [parse](parse.md)
- [sgcl::office::cell_range](README.md)
