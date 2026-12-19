[sgcl](../README.md) › [txt](README.md)

# sgcl::txt::has_tables

```cpp
#include <sgcl/txt/encoding.h>   // or <sgcl/txt.h>

namespace sgcl::txt {
    bool has_tables(encoding e) noexcept;
}
```

Returns whether the tables of the encoding `e` are in the program: always for UTF-8, UTF-16, UTF-32, ASCII,
ISO-8859-1 and the single byte encodings, and for the [multi byte ones](encodings.md) once their header is included
(`sgcl/txt/encodings/japanese.h` for `shift_jis`, `euc_jp` and `iso_2022_jp`, and so on). An encoding without its
tables is not known by [encoding_from_name](encoding_from_name.md), and named in code it decodes a byte above `0x7F` to
`U+FFFD` and encodes a character outside ASCII as `'?'`.

## Parameters

| Parameter | Description |
|---|---|
| `e` | the encoding |

## Return value

`true` when the encoding can be decoded and encoded in this program.

## Complexity

Constant: one load.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    println("{}", txt::has_tables(txt::encoding::euc_kr));
    println("{}", txt::encoding_from_name("euc-kr").has_value());
    println("{}", txt::has_tables(txt::encoding::windows1250));
}
```

Output:

```text
false
false
true
```

No header of `sgcl/txt/encodings/` is included, so EUC-KR is a name and not an encoding the program can read.

## See also

- [encodings](encodings.md): the optional headers of the multi byte encodings
- [encoding_from_name](encoding_from_name.md)
- [sgcl::txt](README.md)
