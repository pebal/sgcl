[sgcl](../../README.md) › [io](../README.md) › [line_editor](README.md)

# sgcl::io::operator==, operator!= (sgcl::io::line_editor)

```cpp
friend bool operator==(const line_editor& a, const line_editor& b) noexcept;
```

Checks whether `a` and `b` are handles of the same editor: copies of one another, sharing the history and the
streams. Two editors made apart are not the same, whatever they read. A hidden friend; `a != b` is rewritten to it by
the compiler.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the handles to compare |

## Return value

`true` when `a` and `b` refer to the same editor.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::buffer keys;
    io::buffer screen;
    io::line_editor a(keys, screen);
    io::line_editor copy = a;
    io::line_editor b(keys, screen);
    println("{} {}", a == copy, a != b);
}
```

Output:

```text
true true
```

## See also

- [sgcl::io::line_editor](README.md)
