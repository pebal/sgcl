[sgcl](../../README.md) › [encoding](../README.md) › [xml](../xml/README.md) › [reader](README.md)

# sgcl::encoding::xml::reader::operator bool

```cpp
explicit operator bool() const noexcept;
```

Whether the handle holds a reader: `false` for a default-constructed reader and its copies, `true` for one made of a
text or a stream and its copies, a reader moved from included. A reader at the end of its document or stopped at an
error is still held ([last_error](last_error.md) tells the two apart).

## Parameters

None.

## Return value

`true` when the handle holds a reader.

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
    encoding::xml::reader r;
    println("{}", bool(r));
    r = encoding::xml::reader("<a/>");
    while (r.next()) {
    }
    println("{}", bool(r));
}
```

Output:

```text
false
true
```

## See also

- [(constructor)](xml-reader.md): an empty reader
- [sgcl::encoding::xml::reader](README.md)
