[sgcl](../../README.md) › [encoding](../README.md) › [email](README.md)

# sgcl::encoding::email::header

```cpp
string header(string_view name) const;                              // (1)
string header(std::same_as<std::nullptr_t> auto) const = delete;    // (2)
```

The first value of the field `name` (its case does not matter), as text: unfolded, trimmed, its encoded words
decoded. A field set by the program comes back as it was set.

2. Deleted: `nullptr` does not compile, which would otherwise reach the key's view: the keys are text, and a null
   pointer is none.

## How it works

A field read from the wire on one line, with one space after its colon and no blank at either end of its value, is
kept as that value's text, and the message writes it back as it came, `name: value`; the value handed out is that
string itself, the same object with nothing made, unless it holds an encoded word (`=?`). Another wire value with no
line break and no encoded word is its text trimmed, one string made; any other value is unfolded and its encoded words
decoded into a string made for it. A value the program set is handed out as its own string, the same object.

## Parameters

| Parameter | Description |
|---|---|
| `name` | the field's name |

## Return value

The value, or `""` when there is no such field ([has_header](has_header.md) tells the two apart).

## Complexity

Linear in the number of fields and the size of the value.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    string head = "Subject: =?ISO-8859-1?Q?Caf=E9?=\r\n crème\r\nX-Mailer: test\r\n\r\n";
    auto m = encoding::email::parse(head).value();
    println("{}", m.header("subject"));
    println("{}", m.header("X-MAILER"));
    println("'{}'", m.header("X-None"));
}
```

Output:

```text
Café crème
test
''
```

## See also

- [header_all](header_all.md)
- [set_header](set_header.md)
- [email](README.md)
