[sgcl](../../../README.md) › [compress](../../README.md) › [mixin](../README.md)

# sgcl::compress::mixin::compressor\<D\>

```cpp
#include <sgcl/compress/mixin/compressor.h>   // or <sgcl/compress.h>

namespace sgcl::compress::mixin {
    template<class D>
    class compressor;
}
```

`sgcl::compress::mixin::compressor<D>` is the provider of [family::compressor](../../family/compressor.md), the
shape every format of one stream with the whole of the data in memory shares, over one primitive of the class that
derives it: the static `D::compress(span<const byte>)`, and the same with `D::options` where the class has
them. The provider gives, once for every format, the form of [compress](compress.md) for text: a
`string_view` (a string or a piece of one, a `std::string`, a literal), compressed as the text's bytes where they
lie by the class's own compress of bytes, so `compress::zstd::compress("hello")` is the class's compress of the five
bytes of `"hello"` in every format. The class gives what only it knows, the contract of the family: `compress` and
`decompress` of bytes; the options, the limits and the rest of its format are its own.

Every compressor of this module derives it: [flate](../../flate/README.md), [zlib](../../zlib/README.md),
[gzip](../../gzip/README.md), [bzip2](../../bzip2/README.md), [lzma](../../lzma/README.md), [xz](../../xz/README.md),
[lz4](../../lz4/README.md), [snappy](../../snappy/README.md), [zstd](../../zstd/README.md) and
[brotli](../../brotli/README.md). The class declares the family in its own `families` line; the provider declares
nothing. It has no virtual function and no state of its own.

## Rules

- **What the class gives.** `D` names itself as the argument (`class zlib : public compress::mixin::compressor<zlib>`),
  declares [family::compressor](../../family/compressor.md) in its own line, and has the static
  `compress(span<const byte>)` and `decompress(span<const byte>)`; the form with options asks it for
  `compress(span<const byte>, const options&)`. Every form of the provider is a static function, so it
  reaches the class by its name, `D::compress`.
- **The class's own method hides the provider's** by ordinary lookup: a class that declares its own `compress`
  names the provider's forms beside it with `using compressor::compress;`.
- **The options are the class's own.** The form with options takes `D::options` and no other class's:
  `zlib::compress("x", gzip::options{})` does not compile, and the braces alone name the class's,
  `zlib::compress("x", {.level = 9})`. The form takes part only for a class that has options; a class without them
  ([snappy](../../snappy/README.md)) has the form without them only.
- **An empty base.** The class keeps its size and its layout: a compressor stays an empty aggregate of static
  functions, `compress::zlib{}`, copied trivially. The provider's default constructor is public, its copy
  constructor and assignment protected: it is copied only with its class, never taken by value apart from it.
- **Not lzw.** [lzw](../../lzw/README.md) has no form of the data alone, its compress and decompress take an order
  of bits and a width of the codes, so it does not derive the provider and is no member of the family.
- **The families it looks at.** None: it calls the class's own members by name, whatever else the class declares.

## Template parameters

| Parameter | Description |
|---|---|
| `D` | The compressor that derives the provider and names itself as the argument (`class zlib : public compress::mixin::compressor<zlib>`). It declares [family::compressor](../../family/compressor.md) in its own line and has the static `compress(span<const byte>)` and, where it has `options`, `compress(span<const byte>, const options&)`. |

## Member functions

| Function | Description |
|---|---|
| `(constructor)` | public and default; the copy constructor and the assignment protected |

#### Operations

| Function | Description |
|---|---|
| [compress](compress.md) | a text compressed, taken as a `string_view` (a string or a piece of one, a `std::string`, a literal), with the class's options or without (static) |

## Example

```cpp
#include <sgcl/compress.h>
#include <sgcl/io.h>

#include <cstddef>

using namespace sgcl;

// A compressor of the program: a run-length code, a count and a byte per run;
// the provider gives the form of text beside the class's own two statics
class rle
: public compress::mixin::compressor<rle> {
public:
    using families = sgcl::families<compress::family::compressor>;
    using compressor::compress;

    static vector<byte> compress(span<const byte> data) {
        vector<byte> out;
        for (size_t i = 0; i < data.size();) {
            size_t run = 1;
            while (i + run < data.size() && run < 255 && data[i + run] == data[i]) {
                ++run;
            }
            out.push_back(byte(run));
            out.push_back(data[i]);
            i += run;
        }
        return out;
    }

    static expected<vector<byte>, compress::error> decompress(span<const byte> data) {
        if (data.size() % 2 != 0) {
            return unexpected(compress::error(compress::errc::corrupt, data.size() - 1));
        }
        vector<byte> out;
        for (size_t i = 0; i < data.size(); i += 2) {
            for (int k = 0; k < std::to_integer<int>(data[i]); ++k) {
                out.push_back(data[i + 1]);
            }
        }
        return out;
    }
};

int main() {
    vector<byte> packed = rle::compress("aaaabbbcc");  // the provider's form for text
    auto back = rle::decompress(packed);
    println("{} bytes, back {}", packed.size(), back && string(slice<const byte>(*back)) == "aaaabbbcc");
    vector<byte> cut = {byte(4)};
    println("{}", rle::decompress(cut).has_value());
}
```

Output:

```text
6 bytes, back true
false
```

## See also

- [family::compressor](../../family/compressor.md): what `D` declares and has, and what a function over any member
  takes
- [family::stream_writer](../../family/stream_writer.md), [family::stream_reader](../../family/stream_reader.md):
  the streams of the same formats
- [req::declares](../../../core/req/declares.md): how a function takes a member and a test checks one
- [the mixins of compress](../README.md)
