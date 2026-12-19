[sgcl](../../README.md) › [encoding](../README.md) › [email](../email/README.md) › [part](README.md)

# sgcl::encoding::email::part::header

```cpp
string header(string_view name) const;                              // (1)
string header(std::same_as<std::nullptr_t> auto) const = delete;    // (2)
```

The first value of the field `name` (its case aside), unfolded, its encoded words decoded.

2. Deleted: `nullptr` does not compile, which would otherwise reach the key's view: the keys are text, and a null
   pointer is none.

## How it works

A field read from the wire on one line, with one space after its colon and no blank at either end of its value, is
kept as that value's text, and the part writes it back as it came, `name: value`; the value handed out is that string
itself, the same object with nothing made, unless it holds an encoded word (`=?`). Another wire value with no line
break and no encoded word is its text trimmed, one string made; any other value is unfolded and its encoded words
decoded into a string made for it. A value the program set is handed out as its own string, the same object.

## Parameters

| Parameter | Description |
|---|---|
| `name` | the field's name |

## Return value

The value, or `""` when there is none.

## Complexity

Linear in the size of the head.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto m = encoding::email::parse(
        "Content-Type: multipart/mixed; boundary=b\r\n\r\n"
        "--b\r\nContent-Type: text/plain; charset=utf-8\r\n\r\nHello\r\n"
        "--b\r\nContent-Type: application/pdf; name=a.pdf\r\n"
        "Content-Disposition: attachment; filename*=utf-8''r%C3%A9sum%C3%A9.pdf\r\n"
        "Content-Transfer-Encoding: base64\r\n\r\nJVBERg==\r\n"
        "--b--\r\n").value();
    println("{}", m.body().parts()[1].header("content-transfer-encoding"));
}
```

Output:

```text
base64
```

## See also

- [set_header](set_header.md)
- [part](README.md)
