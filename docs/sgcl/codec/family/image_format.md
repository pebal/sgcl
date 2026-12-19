[sgcl](../../README.md) › [codec](../README.md) › [family](README.md)

# sgcl::codec::family::image_format

```cpp
#include <sgcl/codec/family.h>   // or <sgcl/codec.h>

namespace sgcl::codec::family {
    struct image_format;  // static decode(span<const byte>[, const decode_options&]),
                          // static decode(const io::reader&[, const decode_options&]) -> expected<image, error>
}
```

The family of the file formats of images: whatever decodes a file of its format into an
[image](../image/README.md), from bytes in memory or from a stream as it comes, as static functions of a class, and
declares the family in one line. Its members are the thirteen of this module, [png](../png/README.md),
[jpeg](../jpeg/README.md), [gif](../gif/README.md), [webp](../webp/README.md), [heif](../heif/README.md),
[tiff](../tiff/README.md), [bmp](../bmp/README.md), [ico](../ico/README.md), [qoi](../qoi/README.md),
[pnm](../pnm/README.md), [hdr](../hdr/README.md), [exr](../exr/README.md) and [jxl](../jxl/README.md), each an empty
aggregate of static functions with the types of its format beside them. It is a family of **types**: a function
over any format takes the class as a template parameter and calls `F::decode(data)`, or
`F::decode(data, options)` with the [decode_options](../decode_options.md) it wants. The family is static: its
operations are called on a type the function names, and nothing in the library keeps a format whose type it does not
know.

## Contract

What a function over a class `F` with `req::declares<F, codec::family::image_format>` may call, all four static.

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `decode(data)` | `static decode(span<const byte>)`, exactly `expected<image, codec::error>` | the image of a file in memory, in its file's own pixel format; the [error](../error/README.md) of a file that is not of the format or is damaged, and a size past the default [limits](../limits.md) | required | linear in the pixels |
| `decode(in)` | `static decode(const io::reader&)`, exactly `expected<image, codec::error>` | the same, read from a stream as it comes; a failure of the stream is `errc::io` | required | linear in the pixels; the memory the image and a constant, but for the formats the [module's rule](../README.md#the-rules) names |
| `decode(data, o)` | `static decode(span<const byte>, const decode_options&)`, exactly `expected<image, codec::error>` | the image of a file in memory with the [decode_options](../decode_options.md) `o`: its limits checked against the size the file gives before anything is decoded (`errc::too_large`), the pixel format `o.want` | required; a default argument of the form above serves both | linear in the pixels |
| `decode(in, o)` | `static decode(const io::reader&, const decode_options&)`, exactly `expected<image, codec::error>` | the same from a stream | required; a default argument of the form above serves both | as `decode(in)` |

The contract asks for no `noexcept`; every member of the library declares the decoding of bytes `noexcept`.

`encode`, which every format but [jxl](../jxl/README.md) has, is the class's own and asked for at the call that needs
it, with `requires { F::encode(image); }`; so are a format's options, `frames` of an animation (gif, png, webp) and
`decode_all` of the pages or entries (tiff, ico).

## Implications

`image_format` implies nothing and is implied by nothing.

## Provider

None. Each format decodes in its own way.

## Value

None. Nothing in the library keeps a format whose type it does not know; [decode](../decode.md) and
[load](../load.md) tell a file's format by its signature.

## The form of a function

- A function over any format takes the class as a template parameter,
  `template<class F> requires req::declares<F, codec::family::image_format>`, and calls `F::decode(data)`: the
  class's own static function runs, and nothing is made at the call. An object of the class,
  `const req::declares<codec::family::image_format> auto& f`, works as well, `f.decode(data)` a static called
  through an object (`codec::png{}`).
- A function that encodes asks for `encode` in its own `requires`, so that `jxl` is refused at its call.
- A test checks membership with `static_assert(req::declares<T, codec::family::image_format>)`, and its negation
  for a type outside the family: [image](../image/README.md), [qr](../qr/README.md), a class of the program with the
  functions and no line, and one with the line whose `decode` takes no options.

## A class of the program

A class joins by the line, `using families = sgcl::families<codec::family::image_format>;`, and the static
functions of the contract's shape: `decode` of bytes and of a stream, each also with a `decode_options` (two functions
whose options have a default argument serve all four); every function of the form above takes it then. A class
whose `decode` takes no options is not a member, its line notwithstanding: `req::declares` is false for it, and a
function of the form above refuses it at the call. A class derived from a member inherits its line and its statics,
and is a member too.

