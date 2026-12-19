[sgcl](../../README.md) › [encoding](../README.md) › [json](../json/README.md) › [reader](README.md)

# sgcl::encoding::json::reader::operator bool

```cpp
explicit operator bool() const noexcept;
```

Whether the handle holds a reader: `false` for a default-constructed reader and its copies, `true` for one made of a
text or a stream and its copies, a reader moved from included. A reader at the end of its input or stopped at an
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
    encoding::json::reader r;
    println("{}", bool(r));
    r = encoding::json::reader("[]");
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

- [(constructor)](json-reader.md): an empty reader
- [sgcl::encoding::json::reader](README.md)
