[sgcl](../../README.md) › [txt](../README.md) › [tab_writer](README.md)

# sgcl::txt::operator== (sgcl::txt::tab_writer)

```cpp
friend bool operator==(const tab_writer& a, const tab_writer& b) noexcept;
```

Whether two handles share one writer: a copy and the writer it was copied from are equal, two writers made with the same
options are not. `!=` is made from it by the compiler.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the writers compared |

## Return value

`true` when the two hold the same writer.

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
    txt::tab_writer a;
    auto b = a;
    txt::tab_writer c;
    println("{} {}", a == b, a == c);
}
```

Output:

```text
true false
```

## See also

- [(constructor)](tab_writer.md): makes a writer
- [sgcl::txt::tab_writer](README.md)
