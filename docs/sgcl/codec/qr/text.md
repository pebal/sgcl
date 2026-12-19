[sgcl](../../README.md) › [codec](../README.md) › [qr](README.md)

# sgcl::codec::qr::text

```cpp
string text() const;
```

The message as UTF-8. Of a symbol read: each segment by the character set its ECI names (UTF-8, the ISO 8859 parts,
the Windows code pages, UTF-16 and UTF-32, Shift JIS, code page 437; bytes under no ECI as UTF-8 where they are valid
UTF-8, else as ISO-8859-1, the standard's default), Kanji as its characters, GS1 element strings as `(01)…(17)…` when
FNC1 stands first. A segment of Big5, GB2312, EUC-KR, GBK or GB18030 (ECI 28 to 32) is not decoded yet: its ASCII
bytes stay, every other byte is U+FFFD, and [data](data.md) has them as they are. Of a symbol made: the text given to
[encode](encode.md), or its bytes.

## Parameters

None.

## Return value

The text.

## Complexity

Linear in the message.

## Exceptions

None.

## Example

```cpp
#include <sgcl/codec.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    codec::qr made = codec::qr::encode("日本語");
    codec::qr back = codec::qr::read(made.to_image());
    println("{} {}", made.text(), back.text());
    println("{} {}", made.data().size(), back.data().size());
}
```

Output:

```text
日本語 日本語
9 6
```

## See also

- [data](data.md): the bytes as carried (Kanji as Shift JIS)
- [sgcl::codec::qr](README.md)
