[sgcl](../../README.md) › [codec](../README.md) › [barcode](README.md)

# sgcl::codec::barcode::codabar

```cpp
static expected<barcode, error> codabar(string_view text);
```

Makes a Codabar symbol (EN 798), the barcode of libraries, blood banks and airbills: digits and `- $ : / . +`
between start and stop letters A to D, given at both ends of the text (`A40156B`) or, when it has none, A and A.
Its [text](text.md) is the data between the letters, its [data](data.md) with them.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the characters, with or without their start and stop letters |

## Return value

The barcode, or the [error](../error/README.md): `errc::invalid_argument` for no data, a character outside the set, a
letter A to D inside or at one end only; `errc::too_large` past the bound, "barcode: Codabar holds at most 101 characters, its start and
stop among them, what barcode::read reads back": a text of more than 101 characters at entry, before any work, and
more than 101 with the letters added.

## Complexity

Linear in the length of the text.

## Exceptions

None.

## Notes

A symbol holds at most 101 characters, its start and stop letters among them: 99 of data. Why this figure: it is the
longest symbol [read](read.md) reads back from the default [to_image](to_image.md) kept as PNG under the default
limits, so every symbol the writer makes reads back; the writer's bound and the reader's are one constant. Lifting it
takes readers that find such a symbol, and the two raised together: a reader whose bound was raised to 65 534 characters, given
such a symbol drawn with bars of 32 modules, never found it and spent 25 s and 807 MB a failed read (measured
2026-11-06).

What a symbol holds, its modules (a byte a module), its text and its data, lies in managed memory, the modules at
their exact count: 1772 bytes at most at the bound (101 characters; the blocks the managed heap gives, measured in a
Debug build, where the library counts them).

## Example

```cpp
#include <sgcl/codec.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    codec::barcode made = codec::barcode::codabar("A40156B");
    codec::barcode back = codec::barcode::read(made.to_image(2));
    vector<byte> all = back.data();
    println("{} {}", back.text(), string(reinterpret_cast<const char*>(all.data()), all.size()));
    codec::barcode longest = codec::barcode::codabar(string(99, '1'));
    println("{} read back: {}", longest.text().size(),
            codec::barcode::read(longest.to_image())->text() == longest.text());
    println("{}", codec::barcode::codabar(string(100, '1')).error().message());
}
```

Output:

```text
40156 A40156B
99 read back: true
offset 0: barcode: Codabar holds at most 101 characters, its start and stop among them, what barcode::read reads back
```

## See also

- [sgcl::codec::barcode](README.md)
