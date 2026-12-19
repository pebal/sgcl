[sgcl](../../README.md) › [txt](../README.md) › [catalog](README.md)

# sgcl::txt::operator== (sgcl::txt::catalog)

```cpp
friend bool operator==(const catalog& a, const catalog& b) noexcept;
```

Whether two handles share one table: a copy and the catalog it was copied from are equal, two catalogs read from the
same file are not. Two that hold none are equal. `!=` is made from it by the compiler.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the catalogs compared |

## Return value

`true` when the two hold the same table, or both none.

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
    string po = "msgid \"Open\"\nmsgstr \"Otwórz\"\n";
    auto a = txt::catalog::parse_po(po).value();
    auto b = a;
    auto c = txt::catalog::parse_po(po).value();
    println("{} {} {}", a == b, a == c, txt::catalog() == txt::catalog());
}
```

Output:

```text
true false true
```

## See also

- [parse_po](parse_po.md): reads a .po file
- [sgcl::txt::catalog](README.md)
