[sgcl](../../README.md) › [compress](../README.md) › [family](README.md)

# sgcl::compress::family::compressor

```cpp
#include <sgcl/compress/family.h>   // or <sgcl/compress.h>

namespace sgcl::compress::family {
    struct compressor;  // static compress(bytes) -> vector<byte>,
                        // static decompress(bytes) -> expected<vector<byte>, error>
}
```

The family of the formats of one stream with the whole of the data in memory either way: whatever compresses
bytes into a new vector and gives them back or says why it cannot, as static functions of a class, and declares
the family in one line. Its members are the ten of this module, [flate](../flate/README.md),
[zlib](../zlib/README.md), [gzip](../gzip/README.md), [bzip2](../bzip2/README.md), [lzma](../lzma/README.md),
[xz](../xz/README.md), [lz4](../lz4/README.md), [snappy](../snappy/README.md), [zstd](../zstd/README.md) and
[brotli](../brotli/README.md), each an empty aggregate of static functions with the types of its format beside them.
It is a family of **types**: a function over any compressor takes the class as a template parameter and calls
`C::compress(data)`. The family is static: its operations are called on a type the function names, and nothing in the
library keeps a compressor whose type it does not know.

## Contract

What a function over a class `C` with `req::declares<C, compress::family::compressor>` may call, both static.

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `compress(data)` | `static compress(span<const byte>)`, exactly `vector<byte>` | the data compressed whole at the format's default level; it never fails | required | linear in the data, by a factor the level sets |
| `decompress(data)` | `static decompress(span<const byte>)`, exactly `expected<vector<byte>, compress::error>` | the data decompressed whole and checked, within the default [limits](../limits.md); the [error](../error/README.md) of corrupt or cut data | required | linear in the output |

The contract asks for no `noexcept`; every member of the library declares both `noexcept`, but gzip's `decompress`.

`compress` of a text, the forms with the class's `options`, `decompress` with [limits](../limits.md), and the
block forms of lz4 and snappy are not the family's: the forms of text are the provider's, the others each class's
own.

## Implications

`compressor` implies nothing and is implied by nothing.

## Provider

[mixin::compressor\<D\>](../mixin/compressor/README.md) gives a member, over the class's own compress of bytes,
[compress](../mixin/compressor/compress.md) of a text, taken as a `string_view` (a string or a piece of one, a
`std::string`, a literal), the text's bytes compressed where they lie with no copy, and the same with the class's
`options` where it has them. Every member of the library derives it. It looks at no family and declares nothing.

## Value

None. Nothing in the library keeps a compressor whose type it does not know: code that picks a format at run time
(an HTTP `Content-Encoding`, a tar's wrapper) holds a stream as an [io::writer](../../io/writer/README.md) or an
[io::reader](../../io/reader/README.md).

## The form of a function

- A function over any compressor takes the class as a template parameter,
  `template<class C> requires req::declares<C, compress::family::compressor>`, and calls `C::compress(data)` and
  `C::decompress(data)`: the class's own static functions run, and nothing is made at the call. An object of the
  class, `const req::declares<compress::family::compressor> auto& c`, works as well, `c.compress(data)` a static
  called through an object (`compress::zlib{}`).
- A function over the family passes a [string](../../core/string/README.md) as its bytes, `C::compress(s.as_span())`:
  the form of text is the provider's, not the family's. One that passes the text itself (a literal, a
  `std::string`, a `string_view`) asks for the provider's form in its own `requires`: a member of the family need
  not derive the provider.
- A test checks membership with `static_assert(req::declares<T, compress::family::compressor>)`, and its negation
  for a type outside the family: [lzw](../lzw/README.md), a stream ([zlib::writer](../zlib-writer/README.md)), a
  class of the program with the two functions and no line, one with the line and `decompress` missing.

## A class of the program

A class joins by the line, `using families = sgcl::families<compress::family::compressor>;`, and the two static
functions of the contract's shape; every function of the form above takes it then. It derives
[mixin::compressor](../mixin/compressor/README.md) for the forms of text, and names them beside its own compress of
bytes, `using compressor::compress;`. A class derived from a member inherits its line and its statics, and is a
member too.

## Satisfied by

- the ten compressors of this module above;
- a class with the line and the two static functions, with or without the provider;
- a class derived from one of them.

Not by [lzw](../lzw/README.md): its compress and decompress take an order of bits and a width of the codes, so it
has no form of the data alone; its writer and reader are members of [stream_writer](stream_writer.md) and
[stream_reader](stream_reader.md). Not by the readers and writers of the streams, nor by the
[levels](../level/README.md), nor by a class with the same functions and no line.

## Example

```cpp
#include <sgcl/compress.h>
#include <sgcl/io.h>

#include <algorithm>

using namespace sgcl;

// Any compressor: a family of types, so a template parameter
template<class C> requires req::declares<C, compress::family::compressor>
void round_trip(const string& name, span<const byte> data) {
    vector<byte> packed = C::compress(data);
    auto back = C::decompress(packed);
    println("{}: {} -> {} bytes, back {}", name, data.size(), packed.size(),
            back && std::ranges::equal(*back, data));
}

int main() {
    string text = string("a line of text, ").repeat(64);
    round_trip<compress::gzip>("gzip", text.as_span());
    round_trip<compress::zstd>("zstd", text.as_span());
    round_trip<compress::snappy>("snappy", text.as_span());
    println("{} {}", req::declares<compress::lzw, compress::family::compressor>,
            req::declares<compress::zlib::writer, compress::family::compressor>);
}
```

Output:

```text
gzip: 1024 -> 44 bytes, back true
zstd: 1024 -> 37 bytes, back true
snappy: 1024 -> 85 bytes, back true
false false
```

A class of the program, with the line, the contract and the provider, and a class derived from a member:

```cpp
#include <sgcl/compress.h>
#include <sgcl/io.h>

using namespace sgcl;

// The program's format: every byte flipped, the line, the two statics and the provider for text
struct flip : compress::mixin::compressor<flip> {
    using families = sgcl::families<compress::family::compressor>;
    static vector<byte> compress(span<const byte> data) noexcept {
        vector<byte> out(data.begin(), data.end());
        for (byte& b : out) {
            b = ~b;
        }
        return out;
    }
    using compressor::compress;
    static expected<vector<byte>, compress::error>
    decompress(span<const byte> data) noexcept {
        return compress(data);
    }
};

// A class derived from a member inherits its line
struct my_zlib : compress::zlib {};

// Any compressor: the text back
template<class C> requires req::declares<C, compress::family::compressor>
string back(const string& text) {
    return string(slice<const byte>(*C::decompress(C::compress(text.as_span()))));
}

int main() {
    println("{}", back<flip>("flipped and back"));
    println("{}", back<my_zlib>("through zlib"));
    println("{}", flip::compress("AB")[0] == byte(0xBE));  // the provider's form of a literal
}
```

Output:

```text
flipped and back
through zlib
true
```

## See also

- [The families of compress](README.md)
- [mixin::compressor](../mixin/compressor/README.md): the provider, the forms of compress for any text
- [stream_writer](stream_writer.md), [stream_reader](stream_reader.md): the streams of the same formats
- [req::declares](../../core/req/declares.md)
