[sgcl](../../README.md) › [codec](../README.md) › [barcode](README.md)

# sgcl::codec::barcode::add_on

```cpp
string add_on() const;
```

The digits of an EAN-13, UPC-A or UPC-E symbol's add-on: two (a magazine's issue) or five (a book's price, "5" and
the price in US cents, or another currency's code), printed a few modules to the right of the symbol. Empty for a
symbol without one. The [text](text.md) of the symbol is its own digits alone.

## Parameters

None.

## Return value

The add-on's digits, or an empty string.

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
    codec::image cover = codec::barcode::ean13("9781234567897", "51995")->to_image(2);
    codec::barcode code = codec::barcode::read(cover);
    println("{} {}", code.text(), code.add_on());
}
```

Output:

```text
9781234567897 51995
```

## See also

- [ean13](ean13.md), [upca](upca.md), [upce](upce.md)
- [sgcl::codec::barcode](README.md)
