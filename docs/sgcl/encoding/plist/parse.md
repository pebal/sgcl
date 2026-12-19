[sgcl](../../README.md) › [encoding](../README.md) › [plist](README.md)

# sgcl::encoding::plist::parse

```cpp
static expected<plist, error> parse(span<const byte> bytes) noexcept;    // (1)
static expected<plist, error> parse(string_view text) noexcept;          // (2)
```

A property list of either form, told by its first bytes ([rules](README.md#rules)): `bplist00` the binary form, any
other the XML one.

1. Of bytes, a file's.
2. Of a text, its bytes as (1) parses them. The text is given as a [string_view](../../core/aliases.md), which every
   text converts to: a string or a piece of one, a `std::string`, a `std::string_view`, a literal, a `char*` or a
   `const char*` up to its NUL. No text converts to the span and no buffer of bytes to the view, so a call never
   ties between the two.

An object of the binary form that several references name, a container too (plistlib writes a container it holds
twice once), is read once and shared: the values are immutable. The values reachable from the top, a shared container
counted at every place it is reached, are at most 4 a byte of the input and 4096 more; arrays each holding the next
twice, a few hundred bytes that would be 2^n values to whatever walks the tree, are refused.

## Parameters

| Parameter | Description |
|---|---|
| `bytes`, `text` | the property list |

## Return value

The value, or the [error](../error/README.md) at its byte. Of the XML form: `invalid_utf8` for a text that is no
UTF-8, `unexpected_end`, `syntax` for markup that is no XML, a root that is no `<plist>`, an element no property list
has, a `<key>` without its value, an integer, a real or a date that does not read (a date past the years 1678 to 2261
too, which a [datetime](../../time/datetime/README.md)'s nanoseconds do not hold, and a day past its month's days,
`2024-02-31`), `invalid_character` for a control character or data that is no base64, `duplicate_key`,
`depth_limit`. Of the binary form: `syntax` for no header or trailer, a trailer, a table or a reference out of the
bytes, a container that holds itself, `unexpected_end`, `out_of_range` (a date past those years too),
`invalid_utf8`, `depth_limit`, `limit_exceeded` for shared containers that hold more values than 4 a byte of the
input.

## Complexity

Linear in the size of the input. Containers nested to 512 levels are read on a stack of the parse's own, not on the
thread's stack: a thread of 128 KB reads the deepest list the parse takes, and a deeper one is `depth_limit`. The first
8 levels lie in the parse's frame; a list deeper than that takes, once, room for as many levels as the limit and the
input allow (in XML a level takes 13 bytes of text at least, in the binary form an object): a block of plain memory of
64 bytes a level in the binary form and 8 in XML, freed when the parse returns, and a managed block of 24 bytes a level,
which the collector takes back.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    string xml = R"(<plist version="1.0"><dict><key>n</key><integer>0x1F</integer></dict></plist>)";
    auto p = encoding::plist::parse(xml).value();
    println(p["n"].as_int());
    string keyless = "<plist><dict><key>a</key></dict></plist>";
    println(encoding::plist::parse(keyless).error().message());
    string date = "<plist><date>2024-02-31T00:00:00Z</date></plist>";
    println(encoding::plist::parse(date).error().message());
}
```

Output:

```text
31
offset 25: a <key> without its value
offset 7: a <date> that is no YYYY-MM-DDTHH:MM:SSZ of the years 1678 to 2261
```

## See also

- [to_xml, to_binary](to_xml.md)
- [sgcl::encoding::plist](README.md)
