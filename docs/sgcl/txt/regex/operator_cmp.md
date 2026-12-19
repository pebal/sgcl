[sgcl](../../README.md) › [txt](../README.md) › [regex](README.md)

# sgcl::txt::operator== (sgcl::txt::regex)

```cpp
friend bool operator==(const regex& a, const regex& b) noexcept;
```

Whether two regexes share one compiled program: a copy and the regex it was copied from are equal, two regexes
compiled from the same pattern are not. Two that hold none are equal. `!=` is made from it by the compiler.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the regexes compared |

## Return value

`true` when the two hold the same compiled program, or both none.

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
    txt::regex a("\\d+");
    txt::regex b = a;
    txt::regex c("\\d+");
    println("{} {} {}", a == b, a == c, txt::regex() == txt::regex());
}
```

Output:

```text
true false true
```

## See also

- [(constructor)](regex.md): a copy that shares the program
- [sgcl::txt::regex](README.md)
