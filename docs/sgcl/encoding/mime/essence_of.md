[sgcl](../../README.md) › [encoding](../README.md) › [mime](README.md)

# sgcl::encoding::mime::essence_of

```cpp
static string essence_of(string_view content_type) noexcept;
```

The `type/subtype` of a Content-Type, lower-cased: the text before its first `;`, spaces and tabs around it
trimmed, nothing checked. What a server compares a header with, `application/json`, whatever its parameters say;
[parse](parse.md) reads them and refuses a text that is no media type.

## Parameters

| Parameter | Description |
|---|---|
| `content_type` | the text of a Content-Type |

## Return value

The text before the first `;`, trimmed and lower-cased; empty for an empty text.

## Complexity

Linear in the size of the text.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    println(encoding::mime::essence_of("Application/JSON ; charset=utf-8"));
    println(encoding::mime::essence_of("multipart/form-data; boundary=x") == "multipart/form-data");
}
```

Output:

```text
application/json
true
```

## See also

- [type, subtype, essence](type.md)
- [sgcl::encoding::mime](README.md)
