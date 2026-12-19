[sgcl](../../../README.md) › [compress](../../README.md) › [mixin](../README.md) › [compressor](README.md)

# sgcl::compress::mixin::compressor\<D\>::compress

```cpp
static vector<byte> compress(string_view text) noexcept;                                 // (1)
template<class O = D>
requires std::same_as<O, D> && requires { typename O::options; }
static vector<byte> compress(string_view text,                                           // (2)
                             const typename O::options& o) noexcept(/* see below */);
```

Compresses a text whole, as its bytes, by the class's own compress of bytes: the result is byte for byte what
`D::compress(data)` or `D::compress(data, o)` gives for a `span<const byte>` of the same bytes. The text is only
read, so it is taken as a [string_view](../../../core/aliases.md), the standard's view under the library's name, and
read where it lies: a [string](../../../core/string/README.md) or a piece of one, a `std::string`, a
`std::string_view`, a literal or a pointer up to its NUL; a null pointer and an array without a NUL are no text
here, as for `std::string_view`, and a literal with a NUL inside is cut there. A text built on each call (a document
node, a type with only an `as_string()`) has no view and is passed as its `.as_string()`, a string made at the call.
No text converts to a span of bytes and no byte container (a `vector<byte>`, a `slice<const byte>`, a span) to the
view, so the bytes go to the class's own forms ([zlib::compress](../../zlib/compress.md) and the others) and the two
never tie.

1. With the class's default options.
2. With `o`, the class's own `options` (`zlib::options` for `zlib`, written as braces, `{.level = 9}`): there for
   every class that has options, all but [snappy](../../snappy/README.md). `O` is `D` itself and is not written: it
   defers the name `D::options` to the call, where the class is complete. It is `noexcept` as far as the class's
   compress of bytes with the options is: for `flate`, `zlib` and `bzip2`, whose options all fit their format.

## How it works

The forms are inline in the header. They make a view of the text's bytes where they lie, with no copy, and call the
class's compress of bytes: they allocate nothing of their own and add no work, so a text costs what its bytes cost,
the encoder's tables and its result on the class's page.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the text to compress, its bytes as they are (UTF-8) |
| `o` | (2) the options of the class: the level and what else its format takes |

## Return value

The compressed bytes, a new vector.

## Complexity

That of the class's compress of bytes: linear in the size of the text, by a factor the level sets.

## Exceptions

- (1) None.
- (2) What the class's compress of bytes with the options throws: none for `flate`, `zlib` and `bzip2`;
  `std::invalid_argument` for an option the format cannot hold in `gzip`, `lzma`, `xz`, `lz4`, `zstd` and `brotli`,
  as each class's page says.

## Example

```cpp
#include <sgcl/compress.h>
#include <sgcl/io.h>
#include <stdexcept>
#include <string>
#include <string_view>

using namespace sgcl;

int main() {
    std::string_view view = "the same words, the same words again";
    std::string text(view);
    const char letters[] = {'z', 'i', 'p', '\0', 'x'};  // read to its NUL, as a string_view reads it
    println("{}", compress::gzip::compress(view) == compress::gzip::compress(text));
    vector<byte> packed = compress::zlib::compress(text, {.level = 9});
    println("{}", packed == compress::zlib::compress(string(text), {.level = 9}));
    auto back = compress::snappy::decompress(compress::snappy::compress(letters));
    println("{}", string(slice<const byte>(*back)));
    try {
        compress::zstd::compress("x", {.window_log = 5});
    } catch (const std::invalid_argument& e) {
        println("{}", e.what());
    }
}
```

Output:

```text
true
true
zip
compress::zstd: a window_log of 10..31
```

## See also

- [zlib::compress](../../zlib/compress.md), [gzip::compress](../../gzip/compress.md) and the other classes' pages:
  compress of bytes, and what each format writes
- [family::compressor](../../family/compressor.md): the family, and what a function over any compressor takes
- [sgcl::compress::mixin::compressor\<D\>](README.md)
