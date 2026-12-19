[sgcl](../../README.md) › [codec](../README.md) › [qr](README.md)

# sgcl::codec::qr::read_all

```cpp
static vector<qr> read_all(const image& img, const read_options& o = {});
```

Reads every QR code of an image, as [read](read.md) reads one, in reading order: top to bottom in rows (a row
takes the symbols whose centres lie within half the symbols' median size below its highest), each row left to
right. The passes stop at the first that finds any symbol. A symbol whose error correction fails is left out.

## How it works

As [read](read.md) (the same luminance, passes and budget, on the calling thread), with the pass that finds a symbol
read to its end: every triple of finder patterns tried, the symbols found by two triples or two passes kept once.
The result is one allocation of the vector and the symbols' own states.

## Parameters

| Parameter | Description |
|---|---|
| `img` | the image, of any [pixel format](../pixel_format.md) |
| `o` | how to look ([read_options](../qr-read_options.md)) |

## Return value

The QR codes; empty when there is none.

## Complexity

Linear in the pixels of the image and in the modules of the symbols found.

## Exceptions

None.

## Example

```cpp
#include <sgcl/codec.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    codec::image shelf(320, 160, codec::pixel_format::gray8);
    for (uint32_t y : range(shelf.height())) {
        for (byte& b : shelf.row(y)) {
            b = byte(255);
        }
    }
    uint32_t x0 = 0;
    for (const char* item : {"first", "second"}) {
        codec::image symbol = codec::qr::encode(item)->to_image(4);
        for (uint32_t y : range(symbol.height())) {
            for (uint32_t x : range(symbol.width())) {
                shelf.row(y)[x0 + x] = symbol.row(y)[x];
            }
        }
        x0 += 160;
    }
    for (const codec::qr& code : codec::qr::read_all(shelf)) {
        println("{}", code.text());
    }
}
```

Output:

```text
first
second
```

## See also

- [read](read.md): the one nearest the centre
- [sgcl::codec::qr](README.md)
