[sgcl](../../README.md) › [compress](../README.md) › [snappy](../snappy/README.md) › [reader](README.md)

# sgcl::compress::snappy::reader::reader

```cpp
reader() noexcept = default;              // (1)
explicit reader(const io::reader& in);    // (2)
reader(const reader& other) noexcept;     // (3), implicitly declared
reader(reader&& other) noexcept;          // (4), implicitly declared
```

Constructs a reader of what the data read from `in` decompresses to. Nothing is read yet: the first read reads the
header of the stream.

1. A reader that holds none: `!r`. `operator bool` and `==` work on it, and every other operation throws
   `std::logic_error` at the call, an async form before its task is made; it is given a reader by an assignment.
2. A reader of the framed data `in` gives.
3. A handle of the same reader as `other`: one position, one decoder and one error, shared.
4. The same; `other` keeps holding it, a move of the word being a copy.

## Parameters

| Parameter | Description |
|---|---|
| `in` | the reader the compressed bytes come from |
| `other` | the handle whose reader this one shares |

## Complexity

Constant: one managed state is made, with the decoder; the input comes with the first read.

## Exceptions

- (2) `std::invalid_argument` when `in` is an empty reader (default-constructed, or made of an empty stream or a null
  pointer); nothing is made.
- (1, 3–4) None.

## Example

```cpp
#include <sgcl/compress.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto packed = compress::snappy::compress("hello");
    compress::snappy::reader r{io::buffer(packed)};
    println("{}", r.read_all_text().value_or(string()));
}
```

Output:

```text
hello
```

## See also

- [read](read.md)
- [sgcl::compress::snappy::reader](README.md)
