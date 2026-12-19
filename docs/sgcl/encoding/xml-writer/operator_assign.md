[sgcl](../../README.md) › [encoding](../README.md) › [xml](../xml/README.md) › [writer](README.md)

# sgcl::encoding::xml::writer::operator=

```cpp
writer& operator=(const writer& other) noexcept;    // (1), implicitly declared
writer& operator=(writer&& other) noexcept;         // (2), implicitly declared
```

Makes this handle one of the writer `other` holds — one text gathered, one stream, the elements open, one mistake,
shared — or an empty one when `other` is empty.

1. `other` keeps the writer: the two handles share it.
2. The same; `other` stays the same writer, a move of the word being a copy.

The writer this handle held before is not flushed by the assignment; other handles may still write into it and flush
it, and a writer no handle holds is left to the collector with what it gathered and did not flush.

## Parameters

| Parameter | Description |
|---|---|
| `other` | the handle whose writer this one takes |

## Return value

`*this`.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::buffer out;
    encoding::xml::writer w;
    w = encoding::xml::writer(out);
    encoding::xml::writer same = w;
    w.start("note");
    same.text("kept").end();
    w.flush().value();
    println(out.text());
}
```

Output:

```text
<note>kept</note>
```

## See also

- [(constructor)](xml-writer.md): a copy that shares the writer
- [operator==](operator_cmp.md): whether two handles are one writer
- [sgcl::encoding::xml::writer](README.md)
