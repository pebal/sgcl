[sgcl](../../README.md) › [codec](../README.md) › [barcode](README.md)

# sgcl::codec::barcode::databar

```cpp
static expected<barcode, error> databar(string_view gtin, const databar_options& o = {});
```

Makes a GS1 DataBar Omnidirectional symbol (ISO/IEC 24724) of a GTIN: 13 digits (the check digit added), 14 (the
last checked) or `(01)` and 14. Two pairs of characters around two finder patterns, 96 modules, readable at any
angle; `o.truncated` makes it 13 modules tall instead of 33 (Truncated), `o.stacked` two rows (Stacked, and with
`truncated` false Stacked Omnidirectional), for small items: fresh food, coupons. Its [text](text.md) is
`(01)` and the 14 digits, [gs1](gs1.md) true.

## Parameters

| Parameter | Description |
|---|---|
| `gtin` | the GTIN |
| `o` | the layout ([databar_options](../barcode-databar_options.md)) |

## Return value

The barcode, or the [error](../error/README.md) `errc::invalid_argument` for other than 13 or 14 digits or a check
digit that does not match.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/codec.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    codec::barcode item = codec::barcode::databar("0950110153000");
    println("{} {}x{}", item.text(), item.width(), item.height());
    codec::image small = codec::barcode::databar("0950110153000", {.truncated = true})->to_image(2);
    println("{}", codec::barcode::read(small)->text());
}
```

Output:

```text
(01)09501101530003 96x1
(01)09501101530003
```

## See also

- [databar_options](../barcode-databar_options.md)
- [databar_expanded](databar_expanded.md)
- [sgcl::codec::barcode](README.md)
