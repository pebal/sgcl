[sgcl](../../README.md) › [txt](../README.md) › [markdown_document](README.md)

# sgcl::txt::operator== (sgcl::txt::markdown_document)

```cpp
friend bool operator==(const markdown_document& a, const markdown_document& b) noexcept;
```

Whether two handles share one document: a copy and the document it was copied from are equal, two documents parsed from
the same text are not. Two that hold none are equal. `!=` is made from it by the compiler.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the documents compared |

## Return value

`true` when the two hold the same document, or both none.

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
    auto a = txt::markdown_document::parse("# Hi");
    auto b = a;
    auto c = txt::markdown_document::parse("# Hi");
    println("{} {} {}", a == b, a == c, txt::markdown_document() == txt::markdown_document());
}
```

Output:

```text
true false true
```

## See also

- [parse](parse.md): reads a text
- [sgcl::txt::markdown_document](README.md)
