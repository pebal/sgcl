[sgcl](../../README.md) › [compress](../README.md) › [lz4](../lz4/README.md) › [reader](README.md)

# sgcl::compress::lz4::reader::reader

```cpp
reader() noexcept = default;                                        // (1)
explicit reader(const io::reader& in);                              // (2)
reader(const io::reader& in, const options& o);                     // (3)
reader(const io::reader& in, const limits& l);                      // (4)
reader(const io::reader& in, const options& o, const limits& l);    // (5)
reader(const reader& other) noexcept;                               // (6), implicitly declared
reader(reader&& other) noexcept;                                    // (7), implicitly declared
```

Constructs a reader of what the data read from `in` decompresses to. Nothing is read yet: the first read reads the
header of the stream.

1. A reader that holds none: `!r`. `operator bool` and `==` work on it, and every other operation throws
   `std::logic_error` at the call, an async form before its task is made; it is given a reader by an assignment.
2. The default options and limits.
3. With the dictionary of the options (the only part a reader reads) and its id, checked against the frame's when both
   are given.
4. With the limits given: their `max_memory` bounds the block size a frame may ask for; `max_size` is not read (a
   stream has no bound on its output).
5. Both.
6. A handle of the same reader as `other`: one position, one decoder and one error, shared.
7. The same; `other` keeps holding it, a move of the word being a copy.

## Parameters

| Parameter | Description |
|---|---|
| `in` | the reader the compressed bytes come from |
| `o` | the dictionary and its id ([options](../lz4-options.md)) |
| `l` | `max_memory`, the bound on a frame's block size ([limits](../limits.md)) |
| `other` | the handle whose reader this one shares |

## Complexity

Constant: one managed state is made, with the decoder; the input comes with the first read.

## Exceptions

- (2–5) `std::invalid_argument` when `in` is an empty reader (default-constructed, or made of an empty stream or a
  null pointer); nothing is made.
- (1, 6–7) None.

## Example

```cpp
#include <sgcl/compress.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto packed = compress::lz4::compress(string("x").repeat(1000));  // blocks of 4 MB
    compress::lz4::reader r{io::buffer(packed), compress::limits{.max_memory = 1 << 20}};
    auto all = r.read_all();
    println("{}", all.has_value() ? "read" : r.last_error()->message());
}
```

Output:

```text
offset 15: lz4: the frame's block size needs more memory than the limit allows
```

## See also

- [read](read.md)
- [sgcl::compress::lz4::reader](README.md)
