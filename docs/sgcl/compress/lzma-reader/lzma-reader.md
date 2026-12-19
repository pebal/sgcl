[sgcl](../../README.md) › [compress](../README.md) › [lzma](../lzma/README.md) › [reader](README.md)

# sgcl::compress::lzma::reader::reader

```cpp
reader() noexcept = default;                      // (1)
explicit reader(const io::reader& in);            // (2)
reader(const io::reader& in, const limits& l);    // (3)
reader(const reader& other) noexcept;             // (4), implicitly declared
reader(reader&& other) noexcept;                  // (5), implicitly declared
```

Constructs a reader of what the data read from `in` decompresses to. Nothing is read yet: the first read reads the
header and takes the dictionary it asks for.

1. A reader that holds none: `!r`. `operator bool` and `==` work on it, and every other operation throws
   `std::logic_error` at the call, an async form before its task is made; it is given a reader by an assignment.
2. With the default [limits](../limits.md): a dictionary of up to 1 GiB.
3. With the limits given: their `max_memory` bounds the dictionary; `max_size` is not read (a stream has no bound on
   its output).
4. A handle of the same reader as `other`: one position, one decoder and one error, shared.
5. The same; `other` keeps holding it, a move of the word being a copy.

## Parameters

| Parameter | Description |
|---|---|
| `in` | the reader the compressed bytes come from |
| `l` | `max_memory`, the bound on the dictionary ([limits](../limits.md)) |
| `other` | the handle whose reader this one shares |

## Complexity

Constant: one managed state is made, with the decoder; the input comes with the first read, the window with the
header.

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
    compress::lzma::writer w(packed, {.level = 9});  // a dictionary of 64 MiB, the size not known
    w.write("hello");
    if (auto done = w.close(); !done) println("{}", done.error().message());

    compress::lzma::reader small{io::buffer(packed.data()), {.max_memory = 1 << 20}};
    println("{}", small.read_all_text().has_value());
    println("{}", small.last_error()->message());
    compress::lzma::reader r{io::buffer(packed.data())};
    println("{}", r.read_all_text().value_or(string()));
}
```

Output:

```text
false
offset 0: lzma: the dictionary needs more memory than the limit allows
hello
```

## See also

- [read](read.md)
- [sgcl::compress::lzma::reader](README.md)
