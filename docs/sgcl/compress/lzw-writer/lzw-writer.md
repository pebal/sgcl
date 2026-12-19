[sgcl](../../README.md) › [compress](../README.md) › [lzw](../lzw/README.md) › [writer](README.md)

# sgcl::compress::lzw::writer::writer

```cpp
writer() noexcept = default;                                  // (1)
writer(const io::writer& out, order o, int literal_width);    // (2)
writer(const writer& other) noexcept;                         // (3), implicitly declared
writer(writer&& other) noexcept;                              // (4), implicitly declared
```

Constructs a writer that compresses what is written to it into `out`, as LZW codes in the bit order `o` of literals
of `literal_width` bits. Nothing is written yet.

1. A writer that holds none: `!w`. `operator bool` and `==` work on it, and every other operation throws
   `std::logic_error` at the call, an async form before its task is made; it is given a writer by an assignment.
2. A writer of codes into `out`, in the bit order `o`, of literals of `literal_width` bits.
3. A handle of the same writer as `other`: one stream, one encoder and one error, shared.
4. The same; `other` keeps holding it, a move of the word being a copy.

## Parameters

| Parameter | Description |
|---|---|
| `out` | the writer the codes go to: any [io writer](../../io/writer/README.md) |
| `o` | the order of the bits in the bytes ([order](../lzw-order.md)) |
| `literal_width` | the bits of a literal, 2 to 8 |
| `other` | the handle whose writer this one shares |

## Complexity

Constant: one managed state is made, with the encoder and its table.

## Exceptions

- (2) `std::invalid_argument` when `out` is an empty writer (default-constructed, or made of an empty stream or a null
  pointer); nothing is made.
- (2) `std::invalid_argument` when `literal_width` is outside 2 to 8: a mistake of the program.
- (1, 3–4) None.

## Example

```cpp
#include <sgcl/compress.h>
#include <sgcl/io.h>
#include <stdexcept>

using namespace sgcl;

int main() {
    io::buffer sink;
    try {
        compress::lzw::writer w(sink, compress::lzw::order::lsb, 12);
    } catch (const std::invalid_argument& e) {
        println("{}", e.what());
    }
}
```

Output:

```text
compress::lzw: literal width outside 2..8
```

## See also

- [write](write.md)
- [sgcl::compress::lzw::writer](README.md)
