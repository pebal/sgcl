[sgcl](../README.md) › [txt](README.md)

# sgcl::txt::encoding

```cpp
#include <sgcl/txt/encoding.h>   // or <sgcl/txt.h>

namespace sgcl::txt {
    enum class encoding : uint8_t {
        utf8, utf16le, utf16be, utf32le, utf32be, ascii, latin1,
        ibm866, iso8859_2, iso8859_3, iso8859_4, iso8859_5, iso8859_6, iso8859_7, iso8859_8,
        iso8859_10, iso8859_13, iso8859_14, iso8859_15, iso8859_16, koi8_r, koi8_u, macintosh,
        windows874, windows1250, windows1251, windows1252, windows1253, windows1254, windows1255,
        windows1256, windows1257, windows1258, x_mac_cyrillic,
        shift_jis, euc_jp, iso_2022_jp, gbk, gb18030, big5, euc_kr
    };
}
```

An encoding text may arrive in or have to leave in: the two other encodings of Unicode itself — UTF-16 at the edge of
a Windows system call, UTF-32 where a code point is an integer — ASCII and ISO-8859-1, the 27 single byte encodings
the Encoding Standard of the WHATWG lists, what a browser must understand, which is what a file or a web page may
still arrive in: bytes in `iso-8859-2` announced by an HTTP header, a file written by a program from the nineties —
and the seven multi byte encodings of the same list, Japanese, Chinese and Korean, whose tables are
[optional headers](encodings.md). The library keeps text in UTF-8 and nothing here changes that: everything [decode](decode.md)s to a
[string](../core/string/README.md) and everything [encode](encode.md)s from one.

An encoding is a value, not a tag, and this is the one place in the module where that is so. Elsewhere — the four
normalization forms — the choice is made when the program is written, so a tag costs nothing and saves a table;
here the name comes out of a header while the program runs (`charset=iso-8859-2`,
[encoding_from_name](encoding_from_name.md)), and nothing can be chosen beforehand.

## Rules

- **Nothing is refused.** A byte that means nothing in its encoding decodes to one `U+FFFD`, and so does each
  maximal subpart of invalid UTF-8 or UTF-16 ([decode](decode.md)); a character an encoding cannot write is
  encoded as `'?'`, what every library that does this has always done and what a reader can at least see. Neither throws, and neither stops the rest of the text from coming
  through. A program that must not store a changed text decodes with [strict](strict_t.md), which gives the first
  such byte instead ([decode_error](decode_error/README.md)).
- **The multi byte encodings.** Shift_JIS, EUC-JP, ISO-2022-JP, GBK, gb18030, Big5 and EUC-KR are decoded and
  encoded as the WHATWG's standard says, from its own indexes, and their tables are optional headers
  ([encodings](encodings.md)): `decode` is one function over a value known only while the program runs, so whatever
  it can reach every program that decodes anything would link, some four hundred kilobytes for a program that reads
  ISO-8859-2. Without its header an encoding's name is not known — `encoding_from_name` answers `nullopt`, so a
  program that meets one in a header says it does not know it — and named in code it has no table:
  [has_tables](has_tables.md) says which.
- **The tables of the single byte encodings.** They are the Encoding Standard's own indexes, as the multi byte ones
  are ([encodings](encodings.md)), read as its single byte decoder and encoder read them: a byte below 0x80 is its
  own code point; a byte from 0x80 is the code point the index gives it, and nothing where the index gives none; a
  character is written as the first byte the index gives it, and as `'?'` where it gives none. Where a code page's
  own table leaves a byte from 0x80 to 0x9F undefined, the index gives it the C1 control of the same value, as it
  does windows-1252's five ([encoding_from_name](encoding_from_name.md)), so that byte decodes to the control and the
  control is written back as that byte: windows-874 has 23 such bytes, windows-1250 five (0x81, 0x83, 0x88, 0x90,
  0x98), windows-1251 one (0x98), windows-1253 14, windows-1254 seven, windows-1255 12, windows-1257 ten and
  windows-1258 nine. windows-1255 0xCA is `U+05BA`, the holam haser for vav. `koi8-u` is the standard's, which is
  KOI8-RU: 0xAE and 0xBE are the Belarusian short u, `ў` and `Ў` (`U+045E`, `U+040E`), where KOI8-U of RFC 2319 has
  two box drawing characters, `╝` and `╬`, which `koi8-u` does not write; `koi8-r` keeps them. The set is the
  standard's list, what a file or a page may still arrive in. The enumeration, the preferred names, the aliases and
  the tables are written by one list in the generator, so none of them can drift from the others, and the generator
  asserts that every index gives its bytes from 0x80 only code points from 0x80, and no code point to two bytes.
- **The size.** The tables of the single byte encodings are 33.8 KB, about 1.2 KB an encoding: 256 code points one
  way, and the way back a table of 256 slots keyed by the code point, 1.13 probes on the average and 8 at the most.
  ISO-8859-1 has no table — its byte is its code point — and neither has ASCII.
