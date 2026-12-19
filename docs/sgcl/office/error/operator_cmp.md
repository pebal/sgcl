[sgcl](../../README.md) › [office](../README.md) › [error](README.md)

# sgcl::office::operator== (sgcl::office::error)

```cpp
friend bool operator==(const error& a, const error& b) noexcept;
```

Whether the two errors have the same reason, part, cell and words. `!=` is its negation, written by the compiler.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the errors |

## Return value

`true` when the four are equal.

## Complexity

Linear in the lengths of the strings.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/office.h>

using namespace sgcl;

int main() {
    using r = office::error::reason;
    office::error a(r::corrupt, "content.xml", "", "bad XML");
    println(a == office::error(r::corrupt, "content.xml", "", "bad XML"));
    println(a == office::error(r::corrupt, "styles.xml", "", "bad XML"));
}
```

Output:

```text
true
false
```

## See also

- [sgcl::office::error](README.md)
