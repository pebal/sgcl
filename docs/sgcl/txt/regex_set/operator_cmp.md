[sgcl](../../README.md) › [txt](../README.md) › [regex_set](README.md)

# sgcl::txt::operator== (sgcl::txt::regex_set)

```cpp
friend bool operator==(const regex_set& a, const regex_set& b) noexcept;
```

Whether two sets share one compiled program: a copy and the set it was copied from are equal, two sets compiled
from the same patterns are not, nor two sets of no patterns made apart. `!=` is made from it by the compiler.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the sets compared |

## Return value

`true` when the two hold the same compiled program.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::regex_set a{"^GET ", "^POST "};
    txt::regex_set b = a;
    txt::regex_set c{"^GET ", "^POST "};
    println("{} {} {}", a == b, a == c, txt::regex_set() == txt::regex_set());
}
```

Output:

```text
true false false
```

## See also

- [(constructor)](regex_set.md): a copy shares the program
- [sgcl::txt::regex_set](README.md)