- **What it is held to.** The 27 single byte encodings are held to Go's `golang.org/x/text`, an implementation of
  the same standard from other hands: every one of their 256 bytes, strict and replacing, and every code point to
  `U+10FFFF` written in each. Go differs from the standard by one rule, and there the tests hold the index: a byte
  an index gives a C1 control is nothing to Go, which writes no byte for the control (the 32 bytes from 0x80 to 0x9F
  of the twelve ISO-8859 parts, windows-1252's five and the windows code pages' bytes above). ISO-8859-1, ASCII and
  the encodings of Unicode are held to Python's own codecs: every byte of the first two, and nine texts encoded in
  each of the seven and decoded back — the question mark for what an encoding cannot write included, since Python's
  `errors="replace"` writes the same one. The multi byte encodings are held to Go's `golang.org/x/text` (every two
  byte sequence and every code point) and to the standard's own cases of error handling ([encodings](encodings.md)).

| Value | Description |
|---|---|
| `utf8` | UTF-8, `utf-8`: what the library keeps text in |
| `utf16le` | UTF-16, the low byte first, `utf-16le` |
| `utf16be` | UTF-16, the high byte first, `utf-16be` |
| `utf32le` | UTF-32, the low byte first, `utf-32le` |
| `utf32be` | UTF-32, the high byte first, `utf-32be` |
| `ascii` | `us-ascii`: a byte above 127 is no character; reached by its value, its name and labels being windows-1252's ([encoding_from_name](encoding_from_name.md)) |
| `latin1` | ISO-8859-1, `iso-8859-1`: every byte its own code point, no table; reached by its value, its name and labels being windows-1252's |
| `ibm866` | the Cyrillic code page of DOS, `ibm866` |
| `iso8859_2` | Central European, `iso-8859-2` |
| `iso8859_3` | South European, `iso-8859-3` |
| `iso8859_4` | North European, `iso-8859-4` |
| `iso8859_5` | Cyrillic, `iso-8859-5` |
| `iso8859_6` | Arabic, `iso-8859-6` |
| `iso8859_7` | Greek, `iso-8859-7` |
| `iso8859_8` | Hebrew, `iso-8859-8` |
| `iso8859_10` | Nordic, `iso-8859-10` |
| `iso8859_13` | Baltic, `iso-8859-13` |
| `iso8859_14` | Celtic, `iso-8859-14` |
| `iso8859_15` | Western European with the euro sign, `iso-8859-15` |
| `iso8859_16` | South-Eastern European, `iso-8859-16` |
| `koi8_r` | Russian, `koi8-r` |
| `koi8_u` | Ukrainian and Belarusian, `koi8-u`, the KOI8-RU of the Encoding Standard: 0xAE and 0xBE are `ў` and `Ў` |
| `macintosh` | Mac OS Roman, `macintosh` |
| `windows874` | Thai, `windows-874` |
| `windows1250` | Central European, `windows-1250` |
| `windows1251` | Cyrillic, `windows-1251` |
| `windows1252` | Western European, `windows-1252`, and what the labels of ISO-8859-1 and ASCII stand for; the five bytes its code page leaves undefined are the C1 controls of the same value, as the Encoding Standard has them |
| `windows1253` | Greek, `windows-1253` |
| `windows1254` | Turkish, `windows-1254` |
| `windows1255` | Hebrew, `windows-1255` |
| `windows1256` | Arabic, `windows-1256` |
| `windows1257` | Baltic, `windows-1257` |
| `windows1258` | Vietnamese, `windows-1258` |
| `x_mac_cyrillic` | Mac OS Cyrillic, `x-mac-cyrillic` |
| `shift_jis` | Japanese, `shift_jis` (windows-31j, as the WHATWG defines it): `sgcl/txt/encodings/japanese.h` |
| `euc_jp` | Japanese, `euc-jp`, JIS X 0212 read: `japanese.h` |
| `iso_2022_jp` | Japanese mail's seven bits with escapes, `iso-2022-jp`: `japanese.h` |
| `gbk` | Simplified Chinese, `gbk` (gb2312 is a name of it): `simplified_chinese.h` |
| `gb18030` | Simplified Chinese with four byte sequences for every code point, `gb18030`: `simplified_chinese.h` |
| `big5` | Traditional Chinese, `big5` (Big5-HKSCS): `traditional_chinese.h` |
| `euc_kr` | Korean, `euc-kr` (windows-949): `korean.h` |

## Example

A page arrives with a header saying what it is in:

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    string text = "Zażółć gęślą jaźń — 日";
    for (auto name : {"utf-8", "utf-16le", "iso-8859-2", "windows-1250", "us-ascii"}) {
        auto e = txt::encoding_from_name(name);
        auto bytes = txt::encode(text, *e);
        println("{}: {} bytes -> {}", txt::name_of(*e), bytes.size(), txt::decode(bytes, *e));
    }
}
```

Output:

```text
utf-8: 34 bytes -> Zażółć gęślą jaźń — 日
utf-16le: 42 bytes -> Zażółć gęślą jaźń — 日
iso-8859-2: 21 bytes -> Zażółć gęślą jaźń ? ?
windows-1250: 21 bytes -> Zażółć gęślą jaźń — ?
windows-1252: 21 bytes -> Za?ó?? g??l? ja?? — ?
```

## See also

- [decode](decode.md), [encode](encode.md): the bytes of an encoding and the text
- [encoding_from_name](encoding_from_name.md), [name_of](name_of.md): the names a header uses
- [detect_bom](detect_bom.md): what a byte order mark says
- [encodings](encodings.md), [has_tables](has_tables.md), [decoder](decoder/README.md): the multi byte encodings and a
  text in pieces
- [to_utf16](to_utf16.md), [to_utf32](to_utf32.md): UTF-16 and UTF-32 as units
- [sgcl::txt](README.md)
