[sgcl](../../README.md) › [codec](../README.md) › family

# sgcl::codec::family

```cpp
#include <sgcl/codec/family.h>   // namespace sgcl::codec::family; or <sgcl/codec.h>

namespace sgcl::codec::family {
    struct image_format;   // static decode(bytes), static decode(const io::reader&), each also with
                           // a const decode_options&
    struct symbol;         // static read(image), static read_all(image), text(), data(), corners(),
                           // to_svg()
}
```

The families of codec say which classes of the module do one thing with one meaning: the file formats of images,
and the symbols made from text or bytes and found in an image. A **family** is a declaration and a contract, never
a base class ([the families of core](../../core/family/README.md)): its tag is an empty type in
`sgcl::codec::family`, and a class says which family it belongs to in one line in its body:

`using families = sgcl::families<codec::family::image_format>;`

Each tag carries its contract, the members the family requires of the full class, and a function that takes any
member asks for the declaration and the contract together, [req::declares](../../core/req/declares.md). Membership
is nominal: a class with the methods and no line is not a member, and one that lists a family without its members
is refused where it is passed, the error saying that the family's contract is not met. Neither family implies another,
and neither has a value: both are **static**. A format and a symbol are called per image, and every member is the
library's or the program's own class, which a function takes whole and calls by name; the class's own method is the one
that runs, a static call, and nothing is made at the call. A format is a class of static functions, an empty aggregate
(`codec::png{}`), so a function over any of them takes it as a template parameter.

Neither family has a **provider**: how a format decodes and what a symbology holds follow the member, which share
the shape of a call and not a body.

## The rules

- **One line declares.** A class lists the family of codec it belongs to in its own `using families =
  sgcl::families<…>;`, after its first `public:`, and has the contract's members under the contract's names. The
  line is an alias, not a base: it adds no subobject, changes no size and no layout (a format stays an empty
  aggregate), and costs nothing at run time.
- **The static form.** A function over any member takes the full class: a template parameter,
  `template<class F> requires req::declares<F, codec::family::image_format>`, for a format;
  `const req::declares<codec::family::symbol> auto&` to ask a symbol, and a template parameter where it reads
  symbols of a kind from an image, `S::read_all(image)`.
- **What a format writes is asked at the call.** `encode`, which every format but [jxl](../jxl/README.md) has, is
  no member of the contract: a function that encodes asks for it in its own `requires`, and fails to compile for
  `jxl` alone.
- **The cost is the class's.** A call through the family's form is a static call of the class's own function:
  nothing is made, kept or looked up at the call.
- **No value.** Nothing in the library keeps a format or a symbol whose type it does not know: [decode](../decode.md)
  and [load](../load.md) tell a file's format by its signature and choose among the formats at run time without
  one.
- **A class of the program.** A class joins a family by the line and the contract's members; every function of the
  form above takes it then as it takes the library's. A type the program cannot change joins through one
  specialization of `sgcl::family_traits<T>` with its `families` line.
- **A derived class** inherits the line of its base: it is a member where it still meets the contract. A class
  derived from a format is one; a class derived from [qr](../qr/README.md) or [barcode](../barcode/README.md) is
  not, since its `read` gives the base's class.
- **A test** checks membership with `static_assert(req::declares<T, codec::family::image_format>)`, and its
  negation for a type outside the family: a class with the methods and no line, a class with the line and a member
  missing.

## Families

The tags of codec, each with its page: the contract as a table, the members, and the form a function and a test
take.

| Family | Header | Description |
|---|---|---|
| [image_format](image_format.md) | `family.h` | a file format of images: the thirteen formats from `png` to `jxl` |
| [symbol](symbol.md) | `family.h` | a symbol made from text or bytes and found in an image: `qr`, `barcode` |

## What each class declares

| Class | Declares |
|---|---|
| [barcode](../barcode/README.md), [qr](../qr/README.md) | `symbol` |
| [bmp](../bmp/README.md), [exr](../exr/README.md), [gif](../gif/README.md), [hdr](../hdr/README.md), [heif](../heif/README.md), [ico](../ico/README.md), [jpeg](../jpeg/README.md), [jxl](../jxl/README.md), [png](../png/README.md), [pnm](../pnm/README.md), [qoi](../qoi/README.md), [tiff](../tiff/README.md), [webp](../webp/README.md) | `image_format` |

[error](../error/README.md) declares [sgcl::family::error](../../core/family/error.md), the family of the library's
errors. Of no family of codec: [image](../image/README.md), [frames](../frames/README.md) and
[metadata](../metadata/README.md), which a format makes or reads; [structured_append](../structured_append.md), a
symbol's place in a sequence.

## See also

- [req::declares](../../core/req/declares.md): the concept that asks for a family
- [the families of core](../../core/family/README.md): the model, `families` and `family_traits`
- [sgcl::codec](../README.md)
- `tests/codec/families.cpp`: every member, the families both ways, every operation through the family's form
