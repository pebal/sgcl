[sgcl](../../README.md) › [txt](../README.md) › [message_format](README.md)

# sgcl::txt::operator== (sgcl::txt::message_format)

```cpp
friend bool operator==(const message_format& a, const message_format& b) noexcept;
```

Whether two handles share one read message: a copy and the message it was copied from are equal, two messages read from
the same pattern are not. Two that hold none are equal. `!=` is made from it by the compiler.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the messages compared |

## Return value

`true` when the two hold the same read message, or both none.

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
    string pattern = "{n, plural, one {# plik} few {# pliki} other {# plików}}";
    txt::message_format a(pattern, txt::locale("pl"));
    auto b = a;
    txt::message_format c(pattern, txt::locale("pl"));
    println("{} {} {}", a == b, a == c, txt::message_format() == txt::message_format());
}
```

Output:

```text
true false true
```

## See also

- [(constructor)](message_format.md): reads a message
- [sgcl::txt::message_format](README.md)
