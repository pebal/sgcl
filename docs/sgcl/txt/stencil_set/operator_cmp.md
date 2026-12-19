[sgcl](../../README.md) › [txt](../README.md) › [stencil_set](README.md)

# sgcl::txt::operator== (sgcl::txt::stencil_set)

```cpp
friend bool operator==(const stencil_set& a, const stencil_set& b) noexcept;
```

Whether `a` and `b` are the same set: one parse and its copies. Two parses of the same files are two sets.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the sets |

## Return value

Whether they share the parse.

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
    txt::stencil_files files;
    files.insert_or_assign("a", "x");
    auto one = txt::stencil_set::parse(files).value();
    auto copy = one;
    println("{} {}", copy == one, txt::stencil_set::parse(files).value() == one);
    return 0;
}
```

Output:

```text
true false
```

## See also

- [stencil_set](README.md)