A type the program cannot change joins by one specialization in place of the line,
`template<> struct sgcl::family_traits<T> { using families = sgcl::families<codec::family::image_format>; };`, where
the type has the four forms of `decode` itself. One without them cannot join so, since the contract asks for the
type's own static functions: the program writes a class of its own whose `decode` calls the type's, as
`versioned_png` below calls `png`'s.

## Satisfied by

- the thirteen formats of this module above;
- a class with the line and the four forms of `decode`, or a type with them and the program's `family_traits`;
- a class derived from one of them.

Not by [image](../image/README.md), [frames](../frames/README.md) or [metadata](../metadata/README.md), nor by the
[symbols](symbol.md), nor by a class with the same functions and no line.

## Example

```cpp
#include <sgcl/codec.h>
#include <sgcl/io.h>

using namespace sgcl;

// Any format that writes: encode, then decode back to the same size
template<class F>
    requires req::declares<F, codec::family::image_format> && requires(codec::image im) {
        F::encode(im);
    }
bool same_size(const codec::image& im) {
    auto bytes = F::encode(im);
    auto back = bytes ? F::decode(*bytes) : unexpected(bytes.error());
    return back && back->width() == im.width() && back->height() == im.height();
}

// Any format: whether a file of it decodes, and within a number of pixels
template<class F> requires req::declares<F, codec::family::image_format>
bool decodes(span<const byte> file) {
    return F::decode(file).has_value();
}

template<class F> requires req::declares<F, codec::family::image_format>
bool fits(span<const byte> file, uint64_t pixels) {
    return F::decode(file, {.limits = {.max_pixels = pixels}}).has_value();
}

// A format of the program: a PNG behind one byte of version, 1
struct versioned_png {
    using families = sgcl::families<codec::family::image_format>;

    static expected<codec::image, codec::error> decode(span<const byte> data,
                                                       const codec::decode_options& o = {}) {
        if (data.empty() || data[0] != byte(1)) {
            return unexpected(codec::error(codec::errc::corrupt, 0));
        }
        return codec::png::decode(data.subspan(1), o);
    }

    static expected<codec::image, codec::error> decode(const io::reader& in,
                                                       const codec::decode_options& o = {}) {
        byte version{};
        auto got = in.read_full(span<byte>(&version, 1));
        if (!got || *got != 1 || version != byte(1)) {
            return unexpected(codec::error(codec::errc::corrupt, 0));
        }
        return codec::png::decode(in, o);
    }
};

int main() {
    codec::image im = codec::qr::encode("hello")->to_image();
    println("{} {} {}", same_size<codec::png>(im), same_size<codec::qoi>(im),
            same_size<codec::bmp>(im));
    vector<byte> file = *codec::png::encode(im);
    println("{} {}", decodes<codec::png>(file), decodes<codec::jpeg>(file));
    vector<byte> ours = {byte(1)};
    ours.insert(ours.end(), file.begin(), file.end());
    println("{} {} {}", decodes<versioned_png>(ours), fits<versioned_png>(ours, 100),
            fits<codec::png>(file, 100));
    println("{} {} {}", req::declares<codec::jxl, codec::family::image_format>,
            req::declares<versioned_png, codec::family::image_format>,
            req::declares<codec::image, codec::family::image_format>);
}
```

Output:

```text
true true true
true false
true false false
true true false
```

## See also

- [The families of codec](README.md)
- [decode](../decode.md): a file of any format, told by its signature
- [symbol](symbol.md): the other family of codec
- [req::declares](../../core/req/declares.md)
