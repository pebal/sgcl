[sgcl](../../README.md) › [compress](../README.md) › [lzw](../lzw/README.md) › [reader](README.md)

# sgcl::compress::lzw::reader::reader

```cpp
reader() noexcept = default;                                 // (1)
reader(const io::reader& in, order o, int literal_width);    // (2)
reader(const reader& other) noexcept;                        // (3), implicitly declared
reader(reader&& other) noexcept;                             // (4), implicitly declared
```

Constructs a reader of the LZW codes read from `in`, packed in the bit order `o`, of literals of `literal_width` bits.
Nothing is read yet.

1. A reader that holds none: `!r`. `operator bool` and `==` work on it, and every other operation throws
   `std::logic_error` at the call, an async form before its task is made; it is given a reader by an assignment.
2. A reader of the codes `in` gives, in the bit order `o`, of literals of `literal_width` bits.
3. A handle of the same reader as `other`: one position, one decoder and one error, shared.
4. The same; `other` keeps holding it, a move of the word being a copy.

## Parameters

| Parameter | Description |
|---|---|
| `in` | the reader the codes come from |
| `o` | the order of the bits in the bytes ([lzw::order](../lzw-order.md)) |
| `literal_width` | the bits of a literal, 2 to 8 |
| `other` | the handle whose reader this one shares |

## Complexity

Constant: one managed state is made, with the decoder (about 24 KB of plain memory) and an output of 1 KB; the input
comes with the first read.

## Exceptions

- (2) `std::invalid_argument` when `in` is an empty reader (default-constructed, or made of an empty stream or a null
  pointer); nothing is made.
- (2) `std::invalid_argument` when `literal_width` is outside 2 to 8: a mistake of the program.
- (1, 3–4) None.

## Example

```cpp
#include <sgcl/compress.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    vector<byte> pixels = {byte(0), byte(1), byte(1), byte(1), byte(2), byte(1), byte(1), byte(1)};
    auto packed = compress::lzw::compress(pixels, compress::lzw::order::lsb, 2);  // GIF's codes
    compress::lzw::reader r{io::buffer(packed), compress::lzw::order::lsb, 2};
    auto all = r.read_all();
    for (byte b : *all) {
        print("{}", int(b));
    }
    println();
}
```

Output:

```text
01112111
```

## See also

- [read](read.md)
- [sgcl::compress::lzw::reader](README.md)
