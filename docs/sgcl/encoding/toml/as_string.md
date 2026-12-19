[sgcl](../../README.md) › [encoding](../README.md) › [toml](README.md)

# sgcl::encoding::toml::as_string

```cpp
string as_string() const;
```

The text of the value whatever its kind, the text a toml is as a member of
[sgcl::family::text](../../core/family/text.md):

- a string: its characters, its escapes read, the value's own [string](../../core/string/README.md), shared, not
  copied;
- an integer, a float, a boolean, a date or a time: its text as it was written ([text](text.md)), `0x1F`,
  `1_000`, `1e3`, `1979-05-27`;
- a table: its document, [to_string](to_string.md);
- an array: its inline form, `[1, 2]`.

Whether the value is a string is [is_string](is_string.md); a read that takes a string alone, with a fallback
for every other kind, asks it first: `name.is_string() ? name.as_string() : fallback`. The conversions of
[mixin::document_ops](../mixin/document_ops/README.md) read a number's text, and a string's characters, in TOML's
grammar: `_` between digits, `0x`, `0o` and `0b`, `inf` and `nan` — `as_int()` of the string `"0x1F"` is 31, of
`"1_000"` 1000, and of a date `nullopt`.

## Parameters

None.

## Return value

The text of the value.

## Complexity

Constant for a string; linear in the length of the text of a scalar, and in the size of a table or an array.

## Exceptions

`invalid_argument` for a table or an array nested deeper than 512 levels, which has no text; `length_error` when
the text would pass a string's size. The value is unchanged.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto v = encoding::toml::parse(
        "a = [0xFF, 0o17, 0b101, 1_000, -12, 1.0, '0x1F', 1979-05-27, [1, 2]]").value();
    for (const auto& e : v["a"].elements()) {
        println("{:<10} {:<5} {}", e.as_string(), e.is_string(), e.as_int(-1));
    }
}
```

Output:

```text
0xFF       false 255
0o17       false 15
0b101      false 5
1_000      false 1000
-12        false -12
1.0        false 1
0x1F       true  31
1979-05-27 false -1
[1, 2]     false -1
```

## See also

- [is_string](is_string.md): whether the value is a string
- [text](text.md): a scalar's text as written
- [to_string](to_string.md): the document
- [as_int](../mixin/document_ops/as_int.md): a string's number, where it is one
- [sgcl::encoding::toml](README.md)
