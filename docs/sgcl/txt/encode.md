[sgcl](../README.md) › [txt](README.md)

# sgcl::txt::encode

```cpp
#include <sgcl/txt/encoding.h>   // or <sgcl/txt.h>

namespace sgcl::txt {
    vector<byte> encode(string_view text, encoding to) noexcept;                   // (1)
    optional<vector<byte>> encode(string_view text, string_view name) noexcept;    // (2)
}
```

Returns the text `text` as bytes in the encoding `to`. A character the encoding cannot write is a question mark,
`'?'`, which is what every library that does this has always done and what a reader can at least see; an invalid
byte of UTF-8 in `text` is a `U+FFFD`, one a byte as core's `utf8::decode` reads them (where [decode](decode.md)
writes one a maximal subpart), which a single byte encoding writes as `'?'` too. No byte order mark is
written. A [multi byte encoding](encodings.md) writes what the WHATWG's encoder writes — ISO-2022-JP its escapes,
ending the text in ASCII; gb18030 every code point; GBK `€` as `0x80` — and `'?'` where that encoder has an error;
without its tables in the program ([has_tables](has_tables.md)) it writes ASCII and `'?'` for everything else.

1. In the encoding `to`.
2. In the encoding named by `name`, as [encoding_from_name](encoding_from_name.md) reads it, then as (1); nothing
   when nobody knows the name, as [decode](decode.md) by a name. The WHATWG labels `us-ascii`, `ascii`,
   `iso-8859-1` and `latin1` name windows-1252, so `é` is written as `0xE9` by them; `encoding::ascii` and
   `encoding::latin1` given as values (1) write 7 and 8 bits as their names say.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the text, UTF-8 |
| `to` | the encoding |
| `name` | the name of the encoding, in any case, with or without its dashes |

## Return value

1. The bytes.
2. The bytes, or an empty `optional` when the name is none of an encoding.

## Complexity

Linear in the length of the text: the vector is sized once from it and what is not used given back. Into UTF-8,
the text is first checked: a valid one is copied as it is, one that is not valid is given three bytes a byte, the
size of a `U+FFFD`.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    println("{::#04x}", txt::encode("日", txt::encoding::iso8859_2));
    println("{::#04x}", txt::encode("Ł", txt::encoding::iso8859_2));
    println("{} bytes", txt::encode("a😀", txt::encoding::utf16be).size());
    println("{::#04x}", txt::encode("Ł", "Latin2").value());
    println("{}", txt::encode("Ł", "klingon").has_value());
}
```

Output:

```text
[0x3f]
[0xa3]
6 bytes
[0xa3]
false
```

## See also

- [decode](decode.md): the way back
- [to_utf16](to_utf16.md), [to_utf32](to_utf32.md): units rather than bytes
- [sgcl::txt](README.md)
