[sgcl](../../README.md) › [codec](../README.md) › [family](README.md)

# sgcl::codec::family::symbol

```cpp
#include <sgcl/codec/family.h>   // or <sgcl/codec.h>

namespace sgcl::codec::family {
    struct symbol;  // static read(image) -> expected<T, error>,
                    // static read_all(image) -> vector<T>, text() -> string,
                    // data() -> vector<byte>, corners(), to_svg() -> string
}
```

The family of the symbols of a symbology: whatever is found in an [image](../image/README.md), one or all of its
kind, gives what it holds as text and as bytes and where it lies, and is drawn, and declares the family in one line.
Its members are [qr](../qr/README.md), QR codes and Micro QR, and [barcode](../barcode/README.md), the linear
barcodes, Data Matrix, Aztec and PDF417. A symbol is made by its own makers (`qr::encode`, `barcode::code128` and
the others), which are no member of the family. The family is static: a function over it takes the full class and
calls its operations through its own type.

## Contract

What a function over `const req::declares<codec::family::symbol> auto&` may call, `read` and `read_all` on the
class.

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `read(image)` | `static read(const image&)`, exactly `expected<T, codec::error>` | the symbol of the kind nearest the image's centre; the [error](../error/README.md) when there is none (`errc::not_found`) or its correction fails | required; the read options as a second argument are each class's | the member's: linear in the pixels and more for a search |
| `read_all(image)` | `static read_all(const image&)`, exactly `vector<T>` | every symbol of the kind found, in reading order; empty when there is none | required | as `read` |
| `text()` | `text() const`, exactly `string` | what the symbol holds, as UTF-8 | required | linear in the content |
| `data()` | `data() const`, exactly `vector<byte>` | what the symbol holds, as the bytes it carries | required | linear in the content |
| `corners()` | `corners() const` | where the symbol is: its four corners as written, in the pixels of the image it was read from; of a symbol made, in modules | required | constant |
| `to_svg()` | `to_svg() const`, exactly `string` | the symbol drawn as SVG, with the member's default border | required | linear in the modules |

The contract asks for no `noexcept`.

`to_image`, `gs1`, `part`, `dark`, the makers and what only one symbology has (a QR code's `version`, a barcode's
`type`) are each class's own, not the family's.

## Implications

`symbol` implies nothing and is implied by nothing.

## Provider

None. Each symbology reads and draws in its own way.

## Value

None. Nothing in the library keeps a symbol whose type it does not know.

## The form of a function

- A function over any symbol takes the full class, `const req::declares<codec::family::symbol> auto& s`, and calls
  `s.text()`: the class's own member runs, a static call, and nothing is made at the call. A function that reads
  symbols of a kind from an image takes the class as a template parameter,
  `template<class S> requires req::declares<S, codec::family::symbol>`, and calls `S::read_all(image)`.
- A test checks membership with `static_assert(req::declares<T, codec::family::symbol>)`, and its negation for a
  type outside the family: [image](../image/README.md), a format, [structured_append](../structured_append.md), a
  class of the program with the six members and no line.

## A class of the program

A class joins by the line, `using families = sgcl::families<codec::family::symbol>;`, and the six members of the
contract's shape; every function of the form above takes it then. A class derived from a member inherits the line
and is no member: its `read` and `read_all` give the base's class.

## Satisfied by

- [qr](../qr/README.md), [barcode](../barcode/README.md);
- a class with the line and the six members.

Not by [image](../image/README.md), the [formats](image_format.md) or [structured_append](../structured_append.md),
nor by a class derived from a symbol, nor by a class with the same members and no line.

## Example

```cpp
#include <sgcl/codec.h>
#include <sgcl/io.h>

using namespace sgcl;

// Any symbol: its text
string first_text(const req::declares<codec::family::symbol> auto& s) {
    return s.text();
}

// Any symbol: every one of its kind in an image
template<class S> requires req::declares<S, codec::family::symbol>
void scan(const codec::image& im) {
    println("{} found", S::read_all(im).size());
}

int main() {
    codec::image label = codec::qr::encode("LOT 4711")->to_image(5);
    auto read = codec::qr::read(label);
    println("{}", read ? first_text(*read) : read.error().message());
    scan<codec::qr>(label);
    scan<codec::barcode>(label);
    println("{} {}", req::declares<codec::barcode, codec::family::symbol>,
            req::declares<codec::image, codec::family::symbol>);
}
```

Output:

```text
LOT 4711
1 found
0 found
true false
```

## See also

- [The families of codec](README.md)
- [qr](../qr/README.md), [barcode](../barcode/README.md): the members
- [image_format](image_format.md): the other family of codec
- [req::declares](../../core/req/declares.md)
