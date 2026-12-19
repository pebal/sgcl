[sgcl](../../README.md) › [compress](../README.md) › [brotli](../brotli/README.md) › [reader](README.md)

# sgcl::compress::brotli::reader::reader

```cpp
reader() noexcept = default;                      // (1)
explicit reader(const io::reader& in);            // (2)
reader(const io::reader& in, const limits& l);    // (3)
reader(const reader& other) noexcept;             // (4), implicitly declared
reader(reader&& other) noexcept;                  // (5), implicitly declared
```

Constructs a reader of what the data read from `in` decompresses to. Nothing is read yet: the first read reads the
header of the stream.

1. A reader that holds none: `!r`. `operator bool` and `==` work on it, and every other operation throws
   `std::logic_error` at the call, an async form before its task is made; it is given a reader by an assignment.
2. The default limits.
3. With the limits given: their `max_memory` bounds the window a stream may ask for; `max_size` is not read (a stream
   has no bound on its output).
4. A handle of the same reader as `other`: one position, one decoder and one error, shared.
5. The same; `other` keeps holding it, a move of the word being a copy.

## Parameters

| Parameter | Description |
|---|---|
| `in` | the reader the compressed bytes come from |
| `l` | `max_memory`, the bound on a stream's window ([limits](../limits.md)) |
| `other` | the handle whose reader this one shares |

## Complexity

Constant: one managed state is made, with the decoder; the input comes with the first read.

## Exceptions

- (2–3) `std::invalid_argument` when `in` is an empty reader (default-constructed, or made of an empty stream or a
  null pointer); nothing is made.
- (1, 4–5) None.

## Example

```cpp
#include <sgcl/compress.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::buffer packed;
    compress::brotli::writer w(packed, {.level = 1, .window_log = 24});
    w.write(string("x").repeat(1000));
    w.flush();  // the stream goes on: the header names the options' window, 16 MB
    if (auto done = w.close(); !done) println("{}", done.error().message());
    compress::brotli::reader r{packed, compress::limits{.max_memory = 1 << 20}};
    auto all = r.read_all();
    println("{}", all.has_value() ? "read" : r.last_error()->message());
}
```

Output:

```text
offset 0: brotli: the window needs more memory than the limit allows
```

## See also

- [read](read.md)
- [sgcl::compress::brotli::reader](README.md)
