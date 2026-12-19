[sgcl](../README.md) › [txt](README.md)

# sgcl::txt::encoding_from_name

```cpp
#include <sgcl/txt/encoding.h>   // or <sgcl/txt.h>

namespace sgcl::txt {
    optional<encoding> encoding_from_name(string_view name) noexcept;
}
```

Returns the encoding a name stands for, reading the name as a header writes it: in any case, with the dashes, the
underscores and the spaces or without them, under the aliases IANA lists and the ones that turn up in the wild
(`utf8`, `ISO_8859-2`, `cp1250`, `iso8859_2`, `latin2`). A name nobody knows is `nullopt` — an ordinary answer, not a
failure, so no `expected`. A [multi byte encoding](encodings.md) (Shift_JIS, EUC-JP, ISO-2022-JP, GBK, gb18030,
Big5, EUC-KR) is known only once its header is included: without its tables the program cannot read it, and a
reader of a `charset` says so, as for any name it does not know.

**The names of ISO-8859-1 and ASCII stand for windows-1252**, as the
[Encoding Standard](https://encoding.spec.whatwg.org/) of the WHATWG has them: `iso-8859-1`, `latin1`, `l1`, `cp819`,
`ibm819`, `us-ascii`, `ascii` and the rest of their labels. Text served as iso-8859-1 is windows-1252 far more often
than not, and a browser shows its byte 0x80 as `€` where ISO-8859-1 has a control. The two encodings themselves stay,
[encoding](encoding.md)`::latin1` and `::ascii`, reached by their values; [name_of](name_of.md) still gives their own
names, which this reads back as windows-1252. The five bytes windows-1252 leaves undefined (0x81, 0x8D, 0x8F, 0x90,
0x9D) are the C1 controls of the same value, as the standard has them, so a text decoded as a browser decodes
iso-8859-1 never has a byte that means nothing.

## Parameters

| Parameter | Description |
|---|---|
| `name` | the name, as a `charset` parameter gives it |

## Return value

The encoding, or `nullopt` when the name is not one of the set.

## Complexity

Linear in the number of aliases.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    for (auto name : {"UTF8", "ISO_8859-2", "cp1250", "latin2", "utf16", "latin1", "Shift_JIS"}) {
        auto e = txt::encoding_from_name(name);
        println("{} -> {}", name, e ? txt::name_of(*e) : "unknown");
    }
}
```

Output:

```text
UTF8 -> utf-8
ISO_8859-2 -> iso-8859-2
cp1250 -> windows-1250
latin2 -> iso-8859-2
utf16 -> utf-16le
latin1 -> windows-1252
Shift_JIS -> unknown
```

Shift_JIS is not known here: the program includes no header of [sgcl/txt/encodings/](encodings.md).

## See also

- [name_of](name_of.md): the way back, but for `latin1` and `ascii`, whose names read back as windows-1252
- [decode](decode.md), [encode](encode.md): bytes and text by an encoding's name, in one call
- [encoding](encoding.md)
- [sgcl::txt](README.md)
